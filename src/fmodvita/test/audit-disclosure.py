#!/usr/bin/env python3
"""Derives the honesty inventory for src/fmodvita straight from the sources.

Why this exists: the inventory in docs/fmod-abi.md used to be hand-written, and
it drifted -- stale line numbers, and no-op sites that were never listed at all.
Anything a reader is asked to trust about "what does not really work" is now
generated from in-code markers, so the doc and the code cannot disagree.

Two marker categories, each a comment tag in the source:

  NO-OP:     returns success or a fixed answer WITHOUT doing the named work,
             because in this design the named work is genuinely empty
             (everything streams, so "make the samples resident" has nothing
             to do).  Every one of these must appear in docs/fmod-abi.md 5.
  DEGRADED:  a real implementation less capable than FMOD's, or an answer
             derived from a heuristic rather than from decoded bank data.

Refusals -- entry points that return a real FMOD error rather than pretend --
are counted rather than listed individually.

The last section is the one that can fail the script: it finds EXPORTED entry
points whose body does nothing but validate arguments and `return FMOD_OK`, and
which carry no marker.  Those are silent stubs, and the script exits non-zero
if it finds any, so it can be wired into a check.

Usage: audit-disclosure.py [--markdown]
"""
import os
import re
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
SRCDIR = os.path.join(HERE, '..', 'src')
FILES = ['util.c', 'fsb5.c', 'vorbis_setup.c', 'bank.c', 'mixer.c',
         'core_api.c', 'studio_api.c']


def blank_noncode(text):
    """Replace the contents of comments, string literals and character literals
    with spaces, preserving line structure and every other byte position.  Brace
    counting on the raw text is wrong: studio_api.c's parse_guid() contains the
    character literal '{', which by itself made a naive scanner treat the rest of
    the file as one function body."""
    out = []
    i, n = 0, len(text)
    state = None            # None | 'line' | 'block' | 'str' | 'chr'
    while i < n:
        c = text[i]
        nxt = text[i + 1] if i + 1 < n else ''
        if state is None:
            if c == '/' and nxt == '/':
                state = 'line'; out.append('  '); i += 2; continue
            if c == '/' and nxt == '*':
                state = 'block'; out.append('  '); i += 2; continue
            if c == '"':
                state = 'str'; out.append(' '); i += 1; continue
            if c == "'":
                state = 'chr'; out.append(' '); i += 1; continue
            out.append(c); i += 1; continue
        # inside something: keep newlines, blank everything else
        if c == '\n':
            out.append('\n')
            if state == 'line':
                state = None
            i += 1; continue
        if state == 'block' and c == '*' and nxt == '/':
            state = None; out.append('  '); i += 2; continue
        if state in ('str', 'chr'):
            if c == '\\':
                out.append('  '); i += 2; continue
            if (state == 'str' and c == '"') or (state == 'chr' and c == "'"):
                state = None; out.append(' '); i += 1; continue
        out.append(' '); i += 1
    return ''.join(out).split('\n')


FUNC_RE = re.compile(
    r'^(?:static\s+)?(?:FMOD_RESULT|void|int|unsigned\s+int|unsigned|float|long|'
    r'char|size_t|FMOD_BOOL|FV_Voice|FV_VoiceState|FSB5_Decoder|FMOD_GUID|'
    r'const\s+\w+)\s*\*?\s*([A-Za-z_][A-Za-z0-9_]*)\s*\(')


def functions(code):
    """[(name, defLine, bodyOpenLine, bodyCloseLine)] over BLANKED lines, all
    1-based inclusive."""
    out = []
    i = 0
    while i < len(code):
        m = FUNC_RE.match(code[i])
        if not m:
            i += 1
            continue
        # Walk forward to the body's opening brace; bail out on a prototype.
        j, opened = i, False
        while j < len(code) and j <= i + 20:
            if '{' in code[j]:
                opened = True
                break
            if ';' in code[j]:
                break                          # prototype / declaration
            j += 1
        if not opened:
            i += 1
            continue
        start, depth = j, 0
        while j < len(code):
            depth += code[j].count('{') - code[j].count('}')
            if depth == 0:
                break
            j += 1
        out.append((m.group(1), i + 1, start + 1, j + 1))
        i = j + 1
    return out


def markers(fname, raw, funcs, tag):
    """An indented marker belongs to the function it sits inside; a marker at
    column 0 documents the NEXT function."""
    res = []
    for n, line in enumerate(raw, 1):
        if tag not in line:
            continue
        text = line.strip()
        text = re.sub(r'^/\*+\s*|^\*+\s*', '', text)
        text = re.sub(r'\s*\*/\s*$', '', text).strip()
        if line.startswith(('/*', ' *')):
            nxt = [f for f in funcs if f[1] > n]
            owner = nxt[0][0] if nxt else '(file scope)'
        else:
            inside = [f for f in funcs if f[2] <= n <= f[3]]
            owner = inside[-1][0] if inside else '(file scope)'
        res.append(('%s:%d' % (fname, n), owner, text))
    return res


