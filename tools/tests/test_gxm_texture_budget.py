"""Check the renderer's contiguous-memory cap and reserve boundaries."""

from pathlib import Path
import subprocess
import tempfile
import unittest


ROOT = Path(__file__).resolve().parents[2]


class TextureBudgetTests(unittest.TestCase):
    def test_allocation_boundaries(self):
        source = (ROOT / "src/fna3d_gxm/FNA3D_Driver_GXM.c").read_text()
        start = source.index("static int GXM_INTERNAL_TextureFitsPhycont(")
        end = source.index("\n}\n", start) + 3
        fixture = r"""
#include <assert.h>
#include <stddef.h>
#include <string.h>
#define SUB_DIRECT_BYTES (1024u * 1024u)
#define GXM_MEM_PHYCONT_NC_RW 3
#define SDL_memset memset
#define MIB (1024u * 1024u)
typedef struct { unsigned size; int size_phycont; } SceKernelFreeMemorySizeInfo;
static size_t held;
static int available, failure;
static size_t GXM_MemAllocated(int pool) { assert(pool == 3); return held; }
static int sceKernelGetFreeMemorySize(SceKernelFreeMemorySizeInfo *info)
{
    assert(info->size == sizeof(*info));
    info->size_phycont = available;
    return failure;
}
""" + source[start:end] + r"""
int main(void)
{
    available = 20 * MIB;
    assert(GXM_INTERNAL_TextureFitsPhycont(4096));
    available--;
    assert(!GXM_INTERNAL_TextureFitsPhycont(4096));
    available = 26 * MIB;
    held = 4 * MIB;
    assert(GXM_INTERNAL_TextureFitsPhycont(4096));
    held = 4 * MIB + 4096;
    assert(!GXM_INTERNAL_TextureFitsPhycont(4096));
    held = 7 * MIB;
    assert(GXM_INTERNAL_TextureFitsPhycont(MIB));
    assert(!GXM_INTERNAL_TextureFitsPhycont(MIB + 1));
    held = 8 * MIB;
    assert(!GXM_INTERNAL_TextureFitsPhycont(MIB));
    held = 9 * MIB;
    assert(!GXM_INTERNAL_TextureFitsPhycont(MIB));
    held = 0;
    assert(GXM_INTERNAL_TextureFitsPhycont(8 * MIB));
    assert(!GXM_INTERNAL_TextureFitsPhycont(8 * MIB + 1));
    available = 18 * MIB;
    assert(GXM_INTERNAL_TextureFitsPhycont(MIB + 1));
    available--;
    assert(!GXM_INTERNAL_TextureFitsPhycont(MIB + 1));
    available = -1;
    assert(!GXM_INTERNAL_TextureFitsPhycont(MIB));
    available = 26 * MIB;
    failure = -1;
    assert(!GXM_INTERNAL_TextureFitsPhycont(MIB));
    return 0;
}
"""
        with tempfile.TemporaryDirectory(prefix="gxm-texture-budget-") as temporary:
            directory = Path(temporary)
            (directory / "check.c").write_text(fixture)
            executable = directory / "check"
            subprocess.run([
                "cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                "-fsanitize=address,undefined", str(directory / "check.c"),
                "-o", str(executable),
            ], check=True)
            subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    unittest.main()
