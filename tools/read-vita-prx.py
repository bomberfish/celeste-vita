#!/usr/bin/env python3
"""Read a Vita SELF/PRX's module info: name, exported libraries, imported libraries.

WHY THIS EXISTS. Bringing up the official libfmodstudio.suprx cost a night to two
bugs that this script answers directly, and both had misleading symptoms:

  1. `strings libfmodstudio.suprx | grep FMOD` finds nothing, which looks like the
     file is still encrypted. It is not. A SELF's segments are zlib-COMPRESSED
     (compression == 2) independently of whether they are encrypted, so a decrypted
     module still has ~7.95 bits/byte of entropy and no readable strings. The
     authoritative test is the segment_info encryption field, where -- note the
     inverted-looking values -- 1 means ENCRYPTED and 2 means PLAIN.

  2. The export library name cannot be guessed from the filename. libfmodstudio.suprx
     is the module `FMODStudio` and exports the library `libfmodstudio`. Imports
     resolve by library NID, so guessing "fmodstudio" yields NID 0xfc9a0528 against
     the real 0x332d83bb and every symbol silently fails to bind.

It also prints the import list, which is the only reliable way to know what must
already be resident before sceKernelLoadStartModule can succeed -- that call does
NOT recursively load dependencies, it only resolves against modules already in the
process, and it reports the failure as a bare MODULEMGR_NO_LIB (0x8002D003) naming
no symbol or library.

Stock firmware modules under vs0: are encrypted, so only their header can be read.
Modules decrypted with FAGDec's "DECRYPT (SELF)" can be read in full.

Usage:
    tools/read-vita-prx.py libfmodstudio.suprx [more.suprx ...]
    tools/read-vita-prx.py --nids libfmodstudio.suprx   # dump every export NID
"""

import argparse
import collections
import math
import os
import struct
import sys
import zlib

ELFMAG = b'\x7fELF'
# segment_info.encryption. Counter-intuitive, and getting it backwards is what made
# a correctly decrypted file look encrypted for hours.
ENC_ENCRYPTED, ENC_PLAIN = 1, 2
COMP_PLAIN, COMP_ZLIB = 1, 2


class Prx:
    def __init__(self, path):
        self.path = path
        with open(path, 'rb') as stream:
            d = stream.read()
        self.data = d
        if d[:4] != b'SCE\0':
            raise ValueError('not a SELF (magic %r); a raw ELF is not supported'
                             % d[:4])
        h = struct.unpack_from('<IIHHIQQQQQQQQQQQQQ', d, 0)
        (_, self.version, self.sdk_type, self.header_type, _, self.header_len,
         self.elf_filesize, _, _, _, self.appinfo_off, self.elf_off,
         self.phdr_off, _, self.seginfo_off, _, _, _) = h
        self.auth_id, self.vendor_id, self.self_type, self.sys_ver, _ = \
            struct.unpack_from('<QIIQQ', d, self.appinfo_off)
        self.e_type, = struct.unpack_from('<H', d, self.elf_off + 16)
        self.e_entry, = struct.unpack_from('<I', d, self.elf_off + 24)
        nph, = struct.unpack_from('<H', d, self.elf_off + 0x2c)
        self.segs = []
        for i in range(nph):
            ph = struct.unpack_from('<8I', d, self.phdr_off + i * 32)
            off, size, comp, _, enc, _ = struct.unpack_from(
                '<QQIIII', d, self.seginfo_off + i * 32)
            raw = d[off:off + size]
            payload, err = b'', None
            if enc == ENC_ENCRYPTED:
                err = 'encrypted'
            elif comp == COMP_ZLIB:
                try:
                    payload = zlib.decompress(raw)
                except zlib.error as e:
                    err = 'zlib: %s' % e
            else:
                payload = raw
            self.segs.append(dict(ph=ph, off=off, size=size, comp=comp, enc=enc,
                                  data=payload, err=err, entropy=entropy(raw)))

    @property
    def encrypted(self):
        return any(s['enc'] == ENC_ENCRYPTED for s in self.segs)

    def seg_of(self, addr):
        """Map a module-info address to (segment index, offset)."""
        for i, s in enumerate(self.segs):
            base = s['ph'][2]
            span = max(s['ph'][5], len(s['data']))
            # Homebrew PRXs can place PT_LOAD segment zero at address 0. A
            # nonzero-address test hid all of their export names and NIDs.
            # Relocation segments also use address 0, but are not mapped loads.
            if s['ph'][0] == 1 and base <= addr < base + span:
                return i, addr - base
        return None, None

    def cstr(self, addr):
        i, off = self.seg_of(addr)
        if i is None:
            return '<unresolved 0x%08x>' % addr
        b = self.segs[i]['data']
        if off >= len(b):
            return '<oob>'
        end = b.find(b'\0', off)
        return b[off:end if end >= 0 else len(b)].decode('ascii', 'replace')

    def module_info(self):
        """SceModuleInfo. For ET_SCE_RELEXEC, e_entry encodes segment<<30 | offset."""
        si, off = (self.e_entry >> 30) & 3, self.e_entry & 0x3fffffff
        b = self.segs[si]['data']
        if not b:
            raise ValueError('segment %d is not readable (%s)'
                             % (si, self.segs[si]['err']))
        attr, vminor, vmajor = struct.unpack_from('<HBB', b, off)
        name = b[off + 4:off + 4 + 27].split(b'\0')[0].decode('ascii', 'replace')
        f = struct.unpack_from('<13I', b, off + 32)
        return dict(seg=si, off=off, attributes=attr, version=(vmajor, vminor),
                    name=name, type=b[off + 4 + 27], gp=f[0],
                    export_top=f[1], export_end=f[2],
                    import_top=f[3], import_end=f[4], nid=f[5])

    def exports(self):
        mi = self.module_info()
        b = self.segs[mi['seg']]['data']
        out, o = [], mi['export_top']
        while o < mi['export_end']:
            size, ver, flags, nfunc = struct.unpack_from('<4H', b, o)
            if size == 0:
                break
            nvar, ntls, lnid, lname = struct.unpack_from('<4I', b, o + 8)
            nid_table, entry_table = struct.unpack_from('<2I', b, o + 24)
            nids = []
            si, ro = self.seg_of(nid_table)
            if si is not None:
                nb = self.segs[si]['data']
                for k in range(nfunc + nvar + ntls):
                    if ro + k * 4 + 4 <= len(nb):
                        nids.append(struct.unpack_from('<I', nb, ro + k * 4)[0])
            out.append(dict(name=self.cstr(lname) if lname else None, nid=lnid,
                            funcs=nfunc, vars=nvar, tls=ntls, nids=nids))
            o += size
        return out

    def imports(self):
        mi = self.module_info()
        b = self.segs[mi['seg']]['data']
        out, o = [], mi['import_top']
        while o < mi['import_end']:
            size, = struct.unpack_from('<H', b, o)
            if size == 0:
                break
            # Two layouts exist and they put library_nid in different places.
            if size == 0x34:
                nid_off = 0x10
            elif size == 0x24:
                nid_off = 0x0c
            else:
                out.append(dict(name='<unknown entry size 0x%x>' % size, nid=0,
                                funcs=0, vars=0))
                break
            _, ver, flags, nfunc, nvar, _ = struct.unpack_from('<6H', b, o)
            lnid, lname = struct.unpack_from('<2I', b, o + nid_off)
            out.append(dict(name=self.cstr(lname) if lname else '<none>',
                            nid=lnid, funcs=nfunc, vars=nvar))
            o += size
        return out


