#!/usr/bin/env python3
"""Run the Vita mapping code against a bounded, recording kernel allocator."""
from pathlib import Path
import re
import subprocess


root = Path(__file__).resolve().parents[3]
output = root / 'work/host/mmap-aligned'
output.mkdir(parents=True, exist_ok=True)
source = (root / 'src/monovita/vita_mmap.c').read_text()
# Keep mapping, alignment, span bookkeeping and unmapping intact. Exclude only
# platform includes and the POSIX aliases, which would override the host libc.
source = source[:source.index('\nvoid *\nmmap (')]
source = re.sub(r'^#include .*\n', '', source, flags=re.MULTILINE)
(output / 'mmap-under-test.inc').write_text(source)
binary = output / 'test'
subprocess.run([
    'cc', '-std=c11', '-g', '-O1', '-fsanitize=address,undefined',
    '-I' + str(output), '-I' + str(root / 'src/monovita'),
    str(root / 'src/monovita/tests/mmap-aligned-test.c'), '-o', str(binary),
], check=True)
subprocess.run([str(binary)], check=True)
subprocess.run([str(binary), 'control'], check=True)
