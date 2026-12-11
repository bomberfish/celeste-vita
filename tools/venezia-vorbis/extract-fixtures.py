#!/usr/bin/env python3
"""Extract packet fixtures from owned banks, without decoding or re-encoding."""

import argparse
import importlib.util
import json
from pathlib import Path
import struct
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import fsb5rt


def setup_packets(library):
    path = ROOT / "src/fmodvita/test/extract_vorbis_setup.py"
    spec = importlib.util.spec_from_file_location("setups", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    data = library.read_bytes()
    convert = module.make_va_to_off(data)
    if convert is None:
        raise ValueError("Use the FMOD PE library bundled with the user's installation")
    return module.find_records(data, convert)


def length_prefixed(blob):
    return struct.pack("<I", len(blob)) + blob


def fixture(sample, setups):
    crc = next(struct.unpack_from("<I", data)[0]
               for kind, data in sample.chunks if kind == 11)
    rate = fsb5rt.FREQ[sample.freq_idx]
    identification = bytearray(30)
    identification[:7] = b"\x01vorbis"
    identification[11] = sample.channels
    struct.pack_into("<I", identification, 12, rate)
    identification[28:30] = bytes((0xB8, 1))  # 256 / 2048 sample blocks.
    comment = b"\x03vorbis" + struct.pack("<II", 0, 0) + b"\x01"
    packets = []
    offset = 0
    while offset + 2 <= len(sample.data):
        length = struct.unpack_from("<H", sample.data, offset)[0]
        offset += 2
        if not length:
            break
        if offset + length > len(sample.data):
            raise ValueError("Truncated FSB Vorbis packet")
        packets.append(sample.data[offset:offset + length])
        offset += length
    if not packets:
        raise ValueError("Empty Vorbis packet stream")
    output = bytearray(b"VVP1" + struct.pack("<I", sample.frames))
    for header in (identification, comment, setups[crc]):
        output += length_prefixed(header)
    output += struct.pack("<I", len(packets))
    for packet in packets:
        output += length_prefixed(packet)
    return output, crc, len(packets)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("banks", type=Path)
    parser.add_argument("fmod_library", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    setups = setup_packets(args.fmod_library)
    args.output.mkdir(parents=True, exist_ok=True)
    manifest = []
    for name in ("ui", "sfx", "music"):
        data = (args.banks / (name + ".bank")).read_bytes()
        offset = data.find(b"FSB5")
        if offset < 0:
            raise ValueError("Missing FSB5")
        fsb = fsb5rt.parse(data[offset:])
        if fsb.mode != 15:
            raise ValueError("Expected original Vorbis banks")
        eligible = [i for i, sample in enumerate(fsb.samples)
                    if sample.channels in (1, 2) and 0 < sample.frames <= 48000 * 30]
        selected = eligible if name == "ui" else eligible[::max(1, len(eligible) // 12)][:12]
        for index in selected:
            sample = fsb.samples[index]
            content, crc, packets = fixture(sample, setups)
            filename = f"{name}-{index:04}.vvp"
            (args.output / filename).write_bytes(content)
            manifest.append({"file": filename, "sample": sample.name.decode(),
                             "frames": sample.frames, "channels": sample.channels,
                             "setup_crc": f"{crc:08x}", "packets": packets})
    (args.output / "manifest.json").write_text(json.dumps(manifest, indent=4) + "\n")
    print(f"Extracted {len(manifest)} packet fixtures; no audio was re-encoded")


if __name__ == "__main__":
    main()
