#!/usr/bin/env python3
"""Generate the preparer's weak native-FMOD imports from public symbol NIDs."""
from pathlib import Path
import hashlib
import re
import struct
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
out = Path(sys.argv[1]); sdk = Path(sys.argv[2])
out.mkdir(parents=True, exist_ok=True)
names = sorted(set(re.findall(r'\b(FMOD_\w+)\s*\(', (root/'src/assetprep/audio_vita.cpp').read_text())))
text = ('version: 0x1\nfirmware: 3.60\nmodules:\n  FMODStudio:\n    nid: 0x48F6CBA8\n'
        '    libraries:\n      libfmodstudio:\n        nid: 0x332d83bb\n        kernel: false\n        functions:\n')
for name in names:
    text += '          %s: 0x%08X\n' % (name, struct.unpack('<I', hashlib.sha1(name.encode()).digest()[:4])[0])
yaml = out/'fmod.yml'; yaml.write_text(text)
subprocess.run([str(sdk/'bin/vita-libs-gen'), str(yaml), str(out/'stubs')], check=True, stdout=subprocess.DEVNULL)
