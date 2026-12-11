#!/usr/bin/env python3
"""Describe original FSB5 sample ranges; optionally extract private setup headers."""

import argparse
import importlib.util
from pathlib import Path
import struct
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import fsb5rt


def source_table(bank):
    offset = bank.find(b"FSB5")
    if offset < 0:
        raise ValueError("Missing FSB5")
    fsb = fsb5rt.parse(bank[offset:])
    if fsb.version != 1 or fsb.mode != 15:
        raise ValueError("Expected an original FSB5 Vorbis bank")
    headers, names = struct.unpack_from("<II", bank, offset + 12)
    base = offset + 60 + headers + names
    output = bytearray(b"VVS1" + struct.pack("<I", len(fsb.samples)))
    index = bytearray(b"VVI1" + struct.pack("<I", len(fsb.samples)))
    checksums = set()
    for sample in fsb.samples:
        chunks = [data for kind, data in sample.chunks if kind == 11]
        if len(chunks) != 1 or len(chunks[0]) < 4:
            raise ValueError("Missing Vorbis setup checksum")
        crc = struct.unpack_from("<I", chunks[0])[0]
        if sample.channels not in (1, 2) or not 0 < sample.freq_idx < len(fsb5rt.FREQ):
            raise ValueError("Unsupported sample format")
        output += struct.pack("<Q6I", base + sample.data_offset, len(sample.data),
                              sample.frames, sample.channels, fsb5rt.FREQ[sample.freq_idx],
                              crc, 0xB8)
        checksums.add(crc)
        chunk = chunks[0]
        if len(chunk) < 8:
            raise ValueError("Missing Vorbis seek-table length")
        seek_bytes = struct.unpack_from("<I", chunk, 4)[0]
        if seek_bytes % 8 or seek_bytes != len(chunk) - 8:
            raise ValueError("Invalid Vorbis seek table")
        points = list(struct.iter_unpack("<II", chunk[8:]))
        # The final anchor may describe the last block before EOS trimming.
        points = [(frame, position) for frame, position in points if 0 < frame < sample.frames]
        index += struct.pack("<I", len(points))
        for frame, position in points:
            index += struct.pack("<II", frame, position)
    return output, checksums, index


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("bank", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--fmod-library", type=Path,
                        help="Owned FMOD PE library; extracted headers remain private")
    args = parser.parse_args()
    table, checksums, index = source_table(args.bank.read_bytes())
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "sources.bin").write_bytes(table)
    (args.output / "seek.bin").write_bytes(index)
    if args.fmod_library:
        path = Path(__file__).with_name("extract-fixtures.py")
        spec = importlib.util.spec_from_file_location("extract_fixtures", path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        setups = module.setup_packets(args.fmod_library)
        destination = args.output / "setups"
        destination.mkdir(exist_ok=True)
        for crc in sorted(checksums):
            (destination / f"{crc:08x}.bin").write_bytes(setups[crc])
    print(f"Wrote {len(table)} bytes of source metadata; no audio was converted")


if __name__ == "__main__":
    main()
