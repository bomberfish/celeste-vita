#!/usr/bin/env python3
"""
cvtxcheck.py -- validate CVTX containers produced by atlasconv.

Checks every field of the 64-byte header for self-consistency and against the
actual file size, so a truncated, mis-sized or wrongly-flagged texture is caught
on the PC instead of producing garbage on the Vita.  With --against <dir> it
also re-reads each matching .data header and confirms the logical dimensions and
the UBC1/UBC3 choice agree with the source.

usage: cvtxcheck.py <file-or-dir> [...] [--against CONTENT_DIR]
       [--halved PREFIX[:n]] ... [--quiet]
exit status: 0 all valid, 1 at least one problem
"""

import os
import struct
import sys

MAGIC = b"CVTX"
HEADER_SIZE = 64
VERSION = 1

FMT_RGBA8888 = 0
FMT_UBC1 = 1
FMT_UBC3 = 3
FMT_NAME = {FMT_RGBA8888: "RGBA8888", FMT_UBC1: "UBC1", FMT_UBC3: "UBC3"}
FMT_BLOCK_BYTES = {FMT_RGBA8888: 4, FMT_UBC1: 8, FMT_UBC3: 16}

FLAG_SRC_HAS_ALPHA = 1 << 0
FLAG_EDGE_CLAMPED = 1 << 1
FLAG_RGB_BLED = 1 << 2
FLAG_PREMULTIPLIED = 1 << 3
FLAG_MIPS_BOX = 1 << 4
KNOWN_FLAGS = (FLAG_SRC_HAS_ALPHA | FLAG_EDGE_CLAMPED | FLAG_RGB_BLED
               | FLAG_PREMULTIPLIED | FLAG_MIPS_BOX)


