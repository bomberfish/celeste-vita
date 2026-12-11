#!/usr/bin/env python3
"""Generate public NID stubs; reads no proprietary FMOD binaries."""
import hashlib
import os
from pathlib import Path
import re
import struct
import subprocess

root = Path(__file__).resolve().parent
sdk = Path(os.environ.get('VITASDK', '/usr/local/vitasdk'))
sources = list(root.glob('*.c')) + [root / '../venezia-vorbis/studio_virtual_probe.c']
referenced = set()
for source in sources:
    referenced.update(re.findall(r'\bFMOD_[A-Za-z0-9_]+\b', source.read_text()))
declared = set()
for header in ('fmod.h', 'fmod_studio.h'):
    declared.update(re.findall(r'\bFMOD_RESULT\s+(FMOD_[A-Za-z0-9_]+)\s*\(',
                              (root / '../../src/fmodvita/include' / header).read_text()))
# Include function-pointer references in the shared adapter probe, too.
# RegisterCodec has a separate, version-specific stub in register_codec.S.
names = sorted((referenced & declared) - {'FMOD_RESULT', 'FMOD_System_RegisterCodec'})
for suffix, library, nid in [('', 'libfmodstudio', 0x332d83bb), ('-logging', 'libfmodstudioL', 0x574785fe)]:
    text = ('version: 0x1\nfirmware: 3.60\nmodules:\n  FMODStudio:\n    nid: 0x48F6CBA8\n'
            '    libraries:\n      '+library+':\n        nid: 0x%08X\n' % nid +
            '        kernel: false\n        functions:\n')
    for name in names:
        number = struct.unpack('<I', hashlib.sha1(name.encode()).digest()[:4])[0]
        text += '          %s: 0x%08X\n' % (name, number)
    yaml = root/('fmod'+suffix+'.yml')
    yaml.write_text(text)
    stubs = root/('stubs'+suffix)
    stubs.mkdir(exist_ok=True)
    subprocess.run([str(sdk/'bin/vita-libs-gen'), str(yaml), str(stubs)], check=True)
print('Generated', len(names), 'function stubs for each library')
