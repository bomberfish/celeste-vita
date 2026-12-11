"""On-device converter regressions, using its host build of the same C++ core.

Build instructions: docs/on-device-setup.md. Set CV_PREP_GAME to a read-only
vanilla installation to also run real-bank, portrait and resume integration.
No game files are included in these fixtures.
"""
from pathlib import Path
import math
import os
import random
import resource
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import unittest
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
import fsb5rt
import bankstream
import package

HOST = Path(os.environ.get('CV_PREP_HOST', ROOT / 'work/assetprep/host/assetprep-host'))
ATLAS = ROOT / 'work/assetprep/atlasconv'
GAME = Path(os.environ['CV_PREP_GAME']) if os.environ.get('CV_PREP_GAME') else None
ENV = dict(os.environ, CV_PREP_VORBIS_SETUP=str(ROOT / 'dist/vita/Celeste/Content/FMOD/Desktop/fmod_vorbis_setup.bin'))


def execute(*args, code=0, env=None):
    result = subprocess.run([str(HOST), *map(str, args)], capture_output=True, text=True, env=env or ENV)
    if result.returncode != code:
        raise AssertionError(f'{args}: exit {result.returncode}, expected {code}\n{result.stdout}\n{result.stderr}')
    return result


def data_image(w, h, pixels, alpha=True):
    result = bytearray(struct.pack('<IIB', w, h, alpha))
    for r, g, b, a in pixels:
        result.append(1)
        if alpha:
            result.append(a)
        if a or not alpha:
            result.extend((b, g, r))
    return bytes(result)


