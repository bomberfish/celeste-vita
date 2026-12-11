#!/usr/bin/env python3
"""Compile the actual target-switch/resolve functions with recording surfaces."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]


def function(source, name):
    match = re.search(r'^static void ' + re.escape(name) + r'\([^;{]*\)\s*\{',
                      source, re.MULTILINE)
    if match is None:
        raise ValueError('Missing driver function: ' + name)
    end = match.end()
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[match.start():end]


with tempfile.TemporaryDirectory(prefix='gxm-resolve-') as temporary:
    directory = Path(temporary)
    driver = (ROOT / 'src/fna3d_gxm/FNA3D_Driver_GXM.c').read_text()
    names = ('GXM_INTERNAL_FlushTargetBeforeUnbind',
             'GXM_UNLOCKED_SetRenderTargets', 'GXM_UNLOCKED_ResolveTarget')
    (directory / 'resolve-order-functions.inc').write_text(
        '\n\n'.join(function(driver, name) for name in names))
    executable = directory / 'test'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(ROOT / 'ext/FNA3D/include'), '-I' + str(directory),
                    str(ROOT / 'src/fna3d_gxm/tests/resolve-order-test.c'),
                    '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