# Body lines that are argument validation or bookkeeping, not real work.
NOISE = [
    re.compile(r'^\s*[{}]?\s*$'),
    re.compile(r'^\s*(FV_\w+|FMOD_\w+|const|unsigned|int|float|char|void|long|'
               r'size_t|double)[\w \t\*]*(;|=[^;]*;)\s*$'),
    re.compile(r'^\s*\(void\)[^;]*;\s*$'),
    re.compile(r'^\s*if\s*\(\s*r\s*!=\s*FMOD_OK\s*\)\s*return\s+r;\s*$'),
    re.compile(r'^\s*return\s+FMOD_OK;\s*$'),
]
# `if (<cond>) return FMOD_ERR_...;` is argument validation ONLY when the
# condition calls nothing.  FMOD_Studio_ParseID's whole implementation is
# `if (!parse_guid(idString, id)) return FMOD_ERR_INVALID_STRING;` -- treating
# that as validation would report a working function as a silent stub.
GUARD_RE = re.compile(r'^\s*if\s*\((?P<cond>[^;{]*)\)\s*return\s+'
                      r'FMOD_ERR_[A-Z_]+;\s*$')


def is_noise(line):
    if any(p.match(line) for p in NOISE):
        return True
    m = GUARD_RE.match(line)
    return bool(m) and '(' not in m.group('cond')


def bare_success(fname, code, funcs, marked):
    """EXPORTED entry points whose whole body is validation + `return FMOD_OK`
    and which carry no marker."""
    bad = []
    for name, dline, start, end in funcs:
        if not name.startswith('FMOD_'):
            continue                      # internal helpers are not the contract
        body = code[start:end - 1]
        if not any(re.match(r'^\s*return\s+FMOD_OK;\s*$', b) for b in body):
            continue
        if any(start <= ml <= end for ml in marked):
            continue
        if not [b for b in body if not is_noise(b)]:
            bad.append(('%s:%d' % (fname, dline), name))
    return bad


def main():
    md = '--markdown' in sys.argv
    tables = {'NO-OP:': [], 'DEGRADED:': []}
    refusals, silent, nfuncs = [], [], 0

    for fn in FILES:
        raw = open(os.path.join(SRCDIR, fn), encoding='utf-8',
                   errors='replace').read()
        code = blank_noncode(raw)
        rawl = raw.split('\n')
        funcs = functions(code)
        nfuncs += len(funcs)
        marked = set()
        for tag in tables:
            got = markers(fn, rawl, funcs, tag)
            tables[tag] += got
            marked.update(int(s.split(':')[1]) for s, _, _ in got)
        # core_api.c refuses through a helper (`return fv_core_unimpl();`)
        # rather than naming the code at each of its 320 entry points.
        n = sum(1 for l in code
                if 'return FMOD_ERR_UNIMPLEMENTED;' in l
                or 'return fv_core_unimpl();' in l)
        if n:
            refusals.append((fn, n))
        silent += bare_success(fn, code, funcs, marked)

    def show(title, rows):
        if md:
            print('\n**%s — %d site%s**\n' % (title, len(rows),
                                              '' if len(rows) == 1 else 's'))
            print('| Site | Function | Disclosure |')
            print('|---|---|---|')
            for site, f, t in rows:
                print('| `%s` | `%s` | %s |' % (site, f, t))
        else:
            print('\n=== %s: %d ===' % (title, len(rows)))
            for site, f, t in rows:
                print('  %-22s %-52s %s' % (site, f, t[:88]))

    show('NO-OP (success or fixed answer; the named work is genuinely empty)',
         tables['NO-OP:'])
    show('DEGRADED (real but less capable than FMOD, or a documented heuristic)',
         tables['DEGRADED:'])

    print('\n=== REFUSED (a real FMOD error rather than a fake success) ===')
    for fn, n in refusals:
        print('  %-16s %4d x FMOD_ERR_UNIMPLEMENTED' % (fn, n))

    print('\n=== SILENT STUBS (exported, body is only validation + '
          'return FMOD_OK, no marker) ===')
    for site, name in silent:
        print('  %-22s %s' % (site, name))
    if not silent:
        print('  none')
    print('\n(%d function definitions scanned across %d files)'
          % (nfuncs, len(FILES)))
    return 1 if silent else 0


if __name__ == '__main__':
    sys.exit(main())
