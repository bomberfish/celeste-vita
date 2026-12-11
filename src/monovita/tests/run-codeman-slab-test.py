#!/usr/bin/env python3
"""Exercise the real slab allocator with a bounded, recording VM backend."""
from pathlib import Path
import subprocess


root = Path(__file__).resolve().parents[3]
source = (root / 'src/monovita/vita_codeman.c').read_text()
output = root / 'work/host/codeman-slabs'
output.mkdir(parents=True, exist_ok=True)


def between(start, end):
    first = source.index(start)
    return source[first:source.index(end, first)]


# Keep the allocator and flush implementations intact; only platform calls and
# locking are mocked. Hardware tests separately exercise VM-domain ownership.
parts = [
    '#include "vita_codeman.h"\n',
    between('#define CODE_PAGE_SIZE', '/* Serialises JIT compilation;'),
    between('static inline int\nbit_test', '/* ---------------------------------------------------------------------- */\n\nint\nvita_codeman_init'),
    between('void *\nvita_codeman_alloc', 'void\nvita_codeman_begin_write'),
    between('void\nvita_codeman_stats', 'void\nvita_codeman_write_state'),
]
(output / 'codeman-under-test.inc').write_text('\n'.join(parts))
binary = output / 'test'
subprocess.run([
    'cc', '-std=c11', '-g', '-O1', '-fsanitize=address,undefined',
    '-I' + str(output), '-I' + str(root / 'src/monovita'),
    str(root / 'src/monovita/tests/codeman-slabs-test.c'), '-o', str(binary),
], check=True)
subprocess.run([str(binary)], check=True)
