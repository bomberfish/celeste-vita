#!/usr/bin/env python3
"""Validate the strict ELF layout used by the standalone Venezia probes."""

import argparse
from collections import namedtuple
from pathlib import Path
import struct


IMAGE_BASE = 0x20000000
IMAGE_LIMIT = 0x40000
SHF_ALLOC = 2
SHF_EXECINSTR = 4
SHF_MEP_VLIW = 0x10000000
SHT_SYMTAB = 2
SHT_STRTAB = 3
SHT_NOBITS = 8
Section = namedtuple("Section", "name kind flags address offset size link info alignment entry_size")


def service_layout(data):
    descriptor = file_range(data, 0x800, 52)
    if not any(descriptor):
        return None
    values = struct.unpack("<13I", descriptor)
    arena = values[2]
    version = values[1]
    if version not in (1, 2) or (version == 2 and arena != 0x400000):
        raise ValueError("Unsupported service layout version")
    if arena not in (0x200000, 0x400000):
        raise ValueError("Unsupported service arena size")
    request = 0x1E0000 if arena == 0x200000 else 0x200000
    pcm = 0x1F0000 if arena == 0x200000 else 0x300000
    expected = (0x314C5656, version, arena, 0x30000, 0x30000, 0x10000,
                0x40000, 0x41000, request - 0x41000,
                request, 0x10000, pcm, 0x10000)
    if values != expected:
        raise ValueError("Invalid retained-service layout descriptor")
    return arena


def file_range(data, offset, size):
    if offset > len(data) or size > len(data) - offset:
        raise ValueError("Truncated ELF section or table")
    return data[offset:offset + size]


def string_at(strings, offset):
    if offset >= len(strings):
        raise ValueError("Invalid ELF string offset")
    end = strings.find(b"\0", offset)
    if end < 0:
        raise ValueError("Unterminated ELF string")
    return strings[offset:end].decode("ascii")


def validate_bytes(data):
    if len(data) < 52 or data[:7] != b"\x7fELF\x01\x01\x01":
        raise ValueError("Expected a little-endian ELF32 image")
    kind, machine, version = struct.unpack_from("<HHI", data, 16)
    if kind != 2 or machine != 0xF00D or version != 1:
        raise ValueError("Expected a MeP executable")
    if len(data) > IMAGE_LIMIT:
        raise ValueError("ELF file exceeds the probe's image buffer")
    entry, program_offset, section_offset = struct.unpack_from("<III", data, 24)
    layout = struct.unpack_from("<6H", data, 40)
    header_size, program_size, program_count, section_size, section_count, strings_index = layout
    if (header_size != 52 or program_size != 32 or section_size != 40 or
            not 0 < strings_index < section_count):
        raise ValueError("Unexpected ELF table layout")
    file_range(data, program_offset, program_count * program_size)
    file_range(data, section_offset, section_count * section_size)

    programs = [struct.unpack_from("<8I", data, program_offset + i * program_size)
                for i in range(program_count)]
    loads = [record for record in programs if record[0] == 1]
    if len(loads) != 1:
        raise ValueError("Probe requires one contiguous load segment")
    _, offset, address, physical, file_size, memory_size, flags, _ = loads[0]
    if (offset != 0 or address != IMAGE_BASE or physical != address or
            file_size > len(data) or not flags & 1):
        raise ValueError("Image does not map file offsets directly to the CDRAM base")
    if memory_size < file_size or memory_size > IMAGE_LIMIT:
        raise ValueError("Image overlaps the fixture arena")
    arena = service_layout(data)
    if arena and (memory_size > 0x30000 or file_size < 0x834):
        raise ValueError("Service image overlaps its stack or omits its descriptor")
    if not address <= entry < address + file_size or entry % 2:
        raise ValueError("Invalid entry point")

    sections = [Section(*struct.unpack_from("<10I", data, section_offset + i * section_size))
                for i in range(section_count)]
    names = sections[strings_index]
    if names.kind != SHT_STRTAB:
        raise ValueError("Missing section-name string table")
    strings = file_range(data, names.offset, names.size)
    vliw_count = 0
    entry_in_core = False
    symbols_found = False
    for section in sections:
        name = string_at(strings, section.name)
        if section.kind != SHT_NOBITS:
            file_range(data, section.offset, section.size)
        if section.flags & SHF_ALLOC:
            if (section.address < address or
                    section.address + section.size > address + memory_size):
                raise ValueError("Allocated section lies outside the load segment")
            if section.size and section.address < address + 768:
                raise ValueError("Allocated section overlaps the RPC communication buffer")
            if section.kind != SHT_NOBITS and (
                    section.address - address != section.offset or
                    section.offset + section.size > file_size):
                raise ValueError("Section does not use the direct file mapping")
        if section.flags & SHF_MEP_VLIW:
            if section.address % 8 or section.size % 8 or section.alignment < 8:
                raise ValueError("VLIW64 section must have eight-byte alignment")
            if not section.flags & SHF_EXECINSTR:
                raise ValueError("VLIW section is not executable")
            if section.address <= entry < section.address + section.size:
                raise ValueError("The RPC entry must remain in core mode")
            vliw_count += 1
        elif name.startswith((".vtext", ".vftext")):
            raise ValueError("VLIW section lost its processor-specific flag")
        elif (section.flags & (SHF_ALLOC | SHF_EXECINSTR) ==
              (SHF_ALLOC | SHF_EXECINSTR) and
              section.address <= entry < section.address + section.size):
            entry_in_core = True

        if section.kind != SHT_SYMTAB:
            continue
        symbols_found = True
        if section.entry_size != 16 or section.size % 16:
            raise ValueError("Malformed ELF symbol table")
        for pos in range(section.offset, section.offset + section.size, 16):
            _, value, size, info, _, owner = struct.unpack_from("<IIIBBH", data, pos)
            if (info & 15) != 2:
                continue
            if not 0 < owner < len(sections):
                raise ValueError("Function has no defining section")
            target = sections[owner]
            if (not target.flags & SHF_EXECINSTR or value < target.address or
                    value + size > target.address + target.size):
                raise ValueError("Function lies outside its executable section")
            if target.flags & SHF_MEP_VLIW and value % 8:
                raise ValueError(f"Misaligned VLIW function at {value:#x}")
    if not entry_in_core:
        raise ValueError("RPC entry does not lie in executable core code")
    if not symbols_found:
        raise ValueError("Probe images must retain symbols for alignment validation")
    return {"entry": entry, "mapped": memory_size, "vliw_sections": vliw_count,
            "service_arena": arena}


def validate(path):
    result = validate_bytes(path.read_bytes())
    print(f"PASS {path}: entry={result['entry']:#x}, mapped={result['mapped']}, "
          f"VLIW sections={result['vliw_sections']}")
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    args = parser.parse_args()
    try:
        validate(args.image)
    except (OSError, ValueError) as error:
        parser.exit(1, f"FAIL: {error}\n")
