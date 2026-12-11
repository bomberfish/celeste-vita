#!/usr/bin/env python3
"""Compile the actual driver setters against a recording GXM test context."""
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[3]
DRIVER = ROOT / 'src/fna3d_gxm/FNA3D_Driver_GXM.c'


def function(source, name):
    definition = re.search(r'^static \w+ ' + re.escape(name) + r'\([^;{]*\)\s*\{',
                           source, re.MULTILINE)
    if definition is None:
        raise ValueError('Missing driver definition: ' + name)
    start = definition.start()
    opening = definition.end() - 1
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


with tempfile.TemporaryDirectory(prefix='gxm-depth-') as directory:
    directory = Path(directory)
    source = DRIVER.read_text()
    names = ('GXM_INTERNAL_DepthIsAbsent', 'GXM_INTERNAL_ApplyStencilState',
             'GXM_UNLOCKED_SetDepthStencilState', 'GXM_INTERNAL_ApplyViewport',
             'GXM_INTERNAL_ApplyScissor', 'GXM_UNLOCKED_SetViewport',
             'GXM_UNLOCKED_SetScissorRect')
    (directory / 'depth-state-functions.inc').write_text(
        '\n\n'.join(function(source, name) for name in names))
    executable = directory / 'depth-state-test'
    subprocess.run(['cc', '-std=c99', '-Wall', '-Wextra', '-Werror',
                    '-I' + str(ROOT / 'ext/FNA3D/include'), '-I' + str(directory),
                    str(ROOT / 'src/fna3d_gxm/tests/depth-state-test.c'),
                    '-o', str(executable)], check=True)
    subprocess.run([str(executable)], check=True)
