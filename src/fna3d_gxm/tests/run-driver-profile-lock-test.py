#!/usr/bin/env python3
"""Exercise real driver locking and uploads with profiling enabled and disabled."""

from pathlib import Path
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[3]
source = (ROOT / "src/fna3d_gxm/FNA3D_Driver_GXM.c").read_text()
start = source.index("#define GXM_LOCK(driverData)")
end = source.index("\nstatic void GXM_SwapBuffers(", start)
with tempfile.TemporaryDirectory(prefix="gxm-profile-lock-") as temporary:
    directory = Path(temporary)
    (directory / "driver-profile-lock.inc").write_text(source[start:end])
    finish_start = source.index("static void GXM_INTERNAL_Finish(")
    finish_end = source.index("\n/* Diagnostic only:", finish_start)
    upload_start = source.index("static void GXM_INTERNAL_SetBufferData(")
    upload_end = source.index("\nstatic void GXM_UNLOCKED_SetVertexBufferData(", upload_start)
    (directory / "driver-profile-upload.inc").write_text(
        source[finish_start:finish_end] + "\n" + source[upload_start:upload_end]
    )
    executable = directory / "test"
    subprocess.run([
        "cc", "-std=c99", "-D_XOPEN_SOURCE=700", "-Wall", "-Wextra", "-Werror",
        "-pthread", "-I" + str(directory),
        str(ROOT / "src/fna3d_gxm/tests/driver-profile-lock-test.c"),
        "-o", str(executable),
    ], check=True)
    subprocess.run([str(executable)], check=True)
