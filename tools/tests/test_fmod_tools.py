"""Integrity and rollback checks; fixtures contain no proprietary code or keys."""
import hashlib
import importlib.util
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch
import zlib

TOOLS = Path(__file__).resolve().parents[1]

def load(name, file):
    spec = importlib.util.spec_from_file_location(name, TOOLS/file)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod

rebuild = load('rebuild_test', 'fagdec-rebuild.py')
modules = load('module_test', 'fmod-module.py')
atrac9 = load('atrac9_test', 'atrac9.py')
bank_builder = load('bank_builder_test', 'fsb5-build-from-fsb.py')
bankstream = load('bankstream_test', 'bankstream.py')


class MusicStreamingTests(unittest.TestCase):
    def fixture(self):
        samples = []
        waves = []
        for index, (frames, mode) in enumerate(((48000 * 60, 0), (1000, 0), (1000, 2))):
            sample = bank_builder.fsb5rt.Sample()
            sample.frames, sample.channels = frames, 2
            samples.append(sample)
            body = bytes(16) + struct.pack('<IHII', 12, 0, index, mode)
            waves.append(b'WAV ' + struct.pack('<I', len(body)) + body)
        listing = b'WAVS' + b''.join(waves)
        body = b'FEV LIST' + struct.pack('<I', len(listing)) + listing
        return b'RIFF' + struct.pack('<I', len(body)) + body, samples

    def test_only_large_resident_waves_change(self):
        original, samples = self.fixture()
        changed, offsets = bankstream.stream_large_music(original, samples)
        self.assertEqual(offsets, [58])
        expected = bytearray(original)
        struct.pack_into('<I', expected, 58, 2)
        self.assertEqual(changed, expected)
        self.assertEqual(bankstream.stream_large_music(changed, samples), (changed, []))

    def test_unknown_modes_and_truncation_are_rejected(self):
        original, samples = self.fixture()
        invalid = bytearray(original)
        struct.pack_into('<I', invalid, 58 + 38, 7)
        with self.assertRaisesRegex(ValueError, 'loading mode'):
            bankstream.stream_large_music(invalid, samples)
        with self.assertRaisesRegex(ValueError, 'Truncated'):
            bankstream.stream_large_music(original[:-1], samples)


class BankMetadataTests(unittest.TestCase):
    def fixture(self, frames=1024, rate=9):
        bank = bank_builder.fsb5rt.FSB5()
        sample = bank_builder.fsb5rt.Sample()
        sample.channels = 2
        sample.freq_idx = rate
        sample.frames = frames
        sample.data = b'encoded sample'
        bank.samples.append(sample)
        return bank

    def test_fadpcm_preserves_authored_loop_peak_and_length(self):
        original = self.fixture(frames=1001)
        loop = (4, struct.pack('<II', 10, 999))
        peak = (13, struct.pack('<f', 0.25))
        original.samples[0].chunks = [loop, (11, b'old Vorbis setup'), peak]
        encoded = self.fixture()
        bank_builder.replace_samples(original, encoded)
        self.assertEqual(original.samples[0].chunks, [loop, peak])
        self.assertEqual(original.samples[0].frames, 1001)

    def test_changed_rate_or_truncated_audio_is_rejected(self):
        with self.assertRaisesRegex(ValueError, 'rate changed'):
            bank_builder.replace_samples(self.fixture(), self.fixture(rate=8))
        with self.assertRaisesRegex(ValueError, 'shorter'):
            bank_builder.replace_samples(self.fixture(), self.fixture(frames=512))


class Atrac9Tests(unittest.TestCase):
    def test_hardware_verified_setup_and_other_bitrates(self):
        for config, size in [('fe740ff0', 512), ('fe7409f0', 320), ('fe7005f0', 192)]:
            cfg = bytes.fromhex(config)
            setup = struct.pack('<I', size) + cfg
            self.assertEqual(atrac9.fsb_setup(cfg), setup)
            self.assertEqual(atrac9.validate_fsb_setup(setup), cfg)

    def test_old_layout_wrong_riff_offset_and_mismatched_size(self):
        with self.assertRaisesRegex(ValueError, '8 bytes'):
            atrac9.validate_fsb_setup(bytes.fromhex('fe740ff0'))
        with self.assertRaisesRegex(ValueError, 'starting with FE'):
            atrac9.fsb_setup(bytes.fromhex('01000000'))
        with self.assertRaisesRegex(ValueError, 'size does not match'):
            atrac9.validate_fsb_setup(bytes.fromhex('00040000fe740ff0'))


