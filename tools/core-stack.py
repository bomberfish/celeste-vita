#!/usr/bin/env python3
"""Dump stack words of a Vita core around an address and classify them.
usage: core-stack.py dump.psp2dmp sp [count]"""
import gzip, struct, sys
data = gzip.open(sys.argv[1]).read()
sp = int(sys.argv[2], 0); count = int(sys.argv[3]) if len(sys.argv) > 3 else 256
e_phoff, = struct.unpack_from('<I', data, 28); e_phnum, = struct.unpack_from('<H', data, 44)
segs = []
for i in range(e_phnum):
    p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz = struct.unpack_from('<6I', data, e_phoff + i * 32)
    if p_type == 1 and p_filesz: segs.append((p_vaddr, p_filesz, p_offset))
def read(addr, n=4):
    for va, sz, off in segs:
        if va <= addr and addr + n <= va + sz: return data[off + addr - va: off + addr - va + n]
    return None
print('segments:', ' '.join(f'{va:#x}+{sz:#x}' for va, sz, _ in segs))
for i in range(count):
    a = sp + i * 4; w = read(a)
    if w is None: print(f'{a:#x}: <not in dump>'); break
    v, = struct.unpack('<I', w)
    print(f'{a:#x}: {v:#010x}')
