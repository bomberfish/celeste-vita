#!/usr/bin/env python3
"""defs_from_assembly.py — derive a .def from a managed assembly's P/Invoke metadata.

Usage:
    defs_from_assembly.py <out.def> <Assembly.dll|Assembly.exe> [more ...]

Why this exists
---------------
The complete native surface of Celeste + FNA is roughly 900 DllImport entry
points across SDL2, FNA3D, FAudio, libtheorafile, fmod and fmodstudio. Typing
that list by hand into vita_pinvoke.def would be slow and, worse, untrustworthy
— a typo produces a symbol that silently never resolves. The assemblies already
carry the exact list in their ImplMap metadata table, so read it from there.

Output goes wherever you point it, and scripts/build-mono.sh does not run this:
it needs the user's game install, which is a read-only fixture. Generated .def
files belong in the build directory and are never committed, so nothing derived
from the game is redistributed.

Reads the ECMA-335 tables directly; no Mono, no pythonnet, no external
dependency. Implements only what is needed: PE section mapping, the CLI
metadata root, the #Strings heap, and the ImplMap / ModuleRef / MethodDef
tables.
"""

import os
import struct
import sys


def die(msg):
    sys.stderr.write("defs_from_assembly: error: %s\n" % msg)
    raise SystemExit(1)


# ---------------------------------------------------------------- PE parsing

class Image:
    def __init__(self, data):
        self.d = data
        if data[:2] != b"MZ":
            raise ValueError("not a PE file")
        pe = struct.unpack_from("<I", data, 0x3C)[0]
        if data[pe:pe + 4] != b"PE\0\0":
            raise ValueError("bad PE signature")
        coff = pe + 4
        nsec, = struct.unpack_from("<H", data, coff + 2)
        opt_size, = struct.unpack_from("<H", data, coff + 16)
        opt = coff + 20
        magic, = struct.unpack_from("<H", data, opt)
        if magic == 0x10B:      # PE32
            dd = opt + 96
        elif magic == 0x20B:    # PE32+
            dd = opt + 112
        else:
            raise ValueError("unknown optional header magic 0x%X" % magic)

        # Data directory 14 is the CLI header.
        self.cli_rva, self.cli_size = struct.unpack_from("<II", data, dd + 14 * 8)
        if self.cli_rva == 0:
            raise ValueError("not a managed assembly (no CLI header)")

        self.sections = []
        sec = opt + opt_size
        for i in range(nsec):
            o = sec + i * 40
            vsize, vaddr, rsize, raddr = struct.unpack_from("<IIII", data, o + 8)
            self.sections.append((vaddr, vsize, raddr, rsize))

    def off(self, rva):
        for vaddr, vsize, raddr, rsize in self.sections:
            if vaddr <= rva < vaddr + max(vsize, rsize):
                return raddr + (rva - vaddr)
        raise ValueError("RVA 0x%X is not in any section" % rva)


# ------------------------------------------------------- CLI metadata tables

# Row counts are variable; we only need to *skip* rows of tables we do not
# care about, so every table needs a size. Sizes depend on heap and coded-index
# widths, which is why this is more code than it looks like it should be.
TABLE_NAMES = {
    0x00: "Module", 0x01: "TypeRef", 0x02: "TypeDef", 0x04: "Field",
    0x06: "MethodDef", 0x08: "Param", 0x09: "InterfaceImpl",
    0x0A: "MemberRef", 0x0B: "Constant", 0x0C: "CustomAttribute",
    0x0D: "FieldMarshal", 0x0E: "DeclSecurity", 0x0F: "ClassLayout",
    0x10: "FieldLayout", 0x11: "StandAloneSig", 0x12: "EventMap",
    0x14: "Event", 0x15: "PropertyMap", 0x17: "Property",
    0x18: "MethodSemantics", 0x19: "MethodImpl", 0x1A: "ModuleRef",
    0x1B: "TypeSpec", 0x1C: "ImplMap", 0x1D: "FieldRVA",
    0x20: "Assembly", 0x21: "AssemblyProcessor", 0x22: "AssemblyOS",
    0x23: "AssemblyRef", 0x24: "AssemblyRefProcessor",
    0x25: "AssemblyRefOS", 0x26: "File", 0x27: "ExportedType",
    0x28: "ManifestResource", 0x29: "NestedClass",
    0x2A: "GenericParam", 0x2B: "MethodSpec", 0x2C: "GenericParamConstraint",
}


