"""Original banks must survive setup, migration and interrupted writes unchanged."""

import os
from pathlib import Path
import unittest

from tools.tests import test_assetprep as fixtures


@unittest.skipUnless(fixtures.GAME and fixtures.HOST.is_file(),
                     "Set CV_PREP_GAME and build the assetprep host executable")
class OriginalBankTests(fixtures.FixtureTest):
    def prepare_source(self):
        source = fixtures.tiny_source(fixtures.GAME, self.path)
        self.banks = sorted((source / "Content/FMOD/Desktop").glob("*.bank"))
        self.originals = {bank.name: bank.read_bytes() for bank in self.banks}
        (self.path / "Saves").mkdir()
        self.save = self.path / "Saves/0.celeste"
        self.save.write_bytes(b"latest player progress")
        self.settings = self.path / "graphics.cfg"
        self.settings.write_bytes(b"player graphics settings")
        return source

    def assert_complete(self, source):
        self.assertEqual((self.path / ".assetprep/complete").read_bytes(), b"CVVNZ001\n")
        self.assertFalse((self.path / ".assetprep/in-progress").exists())
        for name, original in self.originals.items():
            self.assertEqual((source / "Content/FMOD/Desktop" / name).read_bytes(), original)
            self.assertEqual((self.path / "Content/FMOD/Desktop" / name).read_bytes(), original)
        self.assertEqual(self.save.read_bytes(), b"latest player progress")
        self.assertEqual(self.settings.read_bytes(), b"player graphics settings")

    def test_original_copy_needs_no_decoder_and_repairs_corruption(self):
        source = self.prepare_source()
        # Conversion would fail immediately with this missing codebook file.
        environment = dict(os.environ, CV_PREP_VORBIS_SETUP=str(self.path / "absent"))
        fixtures.execute("run-original", source, self.path, env=environment)
        self.assert_complete(source)
        bank = self.path / "Content/FMOD/Desktop/music.bank"
        before = bank.stat().st_mtime_ns
        fixtures.execute("run-original", source, self.path, env=environment)
        self.assertEqual(bank.stat().st_mtime_ns, before)
        bank.write_bytes(b"interrupted or damaged output")
        fixtures.execute("run-original", source, self.path, env=environment)
        self.assert_complete(source)
        self.assertFalse((self.path / ".assetprep/audio").exists())

    def test_converted_install_migrates_and_resumes_without_touching_saves(self):
        source = self.prepare_source()
        fixtures.execute("run", source, self.path)
        self.assertEqual((self.path / ".assetprep/complete").read_bytes(), b"CVSETUP1\n")
        bank = self.path / "Content/FMOD/Desktop/ui.bank"
        self.assertNotEqual(bank.read_bytes(), self.originals[bank.name])
        texture = self.path / "Content/Graphics/Atlases/Gameplay0.cvtx"
        texture_before = (texture.read_bytes(), texture.stat().st_mtime_ns)
        fixtures.execute("run-original", source, self.path, 300, code=3)
        self.assertTrue((self.path / ".assetprep/in-progress").exists())
        self.assertFalse((self.path / ".assetprep/complete").exists())
        fixtures.execute("run-original", source, self.path)
        self.assert_complete(source)
        self.assertEqual((texture.read_bytes(), texture.stat().st_mtime_ns), texture_before)

    def test_insufficient_space_does_not_publish_an_original_bank_install(self):
        source = self.prepare_source()
        environment = dict(os.environ, CV_PREP_TEST_FREE_BYTES="0")
        fixtures.execute("run-original", source, self.path, code=1, env=environment)
        self.assertTrue((self.path / ".assetprep/in-progress").exists())
        self.assertFalse((self.path / ".assetprep/complete").exists())
        self.assertFalse((self.path / "Content").exists())
        fixtures.execute("run-original", source, self.path)
        self.assert_complete(source)


if __name__ == "__main__":
    unittest.main()
