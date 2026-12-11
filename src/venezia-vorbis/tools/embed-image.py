#!/usr/bin/env python3
"""Validate and embed one fixed-layout MeP image into a resident module."""

import argparse
from pathlib import Path
import runpy


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    data = args.image.read_bytes()
    validator = runpy.run_path(str(Path(__file__).with_name("check-image.py")))
    validator["validate_bytes"](data)
    if len(data) > 0x30000:
        raise ValueError("Image exceeds the Vita backend's embedded image limit")
    rows = ["/* Generated from a validated decoder image. */", "#include <stddef.h>",
            "const unsigned char vv_worker_image[] __attribute__((aligned(16))) = {"]
    for offset in range(0, len(data), 16):
        rows.append("    " + ", ".join(f"0x{byte:02x}" for byte in data[offset:offset + 16]) + ",")
    rows.extend(["};", "const size_t vv_worker_image_bytes = sizeof(vv_worker_image);", ""])
    args.output.write_text("\n".join(rows))


if __name__ == "__main__":
    main()