class Meta:
    def __init__(self, img):
        d = img.d
        cli = img.off(img.cli_rva)
        md_rva, md_size = struct.unpack_from("<II", d, cli + 8)
        md = img.off(md_rva)
        if d[md:md + 4] != b"BSJB":
            raise ValueError("bad metadata signature")
        vlen, = struct.unpack_from("<I", d, md + 12)
        p = md + 16 + vlen
        p += 2                                  # flags
        nstreams, = struct.unpack_from("<H", d, p)
        p += 2

        self.streams = {}
        for _ in range(nstreams):
            off, size = struct.unpack_from("<II", d, p)
            p += 8
            end = d.index(b"\0", p)
            name = d[p:end].decode("ascii")
            p = end + 1
            p = (p + 3) & ~3                    # 4-byte aligned
            self.streams[name] = (md + off, size)

        if "#Strings" not in self.streams:
            raise ValueError("no #Strings heap")
        self.strings_off, self.strings_size = self.streams["#Strings"]
        self.d = d

        tbl_name = "#~" if "#~" in self.streams else "#-"
        if tbl_name not in self.streams:
            raise ValueError("no #~ table stream")
        self._parse_tables(*self.streams[tbl_name])

    def string(self, idx):
        if idx == 0:
            return ""
        start = self.strings_off + idx
        end = self.d.index(b"\0", start)
        return self.d[start:end].decode("utf-8", "replace")

    def _parse_tables(self, off, size):
        d = self.d
        heap_sizes = d[off + 6]
        self.str_w = 4 if (heap_sizes & 0x01) else 2
        self.guid_w = 4 if (heap_sizes & 0x02) else 2
        self.blob_w = 4 if (heap_sizes & 0x04) else 2
        valid, sorted_ = struct.unpack_from("<QQ", d, off + 8)
        p = off + 24

        self.rows = {}
        for t in range(64):
            if valid & (1 << t):
                self.rows[t], = struct.unpack_from("<I", d, p)
                p += 4

        # Row layouts, expressed as lists of field widths. "S" = #Strings
        # index, "B" = #Blob, "G" = #GUID, an int = fixed byte width, a tuple
        # = simple index into those tables, a frozenset = coded index.
        self.table_off = {}
        for t in range(64):
            if t not in self.rows:
                continue
            self.table_off[t] = p
            p += self.rows[t] * self._row_size(t)
        self.tables_end = p

    def _simple(self, *tables):
        return 4 if any(self.rows.get(t, 0) >= (1 << 16) for t in tables) else 2

    def _coded(self, tables, bits):
        limit = 1 << (16 - bits)
        return 4 if any(self.rows.get(t, 0) >= limit for t in tables) else 2

    def _row_size(self, t):
        S, B, G = self.str_w, self.blob_w, self.guid_w
        TypeDefOrRef = self._coded((0x02, 0x01, 0x1B), 2)
        HasConstant = self._coded((0x04, 0x08, 0x17), 2)
        HasCustomAttribute = self._coded(
            (0x06, 0x04, 0x01, 0x02, 0x08, 0x09, 0x0A, 0x00, 0x0E, 0x17,
             0x14, 0x11, 0x1A, 0x1B, 0x20, 0x23, 0x26, 0x27, 0x28,
             0x2A, 0x2B, 0x2C), 5)
        HasFieldMarshal = self._coded((0x04, 0x08), 1)
        HasDeclSecurity = self._coded((0x02, 0x06, 0x20), 2)
        MemberRefParent = self._coded((0x02, 0x01, 0x1A, 0x06, 0x1B), 3)
        HasSemantics = self._coded((0x14, 0x17), 1)
        MethodDefOrRef = self._coded((0x06, 0x0A), 1)
        MemberForwarded = self._coded((0x04, 0x06), 1)
        Implementation = self._coded((0x26, 0x23, 0x27), 2)
        CustomAttributeType = self._coded((0x00, 0x00, 0x06, 0x0A, 0x00), 3)
        ResolutionScope = self._coded((0x00, 0x1A, 0x23, 0x02), 2)
        TypeOrMethodDef = self._coded((0x02, 0x06), 1)

        f = {
            0x00: [2, S, G, G, G],
            0x01: [ResolutionScope, S, S],
            0x02: [4, S, S, TypeDefOrRef, self._simple(0x04), self._simple(0x06)],
            0x04: [2, S, B],
            0x06: [4, 2, 2, S, B, self._simple(0x08)],
            0x08: [2, 2, S],
            0x09: [self._simple(0x02), TypeDefOrRef],
            0x0A: [MemberRefParent, S, B],
            0x0B: [1, 1, HasConstant, B],
            0x0C: [HasCustomAttribute, CustomAttributeType, B],
            0x0D: [HasFieldMarshal, B],
            0x0E: [2, HasDeclSecurity, B],
            0x0F: [2, 4, self._simple(0x02)],
            0x10: [4, self._simple(0x04)],
            0x11: [B],
            0x12: [self._simple(0x02), self._simple(0x14)],
            0x14: [2, S, TypeDefOrRef],
            0x15: [self._simple(0x02), self._simple(0x17)],
            0x17: [2, S, B],
            0x18: [2, self._simple(0x06), HasSemantics],
            0x19: [self._simple(0x02), MethodDefOrRef, MethodDefOrRef],
            0x1A: [S],
            0x1B: [B],
            0x1C: [2, MemberForwarded, S, self._simple(0x1A)],
            0x1D: [4, self._simple(0x04)],
            0x20: [4, 2, 2, 2, 2, 4, B, S, S],
            0x21: [4],
            0x22: [4, 4, 4],
            0x23: [2, 2, 2, 2, 4, B, S, S, B],
            0x24: [4, self._simple(0x23)],
            0x25: [4, 4, 4, self._simple(0x23)],
            0x26: [4, S, B],
            0x27: [4, 4, S, S, Implementation],
            0x28: [4, 4, S, Implementation],
            0x29: [self._simple(0x02), self._simple(0x02)],
            0x2A: [2, 2, TypeOrMethodDef, S],
            0x2B: [MethodDefOrRef, B],
            0x2C: [self._simple(0x2A), TypeDefOrRef],
        }
        if t not in f:
            raise ValueError("unhandled metadata table 0x%02X (%s)"
                             % (t, TABLE_NAMES.get(t, "?")))
        return sum(f[t])

    def read_rows(self, t, fields):
        """Yield tuples for table `t`; `fields` is the same width list."""
        if t not in self.rows:
            return
        base = self.table_off[t]
        rs = self._row_size(t)
        d = self.d
        for i in range(self.rows[t]):
            o = base + i * rs
            out = []
            for w in fields:
                if w == 2:
                    out.append(struct.unpack_from("<H", d, o)[0])
                elif w == 4:
                    out.append(struct.unpack_from("<I", d, o)[0])
                elif w == 1:
                    out.append(d[o])
                else:
                    raise ValueError("bad field width %r" % (w,))
                o += w
            yield tuple(out)