def entropy(buf):
    buf = buf[:8192]
    if len(buf) < 2:
        return 0.0
    n = len(buf)
    return -sum((c / n) * math.log2(c / n)
                for c in collections.Counter(buf).values())


def report(path, dump_nids=False):
    print('=== %s (%d bytes)' % (os.path.basename(path), os.path.getsize(path)))
    try:
        p = Prx(path)
    except (ValueError, struct.error) as e:
        print('  cannot read: %s' % e)
        return 1
    print('  sdk_type=0x%04x self_type=%d auth_id=0x%016x e_type=0x%x'
          % (p.sdk_type, p.self_type, p.auth_id, p.e_type))
    for i, s in enumerate(p.segs):
        state = 'ENCRYPTED' if s['enc'] == ENC_ENCRYPTED else 'plain'
        print('    seg%d vaddr=0x%08x size=%-8d %s%s entropy=%.2f%s'
              % (i, s['ph'][2], s['size'], state,
                 ' +zlib' if s['comp'] == COMP_ZLIB else '', s['entropy'],
                 '' if not s['err'] else '  [%s]' % s['err']))
    if p.encrypted:
        print('  segments are encrypted -- module info unreadable offline.')
        print('  (stock firmware modules under vs0: are always in this state;')
        print('   FAGDec\'s "DECRYPT (SELF)" produces a readable one.)')
        return 0
    try:
        mi = p.module_info()
    except (ValueError, struct.error) as e:
        print('  module info unreadable: %s' % e)
        return 1
    print('  MODULE "%s"  nid=0x%08x  version=%d.%d  attributes=0x%x'
          % (mi['name'], mi['nid'], mi['version'][0], mi['version'][1],
             mi['attributes']))
    print('  --- exports (link against these) ---')
    for e in p.exports():
        label = e['name'] if e['name'] else '<module start/stop>'
        print('    library "%s" nid=0x%08x  funcs=%d vars=%d tls=%d'
              % (label, e['nid'], e['funcs'], e['vars'], e['tls']))
        if dump_nids and e['name']:
            for n in e['nids']:
                print('      0x%08x' % n)
    print('  --- imports (these must ALREADY be resident before loading) ---')
    for i in p.imports():
        print('    needs "%s" nid=0x%08x  funcs=%d vars=%d'
              % (i['name'], i['nid'], i['funcs'], i['vars']))
    return 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('files', nargs='+')
    ap.add_argument('--nids', action='store_true',
                    help='dump every exported NID, one per line')
    a = ap.parse_args()
    rc = 0
    for f in a.files:
        rc |= report(f, a.nids)
        print()
    return rc


if __name__ == '__main__':
    sys.exit(main())