def level_size(fmt, w, h):
    if fmt == FMT_RGBA8888:
        return w * h * 4
    return ((w + 3) // 4) * ((h + 3) // 4) * FMT_BLOCK_BYTES[fmt]


def payload_size(fmt, w, h, mips):
    total = 0
    for _ in range(mips):
        total += level_size(fmt, w, h)
        w = w // 2 if w > 1 else 1
        h = h // 2 if h > 1 else 1
    return total


class Header(object):
    pass


def parse(path):
    """Return (Header, [problems])."""
    problems = []
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        raw = f.read(HEADER_SIZE)
    h = Header()
    h.path = path
    h.file_size = size
    if len(raw) < HEADER_SIZE:
        problems.append("shorter than a %d-byte header (%d bytes)"
                        % (HEADER_SIZE, size))
        return h, problems
    if raw[0:4] != MAGIC:
        problems.append("bad magic %r, expected %r" % (raw[0:4], MAGIC))
        return h, problems

    (h.version, h.header_size) = struct.unpack_from("<HH", raw, 4)
    (h.format, h.flags, h.width, h.height, h.stored_width, h.stored_height,
     h.mip_count, h.data_offset, h.data_size, h.level0_size,
     h.block_bytes) = struct.unpack_from("<11I", raw, 8)
    h.reserved = struct.unpack_from("<3I", raw, 52)

    if h.version != VERSION:
        problems.append("version %d, this checker knows %d" % (h.version, VERSION))
    if h.header_size != HEADER_SIZE:
        problems.append("header_size %d, expected %d" % (h.header_size, HEADER_SIZE))
    if h.format not in FMT_NAME:
        problems.append("unknown format %d" % h.format)
        return h, problems
    if h.flags & ~KNOWN_FLAGS:
        problems.append("unknown flag bits 0x%x" % (h.flags & ~KNOWN_FLAGS))
    if any(h.reserved):
        problems.append("reserved words are not zero: %r" % (h.reserved,))
    if h.width == 0 or h.height == 0:
        problems.append("zero dimension %dx%d" % (h.width, h.height))
        return h, problems
    if h.mip_count < 1:
        problems.append("mip_count %d" % h.mip_count)
        return h, problems
    if h.block_bytes != FMT_BLOCK_BYTES[h.format]:
        problems.append("block_bytes %d, expected %d for %s"
                        % (h.block_bytes, FMT_BLOCK_BYTES[h.format],
                           FMT_NAME[h.format]))
    if h.data_offset != HEADER_SIZE:
        problems.append("data_offset %d, expected %d" % (h.data_offset, HEADER_SIZE))

    if h.format == FMT_RGBA8888:
        want_sw, want_sh = h.width, h.height
    else:
        want_sw = ((h.width + 3) // 4) * 4
        want_sh = ((h.height + 3) // 4) * 4
    if (h.stored_width, h.stored_height) != (want_sw, want_sh):
        problems.append("stored %dx%d, expected %dx%d for %dx%d %s"
                        % (h.stored_width, h.stored_height, want_sw, want_sh,
                           h.width, h.height, FMT_NAME[h.format]))
    clamped = bool(h.flags & FLAG_EDGE_CLAMPED)
    should_clamp = (h.format != FMT_RGBA8888
                    and (want_sw != h.width or want_sh != h.height))
    if clamped != should_clamp:
        problems.append("EDGE_CLAMPED flag is %s but %dx%d %s %s padding"
                        % (clamped, h.width, h.height, FMT_NAME[h.format],
                           "needs" if should_clamp else "needs no"))
    if bool(h.flags & FLAG_MIPS_BOX) != (h.mip_count > 1):
        problems.append("MIPS_BOX flag disagrees with mip_count %d" % h.mip_count)

    want_l0 = level_size(h.format, h.width, h.height)
    if h.level0_size != want_l0:
        problems.append("level0_size %d, expected %d" % (h.level0_size, want_l0))
    want_total = payload_size(h.format, h.width, h.height, h.mip_count)
    if h.data_size != want_total:
        problems.append("data_size %d, expected %d for %d mip level(s)"
                        % (h.data_size, want_total, h.mip_count))
    if size != HEADER_SIZE + h.data_size:
        problems.append("file is %d bytes, header describes %d"
                        % (size, HEADER_SIZE + h.data_size))
    return h, problems


def halvings_for(rel_posix, halved_prefixes):
    """How many times this container was deliberately downsampled.

    The packager stores some groups at reduced resolution (tools/package.py,
    HALVE / portrait_sprite_dirs), so for those a dimension mismatch against the
    source is the CORRECT outcome and must not be reported as damage. Without
    this the validation pass fails on every run that halves anything, and a
    permanently red check is one nobody reads.
    """
    for pref, n in halved_prefixes:
        if rel_posix.startswith(pref):
            return n
    return 0


def check_against_source(h, content_dir, cvtx_root, halved_prefixes=()):
    """Compare a CVTX header against the .data it came from."""
    problems = []
    r = os.path.relpath(h.path, cvtx_root)
    src = os.path.join(content_dir, r[:-len(".cvtx")] + ".data")
    if not os.path.isfile(src):
        return ["no source .data at %s" % src]
    with open(src, "rb") as f:
        head = f.read(9)
    if len(head) < 9:
        return ["source %s is truncated" % src]
    w, hh = struct.unpack_from("<ii", head, 0)
    has_alpha = head[8] == 1
    n_half = halvings_for(r.replace(os.sep, "/"), halved_prefixes)
    ew, eh = w, hh
    for _ in range(n_half):
        ew = max(1, ew // 2)
        eh = max(1, eh // 2)
    if (ew, eh) != (h.width, h.height):
        if n_half:
            problems.append("dims %dx%d but a %dx-halved source .data of %dx%d "
                            "should give %dx%d"
                            % (h.width, h.height, n_half, w, hh, ew, eh))
        else:
            problems.append("dims %dx%d but source .data is %dx%d"
                            % (h.width, h.height, w, hh))
    if has_alpha != bool(h.flags & FLAG_SRC_HAS_ALPHA):
        problems.append("SRC_HAS_ALPHA flag is %s but the source says %s"
                        % (bool(h.flags & FLAG_SRC_HAS_ALPHA), has_alpha))
    if not has_alpha and h.format == FMT_UBC3:
        problems.append("stored UBC3 although the source has no alpha channel")
    return problems


def main(argv):
    targets, content_dir, quiet = [], None, False
    halved_prefixes = []
    i = 1
    while i < len(argv):
        a = argv[i]
        if a == "--against":
            i += 1
            content_dir = argv[i]
        elif a == "--halved":
            # --halved <content-relative prefix>[:n]  (repeatable)
            i += 1
            spec = argv[i]
            pref, _, n = spec.partition(":")
            halved_prefixes.append((pref, int(n) if n else 1))
        elif a == "--quiet":
            quiet = True
        elif a in ("-h", "--help"):
            sys.stdout.write(__doc__)
            return 0
        else:
            targets.append(a)
        i += 1
    if not targets:
        sys.stderr.write(__doc__)
        return 1

    files, roots = [], {}
    for t in targets:
        if os.path.isdir(t):
            for dp, _dn, fns in os.walk(t):
                for fn in sorted(fns):
                    if fn.endswith(".cvtx"):
                        p = os.path.join(dp, fn)
                        files.append(p)
                        roots[p] = t
        else:
            files.append(t)
            roots[t] = os.path.dirname(t)
    if not files:
        sys.stderr.write("cvtxcheck: no .cvtx files found\n")
        return 1

    bad = 0
    fmt_counts = {}
    total_bytes = 0
    for p in sorted(files):
        try:
            h, probs = parse(p)
        except OSError as exc:
            print("FAIL %s: %s" % (p, exc))
            bad += 1
            continue
        if content_dir and not probs and getattr(h, "width", 0):
            probs += check_against_source(h, content_dir, roots[p],
                                          halved_prefixes)
        if probs:
            bad += 1
            print("FAIL %s" % p)
            for pr in probs:
                print("       %s" % pr)
        else:
            fmt_counts[FMT_NAME[h.format]] = \
                fmt_counts.get(FMT_NAME[h.format], 0) + 1
            total_bytes += h.file_size
            if not quiet and len(files) == 1:
                print("ok %s: %s %dx%d stored %dx%d mips=%d flags=0x%x "
                      "payload=%d" % (p, FMT_NAME[h.format], h.width, h.height,
                                      h.stored_width, h.stored_height,
                                      h.mip_count, h.flags, h.data_size))
    print("cvtxcheck: %d files, %d valid, %d bad; %s; %.1f MiB total"
          % (len(files), len(files) - bad, bad,
             ", ".join("%s=%d" % kv for kv in sorted(fmt_counts.items())),
             total_bytes / 1048576.0))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
