#!/usr/bin/env python3
"""Profile the fixed-size fields of a .bank object chunk, to find what a field is.

Host-only, read-only, and it reads the player's own banks -- nothing from a bank
is redistributed, and this prints statistics, never audio.

The bank format is reverse-engineered (docs/fmod-abi.md 6), and the honest way to
identify a field inside a fixed-size chunk like INST (123 bytes, uniform) is to
look at the distribution of every candidate offset across thousands of real
instances rather than to guess from one. A gain, for example, should be
float-plausible everywhere, bounded, and actually vary between a music bed and a
menu click.

That test is also how a plausible-looking field gets ruled OUT, which is what
happened the first time this was run: offset 16 is dB-shaped (-11..0, never
positive) and looks exactly like an authored volume, and it is 0.0 for 10201 of
10232 instruments -- so applying it would change nothing about the mix level, and
the "clipping comes from dropped authored volumes" theory died here. Keeping the
tool means the next such question is a command rather than an afternoon.

Usage: tools/bankfields.py <bank>... [--chunk INST] [--size 123]
"""
import struct, sys, collections

def chunks(b, off, end):
    while off + 8 <= end:
        tag = b[off:off+4].decode('latin1')
        size, = struct.unpack_from('<I', b, off+4)
        body = off + 8
        stop = min(body + size, end)
        form = b[body:body+4].decode('latin1') if tag == 'LIST' and size >= 4 else None
        yield tag, form, (body+4 if form else body), stop
        off = body + size + (size & 1)

def walk(b, off, end, d=0):
    for tag, form, bo, be in chunks(b, off, end):
        yield tag, form, bo, be, d
        if tag == 'LIST':
            yield from walk(b, bo, be, d+1)

args = [a for a in sys.argv[1:]]
CHUNK, SIZE = 'INST', 123
if '--chunk' in args:
    i = args.index('--chunk'); CHUNK = args[i+1]; del args[i:i+2]
if '--size' in args:
    i = args.index('--size'); SIZE = int(args[i+1]); del args[i:i+2]

bodies = []
for path in args:
    data = open(path, 'rb').read()
    if data[:4] != b'RIFF' or data[8:12] != b'FEV ':
        continue
    end = 8 + struct.unpack_from('<I', data, 4)[0]
    for tag, form, bo, be, d in walk(data, 12, end):
        if tag == CHUNK and be - bo == SIZE:
            bodies.append(data[bo:be])
print("%s bodies of %d bytes: %d" % (CHUNK, SIZE, len(bodies)))
if not bodies:
    raise SystemExit("none found; check --chunk/--size")

SANE = []
for off in range(0, SIZE - 3):
    vals = [struct.unpack_from('<f', b, off)[0] for b in bodies]
    finite = [v for v in vals if v == v and abs(v) != float('inf')]
    if len(finite) != len(vals):
        continue
    # A gain lives in a modest range and is not all-identical.
    if not all(-100.0 <= v <= 100.0 for v in finite):
        continue
    uniq = len(set(round(v, 6) for v in finite))
    if uniq < 2:
        continue
    lo, hi = min(finite), max(finite)
    ones = sum(1 for v in finite if abs(v - 1.0) < 1e-6)
    zeros = sum(1 for v in finite if v == 0.0)
    SANE.append((off, uniq, lo, hi, ones, zeros))

print("\noff  uniq      min       max   ==1.0   ==0.0")
for off, uniq, lo, hi, ones, zeros in SANE:
    print("%3d %5d %9.4g %9.4g %6d %6d" % (off, uniq, lo, hi, ones, zeros))