def self_fixture(encrypted=False):
    payload = b'public test payload'
    compressed = zlib.compress(payload)
    elf = bytearray(256 + len(payload))
    struct.pack_into('<16sHHIIIIIHHHHHH', elf, 0,
                     b'\x7fELF\x01\x01\x01'+bytes(9), 0xfe04, 40, 1, 0,
                     52, 0, 0, 52, 32, 1, 0, 0, 0)
    ph = struct.pack('<8I', 1, 256, 0x81000000, 0, len(payload), len(payload), 5, 16)
    elf[52:84] = ph
    elf[256:] = payload
    data = bytearray(1024 + len(compressed))
    data[:4] = b'SCE\0'
    struct.pack_into('<IHH', data, 4, 3, 0x540, 1)
    for off, value in {0x10:1024, 0x18:len(elf), 0x20:len(data), 0x38:128,
                       0x40:176, 0x48:228, 0x58:272, 0x68:304, 0x70:80}.items():
        struct.pack_into('<Q', data, off, value)
    struct.pack_into('<QIIQQ', data, 128, 0, 0, 8, 0, 0)
    data[176:228] = elf[:52]
    data[228:260] = ph
    struct.pack_into('<QQQQ', data, 272, 1024, len(compressed), 2, 1 if encrypted else 2)
    struct.pack_into('<IIQ', data, 304, 4, 80, 0)
    data[340:372] = hashlib.sha256(elf).digest()
    data[1024:] = compressed
    return bytes(data), bytes(elf), compressed


class IntegrityTests(unittest.TestCase):
    def test_plain_and_fagdec_output_match_original_elf(self):
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory)/'module.suprx'
            data, expected, compressed = self_fixture()
            p.write_bytes(data)
            self.assertEqual(rebuild.reconstruct(p)[1], expected)
            p.write_bytes(self_fixture(True)[0])
            with self.assertRaisesRegex(ValueError, 'encrypted'):
                rebuild.reconstruct(p)
            prefix = Path(directory)/'dump'
            Path(str(prefix)+'.seg0').write_bytes(compressed+b'kernel buffer ignored')
            parsed, elf, payloads = rebuild.reconstruct(p, prefix)
            self.assertEqual(elf, expected)
            output = Path(directory)/'decrypted.suprx'
            output.write_bytes(rebuild.build_self(parsed, payloads))
            self.assertEqual(rebuild.reconstruct(output)[1], expected)

    def test_truncation_and_wrong_decryption_are_rejected(self):
        with tempfile.TemporaryDirectory() as directory:
            p = Path(directory)/'module.suprx'; prefix = Path(directory)/'dump'
            data, expected, compressed = self_fixture(True)
            p.write_bytes(data)
            segment = Path(str(prefix)+'.seg0')
            segment.write_bytes(compressed[:3])
            with self.assertRaisesRegex(ValueError, 'truncated'):
                rebuild.reconstruct(p, prefix)
            wrong = bytearray(data); wrong[340] ^= 1; p.write_bytes(wrong)
            segment.write_bytes(compressed)
            with self.assertRaisesRegex(ValueError, 'SHA256 mismatch'):
                rebuild.reconstruct(p, prefix)


class SwapTests(unittest.TestCase):
    def test_candidate_rejected_before_device_commands(self):
        with tempfile.TemporaryDirectory() as directory, patch.object(modules, 'ROOT', Path(directory)), \
             patch.object(modules, 'validate', side_effect=ValueError('bad candidate')), \
             patch.object(modules, 'command') as command, patch.object(modules.subprocess, 'check_output') as read:
            with self.assertRaisesRegex(ValueError, 'bad candidate'):
                modules.exchange('unused', Path('bad'), 'install')
            command.assert_not_called(); read.assert_not_called()

    def test_failed_readback_restores_exact_original(self):
        original = b'original module'; new = b'replacement module'; remote = [original]; writes = []
        def validate(path, for_game=False):
            return {'sha256': hashlib.sha256(Path(path).read_bytes()).hexdigest()}
        def upload(args, input, check):
            writes.append(input)
            remote[0] = input[:-1] if input == new else input
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory); candidate = root/'new'; candidate.write_bytes(new)
            with patch.object(modules, 'ROOT', root), patch.object(modules, 'validate', side_effect=validate), \
                 patch.object(modules, 'command'), patch.object(modules.time, 'sleep'), \
                 patch.object(modules.subprocess, 'check_output', side_effect=lambda args: remote[0]), \
                 patch.object(modules.subprocess, 'run', side_effect=upload):
                with self.assertRaisesRegex(RuntimeError, 'readback mismatch'):
                    modules.exchange('unused', candidate, 'install')
            self.assertEqual(writes, [new, original])
            self.assertEqual(remote[0], original)
            self.assertEqual(next((root/'work/fmod-swaps').glob('*/original.suprx')).read_bytes(), original)

if __name__ == '__main__':
    unittest.main()
