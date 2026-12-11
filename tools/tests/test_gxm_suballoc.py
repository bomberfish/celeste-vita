"""Compile the production slab allocator against a checked host memory backend."""

from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]
FIXTURE = ROOT / "tools/tests/gxm-suballoc"


class SuballocTests(unittest.TestCase):
    def test_lifetimes_and_pressure(self):
        with tempfile.TemporaryDirectory(prefix="gxm-suballoc-") as temporary:
            executable = Path(temporary) / "check"
            subprocess.run([
                "cc", "-std=c11", "-g", "-O1", "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer", "-I" + str(FIXTURE),
                "-I" + str(ROOT / "src/fna3d_gxm"),
                str(FIXTURE / "check.c"),
                str(ROOT / "src/fna3d_gxm/gxm_suballoc.c"),
                "-o", str(executable),
            ], check=True)
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
