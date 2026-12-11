"""Corrupt synthetic probe layouts, including the VLIW alignment regression."""

import importlib.util
from pathlib import Path
import struct
import unittest


spec = importlib.util.spec_from_file_location(
    "check_image", Path(__file__).with_name("check-image.py"))
checker = importlib.util.module_from_spec(spec)
spec.loader.exec_module(checker)

BASE = 0x20000000
SECTION_TABLE = 0x1200
SYMBOL_TABLE = 0x1100


def image():
    data = bytearray(0x1300)
    data[:7] = b"\x7fELF\x01\x01\x01"
    struct.pack_into("<HHIIIII6H", data, 16,
                     2, 0xF00D, 1, BASE + 0x1000, 52, SECTION_TABLE,
                     0x08060000, 52, 32, 1, 40, 5, 4)
    struct.pack_into("<8I", data, 52,
                     1, 0, BASE, BASE, 0x10A0, 0x10A0, 7, 0x1000)
    strings = b"\0.text\0.vtext\0.symtab\0.shstrtab\0"
    data[0x1140:0x1140 + len(strings)] = strings
    sections = [
        (0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
        (1, 1, 6, BASE + 0x1000, 0x1000, 0x7E, 0, 0, 2, 0),
        (7, 1, 0x10000006, BASE + 0x1080, 0x1080, 0x20, 0, 0, 8, 0),
        (14, 2, 0, 0, SYMBOL_TABLE, 32, 4, 1, 4, 16),
        (22, 3, 0, 0, 0x1140, len(strings), 0, 0, 1, 0),
    ]
    for i, section in enumerate(sections):
        struct.pack_into("<10I", data, SECTION_TABLE + i * 40, *section)
    struct.pack_into("<IIIBBH", data, SYMBOL_TABLE + 16,
                     7, BASE + 0x1080, 16, 0x12, 0, 2)
    return data


class ImageValidationTests(unittest.TestCase):
    def test_service_descriptors(self):
        for version, arena, request, pcm in ((1, 0x200000, 0x1E0000, 0x1F0000),
                                             (1, 0x400000, 0x200000, 0x300000),
                                             (2, 0x400000, 0x200000, 0x300000)):
            data = image()
            values = (0x314C5656, version, arena, 0x30000, 0x30000, 0x10000,
                      0x40000, 0x41000, request - 0x41000,
                      request, 0x10000, pcm, 0x10000)
            struct.pack_into("<13I", data, 0x800, *values)
            self.assertEqual(checker.validate_bytes(data)["service_arena"], arena)
            for index in range(13):
                corrupt = bytearray(data)
                corrupt[0x800 + index * 4] ^= 1
                with self.assertRaises(ValueError):
                    checker.validate_bytes(corrupt)

    def test_packet_batch_rejects_compact_arena(self):
        data = image()
        values = (0x314C5656, 2, 0x200000, 0x30000, 0x30000, 0x10000,
                  0x40000, 0x41000, 0x1E0000 - 0x41000,
                  0x1E0000, 0x10000, 0x1F0000, 0x10000)
        struct.pack_into("<13I", data, 0x800, *values)
        with self.assertRaisesRegex(ValueError, "Unsupported service layout version"):
            checker.validate_bytes(data)

    def test_valid_core_entry_and_aligned_vliw(self):
        result = checker.validate_bytes(image())
        self.assertEqual(result["vliw_sections"], 1)
        self.assertEqual(result["entry"], BASE + 0x1000)

    def test_misaligned_vliw_section(self):
        data = image()
        struct.pack_into("<II", data, SECTION_TABLE + 2 * 40 + 12,
                         BASE + 0x107E, 0x107E)
        with self.assertRaisesRegex(ValueError, "eight-byte alignment"):
            checker.validate_bytes(data)

    def test_misaligned_vliw_function(self):
        data = image()
        struct.pack_into("<I", data, SYMBOL_TABLE + 20, BASE + 0x1082)
        with self.assertRaisesRegex(ValueError, "Misaligned VLIW function"):
            checker.validate_bytes(data)

    def test_vliw_flag_merged_into_core_section(self):
        data = image()
        struct.pack_into("<I", data, SECTION_TABLE + 40 + 8, 0x10000006)
        struct.pack_into("<I", data, SECTION_TABLE + 40 + 20, 0x80)
        struct.pack_into("<I", data, SECTION_TABLE + 40 + 32, 8)
        with self.assertRaisesRegex(ValueError, "entry must remain in core mode"):
            checker.validate_bytes(data)

    def test_entry_in_data(self):
        data = image()
        struct.pack_into("<I", data, 24, BASE + 0x107E)
        with self.assertRaisesRegex(ValueError, "executable core code"):
            checker.validate_bytes(data)

    def test_load_overlaps_arena(self):
        data = image()
        struct.pack_into("<I", data, 52 + 20, 0x40001)
        with self.assertRaisesRegex(ValueError, "overlaps the fixture arena"):
            checker.validate_bytes(data)

    def test_section_file_mapping_disagrees(self):
        data = image()
        struct.pack_into("<I", data, SECTION_TABLE + 40 + 16, 0x1002)
        with self.assertRaisesRegex(ValueError, "direct file mapping"):
            checker.validate_bytes(data)

    def test_truncated_tables(self):
        with self.assertRaisesRegex(ValueError, "Truncated"):
            checker.validate_bytes(image()[:SECTION_TABLE + 20])

    def test_invalid_symbol_stride(self):
        data = image()
        struct.pack_into("<I", data, SECTION_TABLE + 3 * 40 + 36, 0)
        with self.assertRaisesRegex(ValueError, "Malformed ELF symbol table"):
            checker.validate_bytes(data)


if __name__ == "__main__":
    unittest.main()
