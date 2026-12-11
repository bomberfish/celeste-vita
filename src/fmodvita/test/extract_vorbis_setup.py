#!/usr/bin/env python3
"""Extract FMOD's built-in Vorbis setup (codebook) packets into an FVVS sidecar.

Why this is needed at all: FSB5 Vorbis streams are headerless.  A sample's
VORBISDATA chunk stores only a crc32 naming which of FMOD's built-in setup
packets its encoder used, and the packet itself lives inside the FMOD shared
library, not in the bank.  fsb5.c can synthesise the identification and comment
packets from FSB5 metadata, but the setup packet has to be supplied from
outside; see docs/fmod-abi.md 6.5.

So this reads the USER'S OWN FMOD library and writes the sidecar next to their
banks.  Nothing is redistributed: the packets never leave the machine they were
extracted on, and this script contains none of them.

Table layout, found empirically in fmod64.dll (FMOD 1.10.x, PE32+):

    struct { void *packet; uint32 size; uint32 crc32; uint8 reserved[16]; }

32 bytes per record, in .rdata.  Records are located by validating each
candidate rather than by trusting a fixed offset: the pointer must resolve to a
file offset whose first seven bytes are 0x05 "vorbis", which is what a Vorbis
setup packet always begins with.  A false positive would need a pointer that
happens to land on one.

Usage:
    extract_vorbis_setup.py <fmod64.dll|libfmod.so|libfmod.dylib> <out.bin>
"""

import struct
import sys

# The Vorbis identification packet declares the blocksizes, and fsb5.c builds
# that packet, so the pair has to be recorded alongside each setup packet.
# FMOD's FSB Vorbis encoder uses the same short/long pair throughout; it is
# verified empirically by test/host_decode_test.c, which decodes a real sample
# and fails if the windows are wrong.
BLOCKSIZE_SHORT = 256
BLOCKSIZE_LONG = 2048

MIN_PACKET = 16
MAX_PACKET = 256 * 1024
VORBIS_SETUP_MAGIC = b"\x05vorbis"


def pe_sections(data):
    """[(virtual_address, virtual_size, raw_offset, raw_size)], image_base."""
    if data[:2] != b"MZ":
        return None, 0
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        return None, 0
    nsec = struct.unpack_from("<H", data, pe + 6)[0]
    opt_size = struct.unpack_from("<H", data, pe + 20)[0]
    magic = struct.unpack_from("<H", data, pe + 24)[0]
    if magic == 0x20B:                       # PE32+
        image_base = struct.unpack_from("<Q", data, pe + 24 + 24)[0]
    else:                                    # PE32
        image_base = struct.unpack_from("<I", data, pe + 24 + 28)[0]
    sec = pe + 24 + opt_size
    out = []
    for i in range(nsec):
        o = sec + i * 40
        vsize, vaddr, rsize, roff = struct.unpack_from("<IIII", data, o + 8)
        out.append((vaddr, vsize, roff, rsize))
    return out, image_base


def make_va_to_off(data):
    sections, image_base = pe_sections(data)
    if sections is None:
        # ELF/Mach-O: not implemented. The Windows build is what Celeste ships
        # for Everest, and is the one this port's packaging step uses.
        return None
    def conv(va):
        rva = va - image_base
        for vaddr, vsize, roff, rsize in sections:
            if vaddr <= rva < vaddr + max(vsize, rsize):
                off = roff + (rva - vaddr)
                return off if 0 <= off < len(data) else None
        return None
    return conv


def find_records(data, va_to_off):
    found = {}
    for off in range(0, len(data) - 32, 4):
        ptr, size, crc = struct.unpack_from("<QII", data, off)
        if not (MIN_PACKET <= size <= MAX_PACKET):
            continue
        if crc == 0 or ptr == 0:
            continue
        if data[off + 16:off + 32] != b"\0" * 16:
            continue
        target = va_to_off(ptr)
        if target is None or target + size > len(data):
            continue
        if data[target:target + 7] != VORBIS_SETUP_MAGIC:
            continue
        if crc not in found:
            found[crc] = data[target:target + size]
    return found


def main(argv):
    if len(argv) != 3:
        sys.stderr.write(__doc__)
        return 2
    data = open(argv[1], "rb").read()
    va_to_off = make_va_to_off(data)
    if va_to_off is None:
        sys.stderr.write("%s: not a PE image; only the Windows FMOD build is "
                         "handled here\n" % argv[1])
        return 1
    packets = find_records(data, va_to_off)
    if not packets:
        sys.stderr.write("%s: no Vorbis setup packet table found\n" % argv[1])
        return 1

    with open(argv[2], "wb") as f:
        f.write(b"FVVS")
        f.write(struct.pack("<II", 1, len(packets)))
        for crc in sorted(packets):
            pkt = packets[crc]
            f.write(struct.pack("<IIII", crc, BLOCKSIZE_SHORT, BLOCKSIZE_LONG,
                                len(pkt)))
            f.write(pkt)
    print("wrote %s: %d setup packets" % (argv[2], len(packets)))
    for crc in sorted(packets):
        print("  crc32 0x%08X  %d bytes" % (crc, len(packets[crc])))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