def extract(path):
    """Return {module_name: set(entry_point_name)} for one assembly."""
    with open(path, "rb") as fh:
        data = fh.read()
    img = Image(data)
    m = Meta(img)

    S = m.str_w
    MemberForwarded = m._coded((0x04, 0x06), 1)
    modref_w = m._simple(0x1A)

    # ModuleRef: one #Strings index per row.
    modrefs = [m.string(r[0]) for r in m.read_rows(0x1A, [S])]

    # MethodDef name, so an ImplMap with no explicit name still yields one.
    methoddef_names = [m.string(r[3]) for r in m.read_rows(0x06, [4, 2, 2, S, m.blob_w, m._simple(0x08)])]

    out = {}
    for _flags, forwarded, name_idx, scope in m.read_rows(
            0x1C, [2, MemberForwarded, S, modref_w]):
        if scope == 0 or scope > len(modrefs):
            continue
        module = modrefs[scope - 1]
        name = m.string(name_idx)
        if not name:
            # MemberForwarded is a coded index; tag 1 == MethodDef.
            tag = forwarded & 1
            row = forwarded >> 1
            if tag == 1 and 0 < row <= len(methoddef_names):
                name = methoddef_names[row - 1]
        if name:
            out.setdefault(module, set()).add(name)
    return out


ALIASES = {
    "SDL2": ["libSDL2-2.0.so.0", "SDL2.dll", "libSDL2-2.0.0.dylib"],
    "FNA3D": ["libFNA3D.so.0", "FNA3D.dll", "libFNA3D.0.dylib"],
    "FAudio": ["libFAudio.so.0", "FAudio.dll", "libFAudio.0.dylib"],
    "libtheorafile": ["theorafile", "libtheorafile.so.0"],
    "fmod": ["libfmod", "libfmod.so", "fmod.dll", "fmodL"],
    "fmodstudio": ["libfmodstudio", "libfmodstudio.so", "fmodstudio.dll", "fmodstudioL"],
}


def main(argv):
    if len(argv) < 3:
        sys.stderr.write(__doc__)
        return 2
    out_path, inputs = argv[1], argv[2:]

    merged = {}
    for p in inputs:
        if not os.path.isfile(p):
            die("no such assembly: %s" % p)
        try:
            got = extract(p)
        except Exception as exc:                # noqa: BLE001 - report and continue
            sys.stderr.write("defs_from_assembly: skipping %s: %s\n"
                             % (os.path.basename(p), exc))
            continue
        for mod, syms in got.items():
            merged.setdefault(mod, set()).update(syms)
        sys.stderr.write("defs_from_assembly: %s -> %d modules\n"
                         % (os.path.basename(p), len(got)))

    lines = [
        "# GENERATED by src/monovita/defs_from_assembly.py — DO NOT EDIT, DO NOT COMMIT.",
        "#",
        "# Derived from the P/Invoke (ImplMap) metadata of:",
    ]
    for p in inputs:
        lines.append("#   %s" % os.path.basename(p))
    lines += [
        "#",
        "# This file is build-directory output derived from the user's own game",
        "# install. It is not redistributable and must never be committed.",
        "",
    ]
    for mod in sorted(merged):
        al = ALIASES.get(mod, [])
        lines.append("module %s%s" % (mod, (" " + " ".join(al)) if al else ""))
        for s in sorted(merged[mod]):
            lines.append(s)
        lines.append("")

    with open(out_path, "w", encoding="utf-8") as fh:
        fh.write("\n".join(lines) + "\n")
    total = sum(len(v) for v in merged.values())
    sys.stderr.write("defs_from_assembly: %d modules, %d entry points -> %s\n"
                     % (len(merged), total, out_path))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
