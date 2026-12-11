#!/usr/bin/env python3
"""gen_pinvoke.py — turn .def files into the C table vita_dl.c includes.

Usage:
    gen_pinvoke.py <out.inc> <in1.def> [in2.def ...]

See src/monovita/vita_pinvoke.def for the input format and
src/monovita/vita_dl.h for why the table exists and why every symbol is
emitted as a weak reference.

Deliberately dependency-free (stdlib only) and deterministic: the output is
byte-identical for identical inputs, so it does not defeat build caching.
"""

import os
import re
import sys

IDENT = re.compile(r"^[A-Za-z_][A-Za-z0-9_]*$")

# Keep this in exact lockstep with normalise_module() in vita_dl.c. If the two
# disagree, a module listed in a .def becomes unreachable at runtime — the
# nastiest possible failure mode here, because the table looks correct.
_VER_TAIL = re.compile(r"-[0-9]+(\.[0-9]+)*$")


def normalise_module(name):
    """Canonical key for a module name, matching vita_dl.c's normalise_module."""
    s = name.replace("\\", "/")
    s = s.rsplit("/", 1)[-1]              # basename
    if s[:3].lower() == "lib" and len(s) > 3:
        s = s[3:]                          # drop a leading "lib"
    # Drop .dll / .dylib / .so plus any numeric .N tails ("libSDL2-2.0.so.0").
    while True:
        low = s.lower()
        if low.endswith(".dll"):
            s = s[:-4]; continue
        if low.endswith(".dylib"):
            s = s[:-6]; continue
        if low.endswith(".so"):
            s = s[:-3]; continue
        m = re.search(r"\.[0-9]+$", s)
        if m:
            s = s[:m.start()]; continue
        break
    s = _VER_TAIL.sub("", s)               # "SDL2-2.0" -> "SDL2"
    return s.lower()


def die(msg):
    sys.stderr.write("gen_pinvoke: error: %s\n" % msg)
    raise SystemExit(1)


def warn(msg):
    sys.stderr.write("gen_pinvoke: warning: %s\n" % msg)


def parse(paths):
    # canonical -> {"aliases": [...], "syms": [(entrypoint, c_symbol)],
    #               "seen": set(entrypoint), "origin": "file:line"}
    modules = {}
    order = []

    for path in paths:
        if not os.path.isfile(path):
            die("no such .def file: %s" % path)
        current = None
        with open(path, "r", encoding="utf-8") as fh:
            for lineno, raw in enumerate(fh, 1):
                where = "%s:%d" % (path, lineno)
                line = raw.split("#", 1)[0].strip()
                if not line:
                    continue

                if line.startswith("module "):
                    parts = line.split()[1:]
                    if not parts:
                        die("%s: 'module' with no name" % where)
                    canon, aliases = parts[0], parts[1:]
                    # Key on the normalised name so that a curated .def saying
                    # "module theorafile libtheorafile" and a generated one
                    # saying "module libtheorafile theorafile" produce ONE
                    # module rather than two, the second of which the runtime
                    # resolver could never reach.
                    key = normalise_module(canon)
                    if key not in modules:
                        modules[key] = {
                            "canonical": canon,
                            "aliases": [],
                            "syms": [],
                            "seen": set(),
                            "origin": where,
                        }
                        order.append(key)
                    m = modules[key]
                    # Record every spelling we have been given, including the
                    # non-winning canonical, as an alias. Harmless, and it
                    # documents the mapping in the generated table.
                    for a in aliases + ([canon] if canon != m["canonical"] else []):
                        if a not in m["aliases"] and a != m["canonical"]:
                            m["aliases"].append(a)
                    current = key
                    continue

                if current is None:
                    die("%s: symbol '%s' appears before any 'module' line" % (where, line))

                if "=" in line:
                    ep, csym = (p.strip() for p in line.split("=", 1))
                else:
                    ep = csym = line

                if not IDENT.match(ep):
                    die("%s: '%s' is not a valid managed EntryPoint name" % (where, ep))
                if not IDENT.match(csym):
                    die("%s: '%s' is not a valid C identifier" % (where, csym))

                m = modules[current]
                if ep in m["seen"]:
                    warn("%s: duplicate entry %s/%s ignored (first definition wins)"
                         % (where, modules[current]["canonical"], ep))
                    continue
                m["seen"].add(ep)
                m["syms"].append((ep, csym))

    return modules, order


def c_string(s):
    return '"%s"' % s.replace("\\", "\\\\").replace('"', '\\"')


