#!/usr/bin/env python3
"""Disassemble jitdump.bin records (name, addr, size, ARM code) with objdump."""
import re, struct, subprocess, sys, tempfile, os
data = open(sys.argv[1], 'rb').read()
only = sys.argv[2] if len(sys.argv) > 2 else None
i = 0
while i < len(data):
    end = data.index(b'\0', i)
    name = data[i:end].decode(); i = end + 1
    addr, size = struct.unpack_from('<II', data, i); i += 8
    code = data[i:i + size]; i += size
    if only and only not in name:
        continue
    print(f'==== {name} @ {addr:#x} ({size} bytes)')
    with tempfile.NamedTemporaryFile(delete=False) as f:
        f.write(code)
    out = subprocess.run(['arm-vita-eabi-objdump', '-D', '-b', 'binary', '-marm',
                          f'--adjust-vma={addr:#x}', f.name], capture_output=True, text=True).stdout
    os.unlink(f.name)
    print('\n'.join(l for l in out.splitlines() if re.match(r'^\s*[0-9a-f]+:\t', l)))