def decode_fadpcm(data, channels, frames):
    """Independent decoder based on the public vgmstream format description."""
    coefs = [(0, 0), (60, 0), (122, 60), (115, 52), (98, 55), (0, 0), (0, 0)]
    output = []
    for block in range((frames + 255) // 256):
        decoded = []
        for channel in range(channels):
            start = (block * channels + channel) * 140
            filters, shifts, h1, h2 = struct.unpack_from('<IIhh', data, start)
            samples = []
            for n in range(256):
                group = n // 32
                c1, c2 = coefs[((filters >> (group * 4)) & 15) % 7]
                shift = (shifts >> (group * 4)) & 15
                q = (data[start + 12 + n // 2] >> ((n % 2) * 4)) & 15
                if q >= 8:
                    q -= 16
                value = max(-32768, min(32767, (q * (1 << (shift + 6)) + h1 * c1 - h2 * c2) // 64))
                h2, h1 = h1, value
                samples.append(value)
            decoded.append(samples)
        for i in range(min(256, frames - block * 256)):
            output.extend(channel[i] for channel in decoded)
    return output


def tiny_source(game, destination):
    """Small real-data fixture covering all transforms; never used as a game."""
    source = destination / 'source'
    names = ['Celeste.exe', 'FNA.dll', 'gamecontrollerdb.txt',
             'Content/Graphics/Portraits.xml', 'Content/Graphics/Atlases/Portraits.meta',
             'Content/Graphics/Atlases/Gameplay.meta', 'Content/Maps/9-Core.bin',
             'Content/Maps/LostLevels.bin', 'Content/Dialog/english.txt',
             'Content/FMOD/Desktop/Master Bank.bank', 'Content/FMOD/Desktop/Master Bank.strings.bank']
    for name in names:
        out = source / name
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(game / name, out)
    # Substitute small generated textures so tests also cover odd dimensions.
    for name in ['Gameplay0.data', 'Portraits/madeline/normal00.data', 'Mountain/moon.data']:
        out = source / 'Content/Graphics/Atlases' / name
        out.parent.mkdir(parents=True, exist_ok=True)
        out.write_bytes(data_image(9, 7, [(23, 51, 80, 128)] * 63))
    bank = bytearray((game / 'Content/FMOD/Desktop/ui.bank').read_bytes())
    fsb = fsb5rt.parse(bank[bank.index(b'FSB5'):])
    fsb.samples = fsb.samples[:4]
    # This reduced fixture is never played. Keep its wave references valid after
    # discarding samples, so strict metadata validation can remain enabled.
    def remap_waves(start, end):
        while start + 8 <= end:
            tag, length = struct.unpack_from('<4sI', bank, start)
            body = start + 8
            if tag == b'LIST':
                remap_waves(body + 4, body + length)
            elif tag == b'WAV ':
                index = struct.unpack_from('<I', bank, body + 22)[0]
                if index >= len(fsb.samples):
                    struct.pack_into('<I', bank, body + 22, 0)
            start = body + length + (length & 1)
    remap_waves(12, len(bank))
    small, _ = fsb5rt.splice_into_bank(bank, fsb5rt.emit(fsb))
    for name in ['ui', 'sfx', 'dlc_sfx', 'music', 'dlc_music']:
        (source / f'Content/FMOD/Desktop/{name}.bank').write_bytes(small)
    # These must never reach the prepared installation.
    (source / 'Saves').mkdir()
    (source / 'Saves/0.celeste').write_text('source save must not be copied')
    (source / 'libhost.dylib').write_text('not an asset')
    return source


class FixtureTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.path = Path(self.temp.name)


@unittest.skipUnless(HOST.is_file(), 'build the assetprep host test executable first')
class ConverterTests(FixtureTest):
    @unittest.skipUnless(ATLAS.is_file(), 'build the independent atlasconv reference first')
    def test_texture_matches_existing_converter(self):
        rng = random.Random(839)
        for w, h in [(1, 1), (1, 9), (7, 1), (3, 5), (17, 21), (32, 32)]:
            for alpha in [False, True]:
                pixels = []
                for _ in range(w * h):
                    a = rng.choice([0, 1, 40, 128, 255]) if alpha else 255
                    pixels.append(tuple(rng.randint(0, a) for _ in range(3)) + (a,))
                src, out, ref = [self.path / p for p in ['in.data', 'out.cvtx', 'ref.cvtx']]
                src.write_bytes(data_image(w, h, pixels, alpha))
                for half in [False, True]:
                    execute('texture', src, out, *(['half'] if half else []))
                    subprocess.run([str(ATLAS), '--hq', *(['--half'] if half else []), str(src), str(ref)], check=True, capture_output=True)
                    self.assertEqual(out.read_bytes(), ref.read_bytes(), (w, h, alpha, half))

    def test_bad_texture_retains_existing_output_and_cleans_temporary(self):
        src, out = self.path / 'in.data', self.path / 'out.cvtx'
        for bad in [b'', struct.pack('<IIB', 0, 2, 0), struct.pack('<IIB', 4097, 1, 0),
                    struct.pack('<IIB', 2, 2, 1) + bytes([0]), struct.pack('<IIB', 2, 2, 1) + bytes([4, 255, 1])]:
            src.write_bytes(bad)
            out.write_bytes(b'previous valid output')
            execute('texture', src, out, code=1)
            self.assertEqual(out.read_bytes(), b'previous valid output')
            self.assertFalse(Path(str(out) + '.prep-part').exists())
        # The original decoder tolerates a final run extending beyond the image.
        src.write_bytes(struct.pack('<IIB', 1, 1, 1) + bytes([255, 0]))
        execute('texture', src, out)

    def test_fadpcm_silence_quiet_signals_stereo_and_block_edges(self):
        for frames in [1, 31, 255, 256, 257, 4097]:
            for channels in [1, 2]:
                for amplitude in [0, 4, 64, 30000]:
                    pcm = [round(amplitude * math.sin(i * (0.11 if c == 0 else 0.23))) for i in range(frames) for c in range(channels)]
                    src, out = self.path / 'in.pcm', self.path / 'out.blocks'
                    src.write_bytes(struct.pack(f'<{len(pcm)}h', *pcm))
                    execute('fadpcm', src, out, channels)
                    self.assertEqual(out.stat().st_size, ((frames + 255) // 256) * channels * 140)
                    decoded = decode_fadpcm(out.read_bytes(), channels, frames)
                    rms = math.sqrt(sum((a - b) ** 2 for a, b in zip(pcm, decoded)) / len(pcm))
                    self.assertLessEqual(rms, max(1, amplitude * 0.025), (frames, channels, amplitude, rms))
                    if amplitude == 0:
                        self.assertEqual(decoded, pcm)

    def test_truncated_assemblies_and_portrait_metadata_are_rejected(self):
        (self.path / 'Celeste.exe').write_bytes(b'MZ' + bytes(62))
        (self.path / 'FNA.dll').write_bytes(b'MZ' + bytes(62))
        execute('validate', self.path, code=1)
        folder = self.path / 'Content/Graphics/Atlases'
        folder.mkdir(parents=True)
        (folder.parent / 'Portraits.xml').write_text('<Sprites><Madeline path="madeline/" /></Sprites>')
        (folder / 'Portraits.meta').write_bytes(b'\0\0\0\0\x80')
        execute('portraits', self.path, self.path / 'result', code=1)

    def test_interrupted_publication_rename_recovery_and_short_write(self):
        def limit_writes():
            resource.setrlimit(resource.RLIMIT_FSIZE, (1024, 1024))
            signal.signal(signal.SIGXFSZ, signal.SIG_IGN)
        subprocess.run([str(HOST.parent / 'assetprep-file-tests'), str(self.path)],
                       env=dict(ENV, CV_PREP_TEST_SHORT_WRITE='1'), preexec_fn=limit_writes,
                       check=True, capture_output=True)


@unittest.skipUnless(GAME and HOST.is_file(), 'set CV_PREP_GAME to an original Celeste 1.4.0.0 installation')
class GameIntegrationTests(FixtureTest):
    def test_large_music_streaming_preserves_all_other_metadata(self):
        source = GAME / 'Content/FMOD/Desktop/music.bank'
        original = source.read_bytes()
        offset = original.index(b'FSB5')
        samples = fsb5rt.parse(original[offset:]).samples
        expected, changes = bankstream.stream_large_music(original, samples)
        self.assertEqual(len(changes), 3)
        output = self.path / 'music.prefix'
        execute('music-stream-prefix', source, output)
        self.assertEqual(output.read_bytes(), expected[:offset])
        self.assertEqual(expected[offset:], original[offset:])

    def test_portrait_transforms_match_host_packager(self):
        expected = self.path / 'expected'
        package.stage_portrait_scale(str(GAME), str(expected), self.fail)
        package.stage_portrait_meta(str(GAME), str(expected), self.fail)
        execute('portraits', GAME, self.path / 'actual')
        self.assertEqual((self.path / 'actual/Portraits.meta').read_bytes(), (expected / 'Content/Graphics/Atlases/Portraits.meta').read_bytes())
        def semantic(path):
            def node(el):
                return el.tag, el.attrib, (el.text or '').strip(), [node(c) for c in el]
            return node(ET.parse(path).getroot())
        self.assertEqual(semantic(self.path / 'actual/Portraits.xml'), semantic(expected / 'Content/Graphics/Portraits.xml'))

    def test_resume_corrupt_output_low_space_and_source_save_isolation(self):
        source = tiny_source(GAME, self.path)
        (self.path / 'Saves').mkdir()
        save = self.path / 'Saves/0.celeste'
        save.write_bytes(b'latest player progress')
        config = self.path / 'graphics.cfg'
        config.write_bytes(b'player preferences')
        originals = {p.relative_to(source): p.read_bytes() for p in source.rglob('*') if p.is_file()}
        execute('validate', source)
        execute('run', source, self.path, code=1, env=dict(ENV, CV_PREP_TEST_FREE_BYTES='0'))
        self.assertFalse((self.path / '.assetprep/complete').exists())
        execute('run', source, self.path, 300, code=3)
        self.assertTrue((self.path / '.assetprep/in-progress').exists())
        self.assertFalse((self.path / '.assetprep/complete').exists())
        execute('run', source, self.path)
        self.assertTrue((self.path / '.assetprep/complete').exists())
        self.assertFalse((self.path / '.assetprep/in-progress').exists())
        self.assertEqual(save.read_bytes(), b'latest player progress')
        self.assertEqual(config.read_bytes(), b'player preferences')
        self.assertFalse((self.path / 'libhost.dylib').exists())
        self.assertEqual(originals, {p.relative_to(source): p.read_bytes() for p in source.rglob('*') if p.is_file()})
        texture = self.path / 'Content/Graphics/Atlases/Gameplay0.cvtx'
        bank = self.path / 'Content/FMOD/Desktop/ui.bank'
        archive = self.path / 'Content/cvtx.pak'
        good_texture, good_archive = texture.read_bytes(), archive.read_bytes()
        unchanged = bank.stat().st_mtime_ns
        # An absent toggle can be an intentional player preference. Rerunning
        # setup must not turn it back on once initial defaults were applied.
        toggle = self.path / 'decorative-lite.txt'
        toggle.unlink()
        execute('run', source, self.path)
        self.assertFalse(toggle.exists())
        self.assertEqual(bank.stat().st_mtime_ns, unchanged)
        texture.write_bytes(b'corrupt')
        archive.write_bytes(b'corrupt')
        execute('run', source, self.path)
        self.assertEqual(texture.read_bytes(), good_texture)
        self.assertEqual(archive.read_bytes(), good_archive)
        self.assertEqual(bank.stat().st_mtime_ns, unchanged)
        # Every rebuilt RIFF length, FSB name table, frame count and codec header.
        for name in ['ui', 'sfx', 'dlc_sfx', 'music', 'dlc_music']:
            converted = (self.path / f'Content/FMOD/Desktop/{name}.bank').read_bytes()
            codec = struct.unpack_from('<I', converted, converted.index(b'FSB5') + 24)[0]
            self.assertEqual(codec, 11 if name == 'dlc_music' else 16)
            subprocess.run([sys.executable, str(ROOT / 'tools/verify-bank-codec.py'), str(self.path / f'Content/FMOD/Desktop/{name}.bank'), str(source / f'Content/FMOD/Desktop/{name}.bank')], check=True, capture_output=True)
        # Missing a bank must not be certified as a complete new install.
        (source / 'Content/FMOD/Desktop/dlc_sfx.bank').unlink()
        execute('validate', source, code=1)

    def test_modified_runtime_references_are_rejected_in_both_assemblies(self):
        source = tiny_source(GAME, self.path)
        for name in ['Celeste.exe', 'FNA.dll']:
            path = source / name
            original = path.read_bytes()
            self.assertIn(b'mscorlib\0', original)
            path.write_bytes(original.replace(b'mscorlib\0', b'MonoModX\0'))
            execute('validate', source, code=1)
            path.write_bytes(original)
        execute('validate', source)


if __name__ == '__main__':
    unittest.main()
