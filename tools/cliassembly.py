#!/usr/bin/env python3
"""
cliassembly.py -- read the assembly identity and references out of a .NET PE
file, with nothing but the standard library.

package.py needs this to tell three installs apart without depending on Mono
being present on the user's machine:

  * vanilla Celeste 1.4.0.0  -- references mscorlib 4.0.0.0 and FNA 21.3.5.0
  * Everest "legacy"         -- Celeste.exe rewritten in place by MonoMod, so it
                                references Celeste.Mod.mm / MonoMod.* as well
  * Everest "core"           -- Celeste.exe converted to .NET Core by
                                NETCoreifier, so it references System.Runtime
                                instead of mscorlib

A raw byte search is not good enough for that: the string "System.Runtime"
occurs in the #Strings heap of a *vanilla* Celeste.exe too (verified on the
Steam depot build).  Only the AssemblyRef table settles it, so this walks the
real metadata: PE headers -> CLI header -> metadata root -> #~ table stream ->
row sizes of tables 0x00..0x22 -> AssemblyRef (0x23).

Layout per ECMA-335 6th edition, partition II.  This module only ever opens
files for reading.
"""

import struct
import sys

# ---------------------------------------------------------------- tables ----
# Column notation: 'u1'/'u2'/'u4'/'u8' fixed width, 'S' #Strings index,
# 'G' #GUID index, 'B' #Blob index, ('t', table) simple row index,
# ('c', name) coded index.
_TABLES = {
    0x00: ["u2", "S", "G", "G", "G"],                                    # Module
    0x01: [("c", "ResolutionScope"), "S", "S"],                          # TypeRef
    0x02: ["u4", "S", "S", ("c", "TypeDefOrRef"), ("t", 0x04), ("t", 0x06)],
    0x03: [("t", 0x04)],                                                 # FieldPtr
    0x04: ["u2", "S", "B"],                                              # Field
    0x05: [("t", 0x06)],                                                 # MethodPtr
    0x06: ["u4", "u2", "u2", "S", "B", ("t", 0x08)],                     # MethodDef
    0x07: [("t", 0x08)],                                                 # ParamPtr
    0x08: ["u2", "u2", "S"],                                             # Param
    0x09: [("t", 0x02), ("c", "TypeDefOrRef")],                          # InterfaceImpl
    0x0A: [("c", "MemberRefParent"), "S", "B"],                          # MemberRef
    0x0B: ["u1", "u1", ("c", "HasConstant"), "B"],                       # Constant
    0x0C: [("c", "HasCustomAttribute"), ("c", "CustomAttributeType"), "B"],
    0x0D: [("c", "HasFieldMarshal"), "B"],                               # FieldMarshal
    0x0E: ["u2", ("c", "HasDeclSecurity"), "B"],                         # DeclSecurity
    0x0F: ["u2", "u4", ("t", 0x02)],                                     # ClassLayout
    0x10: ["u4", ("t", 0x04)],                                           # FieldLayout
    0x11: ["B"],                                                         # StandAloneSig
    0x12: [("t", 0x02), ("t", 0x14)],                                    # EventMap
    0x13: [("t", 0x14)],                                                 # EventPtr
    0x14: ["u2", "S", ("c", "TypeDefOrRef")],                            # Event
    0x15: [("t", 0x02), ("t", 0x17)],                                    # PropertyMap
    0x16: [("t", 0x17)],                                                 # PropertyPtr
    0x17: ["u2", "S", "B"],                                              # Property
    0x18: ["u2", ("t", 0x06), ("c", "HasSemantics")],                    # MethodSemantics
    0x19: [("t", 0x02), ("c", "MethodDefOrRef"), ("c", "MethodDefOrRef")],
    0x1A: ["S"],                                                         # ModuleRef
    0x1B: ["B"],                                                         # TypeSpec
    0x1C: ["u2", ("c", "MemberForwarded"), "S", ("t", 0x1A)],            # ImplMap
    0x1D: ["u4", ("t", 0x04)],                                           # FieldRVA
    0x1E: ["u4", "u4"],                                                  # EncLog
    0x1F: ["u4"],                                                        # EncMap
    0x20: ["u4", "u2", "u2", "u2", "u2", "u4", "B", "S", "S"],           # Assembly
    0x21: ["u4"],                                                        # AssemblyProcessor
    0x22: ["u4", "u4", "u4"],                                            # AssemblyOS
    0x23: ["u2", "u2", "u2", "u2", "u4", "B", "S", "S", "B"],            # AssemblyRef
    0x24: ["u4", ("t", 0x23)],                                           # AsmRefProcessor
    0x25: ["u4", "u4", "u4", ("t", 0x23)],                               # AsmRefOS
    0x26: ["u4", "S", "B"],                                              # File
    0x27: ["u4", "u4", "S", "S", ("c", "Implementation")],               # ExportedType
    0x28: ["u4", "u4", "S", ("c", "Implementation")],                    # ManifestResource
    0x29: [("t", 0x02), ("t", 0x02)],                                    # NestedClass
    0x2A: ["u2", "u2", ("c", "TypeOrMethodDef"), "S"],                   # GenericParam
    0x2B: [("c", "MethodDefOrRef"), "B"],                                # MethodSpec
    0x2C: [("t", 0x2A), ("c", "TypeDefOrRef")],                          # GenericParamConstraint
}