def cident(s):
    return re.sub(r"[^A-Za-z0-9_]", "_", s)


def weak_ident(csym):
    """Local C identifier standing in for the assembler symbol `csym`.

    Prefixed so it can never collide with a libc declaration, a GCC builtin,
    or another entry in the table.
    """
    return "monovita_pi_" + csym


def main(argv):
    if len(argv) < 3:
        sys.stderr.write(__doc__)
        return 2

    out_path, defs = argv[1], argv[2:]
    modules, order = parse(defs)

    # Every distinct C symbol needs exactly one weak extern declaration, even
    # if two modules reference it.
    all_csyms = sorted({c for m in modules.values() for (_, c) in m["syms"]})

    o = []
    w = o.append
    w("/* GENERATED by src/monovita/gen_pinvoke.py — DO NOT EDIT.")
    w(" *")
    w(" * Sources:")
    for d in defs:
        w(" *   %s" % d)
    w(" *")
    w(" * Included by vita_dl.c. See vita_dl.h for the design.")
    w(" */")
    w("")
    w("/* Each native symbol is declared twice over:")
    w(" *")
    w(" *   __asm__(\"<name>\")  binds a *locally unique* C identifier to the real")
    w(" *      assembler symbol. Without this, an entry like `malloc` would emit")
    w(" *      `extern void malloc (void)`, which conflicts with <stdlib.h>'s real")
    w(" *      declaration and with GCC's builtin of the same name")
    w(" *      (-Wbuiltin-declaration-mismatch). The alias sidesteps both while")
    w(" *      still taking the address of the genuine symbol.")
    w(" *")
    w(" *   __attribute__((weak))  makes the reference resolve to address 0 when")
    w(" *      nothing defines it, instead of breaking the link for the whole")
    w(" *      project. Libraries owned by other components (SDL2, FNA3D, FMOD)")
    w(" *      are not built yet; the resolver reports a zero address as")
    w(" *      \"declared but not linked\" and returns NULL, so Mono raises")
    w(" *      EntryPointNotFoundException naming the exact symbol.")
    w(" *")
    w(" * The `void (void)` signature is a placeholder: only the address is ever")
    w(" * taken, never a call through this declaration. */")
    for c in all_csyms:
        w("extern void %s (void) __asm__(%s) __attribute__((weak));"
          % (weak_ident(c), c_string(c)))
    w("")

    for key in order:
        m = modules[key]
        tag = cident(key)
        if m["aliases"]:
            w("static const char *const g_alias_%s[] = {" % tag)
            for a in m["aliases"]:
                w("\t%s," % c_string(a))
            w("\tNULL")
            w("};")
        w("static const monovita_dl_symbol_t g_syms_%s[] = {" % tag)
        for ep, csym in m["syms"]:
            w("\t{ %s, (void *) (uintptr_t) &%s }," % (c_string(ep), weak_ident(csym)))
        if not m["syms"]:
            # A zero-length array is not valid C; keep a sentinel so the
            # module can still be *found* (and report an empty symbol set)
            # rather than silently vanishing.
            w("\t{ NULL, NULL }")
        w("};")
        w("")

    w("static const monovita_dl_module_t g_modules[] = {")
    for key in order:
        m = modules[key]
        tag = cident(key)
        n = len(m["syms"])
        w("\t{ %s, %s, g_syms_%s, %u }," % (
            c_string(m["canonical"]),
            ("g_alias_%s" % tag) if m["aliases"] else "NULL",
            tag,
            n,
        ))
    w("};")
    w("")
    w("#define MONOVITA_DL_NMODULES "
      "((unsigned int) (sizeof (g_modules) / sizeof (g_modules[0])))")
    w("")

    text = "\n".join(o) + "\n"

    # Only rewrite when the content changed, so make/ninja does not rebuild
    # the world on every configure.
    if os.path.isfile(out_path):
        try:
            with open(out_path, "r", encoding="utf-8") as fh:
                if fh.read() == text:
                    return 0
        except OSError:
            pass

    d = os.path.dirname(os.path.abspath(out_path))
    if d:
        os.makedirs(d, exist_ok=True)
    with open(out_path, "w", encoding="utf-8") as fh:
        fh.write(text)

    total = sum(len(m["syms"]) for m in modules.values())
    sys.stderr.write("gen_pinvoke: %d modules, %d symbols -> %s\n"
                     % (len(order), total, out_path))
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
