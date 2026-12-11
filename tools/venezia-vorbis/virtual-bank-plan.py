#!/usr/bin/env python3
"""Build metadata for a host-only virtual PCM bank experiment; store no PCM."""

import argparse
import json
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fsb5rt
from bank_sources import source_table


def prepare_prefix(prefix, total_size, gap, streaming, sample_count):
    """Patch only metadata; the optional >2 GiB hole never occupies host RAM."""
    output = bytearray(prefix)
    fsb = output.index(b"FSB5")
    fsb_size = 60 + sum(struct.unpack_from("<III", output, fsb + 12))

    def walk(start, end):
        offset = start
        while offset + 8 <= min(end, len(output)):
            tag, size = struct.unpack_from("<4sI", output, offset)
            body = offset + 8
            if body <= fsb < body + size:
                struct.pack_into("<I", output, offset + 4, size + gap)
            if tag in (b"RIFF", b"LIST"):
                walk(body + 4, body + size)
            elif tag == b"SNDH" and size == 12:
                recorded_offset, recorded_size = struct.unpack_from("<II", output, body + 4)
                if (recorded_offset, recorded_size) == (fsb, fsb_size):
                    struct.pack_into("<I", output, body + 8, fsb_size + gap)
            elif tag == b"WAV " and streaming:
                if size != 30:
                    raise ValueError("Unsupported wave metadata")
                version, bank, index, mode = struct.unpack_from("<IHII", output, body + 16)
                if version != 12 or bank != 0 or index >= sample_count or mode not in (0, 2):
                    raise ValueError("Unsupported wave loading mode")
                struct.pack_into("<I", output, body + 26, 2)
            offset = body + size + (size & 1)

    walk(0, total_size)
    payload = struct.unpack_from("<I", output, fsb + 20)[0]
    struct.pack_into("<I", output, fsb + 20, payload + gap)
    cursor = fsb + 60
    mask = 0x07FFFFFF << 7
    for _ in range(sample_count):
        value = struct.unpack_from("<Q", output, cursor)[0]
        position = ((value >> 7) & 0x07FFFFFF) * 32 + gap
        struct.pack_into("<Q", output, cursor, (value & ~mask) | (position // 32 << 7))
        cursor += 8
        more = value & 1
        while more:
            chunk = struct.unpack_from("<I", output, cursor)[0]
            cursor += 4 + ((chunk >> 1) & 0xFFFFFF)
            more = chunk & 1
    return output


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bank", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--alignment", type=int, choices=(32, 2048), default=2048)
    parser.add_argument("--guard-bytes", type=int, choices=(0, 65536, 131072), default=0,
                        help="Leave virtual silence between samples for streaming read-ahead")
    parser.add_argument("--high-offset", action="store_true",
                        help="Place audio above 2 GiB to test unsigned file offsets")
    parser.add_argument("--stream", action="store_true",
                        help="Mark UI sounds as streaming for callback tests")
    args = parser.parse_args()

    bank = args.bank.read_bytes()
    offset = bank.find(b"FSB5")
    if offset < 0:
        raise ValueError("Missing FSB5")
    fsb = fsb5rt.parse(bank[offset:])
    if fsb.mode != 15 or len(fsb.samples) != 150:
        raise ValueError("This experiment expects the original Celeste UI bank")

    # Reuse the bank writer's established chunk/length rules. This temporary
    # host allocation is only a layout template; no decoded audio goes to disk.
    fsb.mode = 2  # FSB5 PCM16, distinct from FMOD's sound-format enumeration.
    records = []
    position = 0
    for sample in fsb.samples:
        size = sample.frames * sample.channels * 2
        if sample.channels not in (1, 2) or not 0 < size <= 8 * 1024 * 1024:
            raise ValueError("Sample exceeds the host experiment's cache limit")
        records.append((position, size, sample.frames, sample.channels))
        sample.chunks = [(kind, data) for kind, data in sample.chunks if kind != 11]
        padded_size = (size + args.alignment - 1) & -args.alignment
        # FMOD may read beyond an individual sound. Virtual padding avoids
        # decoding its neighbors, without omitting any requested sample data.
        padded_size += args.guard_bytes
        sample.data = bytes(padded_size)
        position += padded_size

    encoded = fsb5rt.emit(fsb)
    sample_headers, names = struct.unpack_from("<II", encoded, 12)
    # FMOD rounds physical reads to its file alignment. Align the absolute
    # payload base and each sample so those reads touch padding, not neighbors.
    if args.alignment > 32:
        fsb.name_pad += -(offset + 60 + sample_headers + names) % args.alignment
        encoded = fsb5rt.emit(fsb)
    view, changed = fsb5rt.splice_into_bank(bank, encoded)
    sample_headers, names, payload = struct.unpack_from("<III", encoded, 12)
    prefix_size = offset + 60 + sample_headers + names
    tail_offset = prefix_size + payload
    gap = 0x80000000 if args.high_offset else 0
    if len(view) + gap > 0xFFFFFFFF:
        raise ValueError("Virtual bank exceeds FMOD's unsigned file-size field")

    args.output.mkdir(parents=True, exist_ok=True)
    # The runtime reader uses original compressed ranges, never the PCM layout.
    sources, _, seek = source_table(bank)
    (args.output / "sources.bin").write_bytes(sources)
    (args.output / "seek.bin").write_bytes(seek)
    prefix = prepare_prefix(view[:prefix_size], len(view), gap, args.stream, len(records))
    (args.output / "prefix.bin").write_bytes(prefix)
    (args.output / "tail.bin").write_bytes(view[tail_offset:])
    table = bytearray(b"VVB1")
    table += struct.pack("<5I", len(view) + gap, prefix_size, tail_offset + gap,
                         len(view) - tail_offset, len(records))
    for start, size, frames, channels in records:
        table += struct.pack("<4I", prefix_size + start + gap, size, frames, channels)
    (args.output / "map.bin").write_bytes(table)
    result = {
        "source": str(args.bank),
        "virtual_bytes": len(view) + gap,
        "metadata_bytes": prefix_size + len(view) - tail_offset + len(table),
        "samples": len(records),
        "alignment": args.alignment,
        "guard_bytes": args.guard_bytes,
        "offset_gap": gap,
        "forced_streaming": args.stream,
        "max_sample_pcm_bytes": max(record[1] for record in records),
        "changed_lengths": [(tag, before, after + gap) for tag, before, after in changed],
    }
    (args.output / "manifest.json").write_text(json.dumps(result, indent=4) + "\n")
    print(json.dumps(result, indent=4))


if __name__ == "__main__":
    main()