# (tag bits, tables the tag selects; None = reserved/unused tag value)
_CODED = {
    "TypeDefOrRef":       (2, [0x02, 0x01, 0x1B]),
    "HasConstant":        (2, [0x04, 0x08, 0x17]),
    "HasCustomAttribute": (5, [0x06, 0x04, 0x01, 0x02, 0x08, 0x09, 0x0A, 0x00,
                               0x0E, 0x17, 0x14, 0x11, 0x1A, 0x1B, 0x20, 0x23,
                               0x26, 0x27, 0x28, 0x2A, 0x2C, 0x2B]),
    "HasFieldMarshal":    (1, [0x04, 0x08]),
    "HasDeclSecurity":    (2, [0x02, 0x06, 0x20]),
    "MemberRefParent":    (3, [0x02, 0x01, 0x1A, 0x06, 0x1B]),
    "HasSemantics":       (1, [0x14, 0x17]),
    "MethodDefOrRef":     (1, [0x06, 0x0A]),
    "MemberForwarded":    (1, [0x04, 0x06]),
    "Implementation":     (2, [0x26, 0x23, 0x27]),
    "CustomAttributeType": (3, [None, None, 0x06, 0x0A, None]),
    "ResolutionScope":    (2, [0x00, 0x1A, 0x23, 0x01]),
    "TypeOrMethodDef":    (1, [0x02, 0x06]),
}

_ASSEMBLY_TABLE = 0x20
_ASSEMBLYREF_TABLE = 0x23


class NotManagedError(Exception):
    """The file is not a readable managed PE assembly."""


class AssemblyInfo(object):
    def __init__(self, path):
        self.path = path
        self.runtime_version = ""   # metadata root version, e.g. "v4.0.30319"
        self.name = ""
        self.version = (0, 0, 0, 0)
        self.refs = []              # [(name, (maj, min, build, rev)), ...]

    def ref_names(self):
        return set(n for n, _v in self.refs)

    def ref_version(self, name):
        for n, v in self.refs:
            if n == name:
                return v
        return None

    def version_str(self):
        return "%d.%d.%d.%d" % self.version

    def __repr__(self):
        return "<AssemblyInfo %s %s refs=%d>" % (
            self.name, self.version_str(), len(self.refs))


def _u16(b, o):
    return struct.unpack_from("<H", b, o)[0]


def _u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def _rva_to_off(sections, rva):
    for va, vsize, raw_ptr, raw_size in sections:
        span = max(vsize, raw_size)
        if va <= rva < va + span:
            return raw_ptr + (rva - va)
    raise NotManagedError("RVA 0x%x is outside every section" % rva)


def _cstr(b, o):
    end = b.index(b"\0", o)
    return b[o:end].decode("utf-8", "replace")


def read(path):
    """Parse ``path`` and return an AssemblyInfo. Raises NotManagedError."""
    with open(path, "rb") as f:
        data = f.read()

    if len(data) < 0x40 or data[0:2] != b"MZ":
        raise NotManagedError("not a PE file (no MZ header)")
    pe = _u32(data, 0x3C)
    if pe + 24 > len(data) or data[pe:pe + 4] != b"PE\0\0":
        raise NotManagedError("not a PE file (no PE signature)")

    n_sections = _u16(data, pe + 6)
    opt_size = _u16(data, pe + 20)
    opt = pe + 24
    magic = _u16(data, opt)
    if magic == 0x10B:
        dd = opt + 96
    elif magic == 0x20B:
        dd = opt + 112
    else:
        raise NotManagedError("unknown optional header magic 0x%x" % magic)

    sec_base = opt + opt_size
    sections = []
    for i in range(n_sections):
        s = sec_base + i * 40
        if s + 40 > len(data):
            raise NotManagedError("truncated section table")
        sections.append((_u32(data, s + 12), _u32(data, s + 8),
                         _u32(data, s + 20), _u32(data, s + 16)))

    # DataDirectory[14] = CLI header
    cli_rva = _u32(data, dd + 14 * 8)
    cli_size = _u32(data, dd + 14 * 8 + 4)
    if cli_rva == 0 or cli_size == 0:
        raise NotManagedError("no CLI header: this is a native PE, not managed")
    cli = _rva_to_off(sections, cli_rva)
    md_rva = _u32(data, cli + 8)
    md = _rva_to_off(sections, md_rva)

    if data[md:md + 4] != b"BSJB":
        raise NotManagedError("bad metadata signature")
    ver_len = _u32(data, md + 12)
    info = AssemblyInfo(path)
    info.runtime_version = data[md + 16:md + 16 + ver_len].split(b"\0")[0]\
        .decode("ascii", "replace")
    p = md + 16 + ((ver_len + 3) & ~3)
    p += 2  # Flags
    n_streams = _u16(data, p)
    p += 2

    streams = {}
    for _ in range(n_streams):
        off = _u32(data, p)
        size = _u32(data, p + 4)
        name = _cstr(data, p + 8)
        streams[name] = (md + off, size)
        p += 8 + ((len(name) + 1 + 3) & ~3)

    tbl_name = "#~" if "#~" in streams else ("#-" if "#-" in streams else None)
    if tbl_name is None:
        raise NotManagedError("no #~ or #- metadata table stream")
    if "#Strings" not in streams:
        raise NotManagedError("no #Strings heap")
    str_off, str_size = streams["#Strings"]
    tbl_off, _tbl_size = streams[tbl_name]

    heap_sizes = data[tbl_off + 6]
    str_idx = 4 if (heap_sizes & 0x01) else 2
    guid_idx = 4 if (heap_sizes & 0x02) else 2
    blob_idx = 4 if (heap_sizes & 0x04) else 2
    valid = struct.unpack_from("<Q", data, tbl_off + 8)[0]

    q = tbl_off + 24
    rows = {}
    for t in range(64):
        if valid & (1 << t):
            rows[t] = _u32(data, q)
            q += 4
    if _ASSEMBLYREF_TABLE not in rows and _ASSEMBLY_TABLE not in rows:
        raise NotManagedError("no Assembly or AssemblyRef table")

    def simple_idx(t):
        return 4 if rows.get(t, 0) >= 0x10000 else 2

    def coded_idx(name):
        bits, tables = _CODED[name]
        biggest = 0
        for t in tables:
            if t is not None:
                biggest = max(biggest, rows.get(t, 0))
        return 4 if biggest >= (1 << (16 - bits)) else 2

    def col_size(c):
        if c == "u1":
            return 1
        if c == "u2":
            return 2
        if c == "u4":
            return 4
        if c == "u8":
            return 8
        if c == "S":
            return str_idx
        if c == "G":
            return guid_idx
        if c == "B":
            return blob_idx
        kind, arg = c
        return simple_idx(arg) if kind == "t" else coded_idx(arg)

    def row_size(t):
        return sum(col_size(c) for c in _TABLES[t])

    def read_string(off_in_heap):
        if off_in_heap == 0:
            return ""
        if off_in_heap >= str_size:
            raise NotManagedError("#Strings index out of range")
        return _cstr(data, str_off + off_in_heap)

    def read_idx(off, width):
        return _u16(data, off) if width == 2 else _u32(data, off)

    # Walk to the table we want, skipping the ones before it.
    def table_start(target):
        cur = q
        for t in sorted(rows):
            if t == target:
                return cur
            if t not in _TABLES:
                raise NotManagedError("unknown metadata table 0x%02x" % t)
            cur += rows[t] * row_size(t)
        return None

    # Assembly (identity of this file)
    at = table_start(_ASSEMBLY_TABLE)
    if at is not None and rows.get(_ASSEMBLY_TABLE, 0) >= 1:
        cols = _TABLES[_ASSEMBLY_TABLE]
        offs, acc = [], 0
        for c in cols:
            offs.append(acc)
            acc += col_size(c)
        info.version = (_u16(data, at + offs[1]), _u16(data, at + offs[2]),
                        _u16(data, at + offs[3]), _u16(data, at + offs[4]))
        info.name = read_string(read_idx(at + offs[7], str_idx))

    # AssemblyRef
    rt = table_start(_ASSEMBLYREF_TABLE)
    if rt is not None:
        cols = _TABLES[_ASSEMBLYREF_TABLE]
        offs, acc = [], 0
        for c in cols:
            offs.append(acc)
            acc += col_size(c)
        rsize = acc
        for i in range(rows.get(_ASSEMBLYREF_TABLE, 0)):
            r = rt + i * rsize
            ver = (_u16(data, r + offs[0]), _u16(data, r + offs[1]),
                   _u16(data, r + offs[2]), _u16(data, r + offs[3]))
            nm = read_string(read_idx(r + offs[6], str_idx))
            info.refs.append((nm, ver))

    return info


def main(argv):
    if len(argv) > 1 and argv[1] in ("-h", "--help"):
        sys.stdout.write(__doc__ +
                         "\nusage: cliassembly.py <assembly> [<assembly>...]\n")
        return 0
    if len(argv) < 2:
        sys.stderr.write("usage: cliassembly.py <assembly> [<assembly>...]\n")
        return 2
    rc = 0
    for path in argv[1:]:
        try:
            a = read(path)
        except (NotManagedError, OSError, IndexError, struct.error) as exc:
            print("%s: NOT MANAGED: %s" % (path, exc))
            rc = 1
            continue
        print("%s" % path)
        print("  runtime  %s" % a.runtime_version)
        print("  assembly %s %s" % (a.name, a.version_str()))
        for n, v in a.refs:
            print("  ref      %s %d.%d.%d.%d" % ((n,) + v))
    return rc


if __name__ == "__main__":
    sys.exit(main(sys.argv))
