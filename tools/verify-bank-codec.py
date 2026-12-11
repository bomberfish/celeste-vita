#!/usr/bin/env python3
"""Check a built IMA or MPEG bank for the faults that make samples wrong but not obviously
broken.

WHY A SECOND VERIFIER RATHER THAN EXTENDING THE ATRAC9 ONE. verify-bank-audio.py checks a
config chunk that IMA and MPEG do not have; the faults here are different in kind.

STRUCTURAL, NOT ACOUSTIC. A decode-and-measure verifier was tried during the ATRAC9 work
and reported 11 of 11 samples broken in a bank that demonstrably played, because the
hand-built container it decoded through was wrong. A verifier with false positives hides
the real signal, so this only checks things that are decidable from the file.

For IMA (mode 7) the arithmetic is exact, and it is the check that would have caught the
block-format bug BEFORE it reached the device:

  * FMOD reads 64 samples per 36-byte block per channel: the int16 header predictor is
    EMITTED as the block's first sample, then only the FIRST 63 of the 32 payload bytes'
    64 nibbles are consumed. Measured against FMOD's own decode via FMOD_Sound_Lock; see
    tools/ima_encode.py.
  * so a sample declaring `frames` needs ceil(frames/64) * 36 * channels bytes. Fewer and
    FMOD reads past the end; substantially more means the encoder used a different
    samples-per-block rule, which is exactly the bug that shipped two wrong encoders --
    both of which FMOD accepted, played, and decoded at 5.4x less cpu than Vorbis.

For MPEG (mode 11) far less is decidable without a full parse, so it checks the frame
counts are plausible and the payload starts with an MPEG sync word.

It also checks the CONTAINER, because the FSB being valid is not enough. Celeste nests the
FSB inside a `SND ` chunk inside `RIFF`, and a builder that patched only RIFF/LIST sizes
left `SND ` declaring the ORIGINAL length. Shrinking codecs left it oversized and FMOD
tolerated that; IMA grew and FMOD read a truncated FSB, so the game died with
`FMOD Failed: ERR_FILE_BAD` before the title screen. Every chunk enclosing the FSB must
declare a size consistent with the file.

  verify-bank-codec.py <built.bank>
"""
import argparse
import os
import struct
import sys

IMA_BLOCK_BYTES = 36
IMA_BLOCK_SAMPLES = 64          # header sample + 63 nibbles


def samples(d, off):
    n, shs, nts, ds = struct.unpack_from("<IIII", d, off + 8)
    mode = struct.unpack_from("<I", d, off + 24)[0]
    o = off + 60
    out = []
    for _ in range(n):
        v = struct.unpack_from("<Q", d, o)[0]
        o += 8
        ch = ((v >> 5) & 3) + 1
        doff = ((v >> 7) & 0x07FFFFFF) * 32
        frames = (v >> 34) & 0x3FFFFFFF
        more = v & 1
        chunks = []
        while more:
            c = struct.unpack_from("<I", d, o)[0]
            o += 4
            sz = (c >> 1) & 0xFFFFFF
            chunks.append(((c >> 25) & 0x7F, d[o:o + sz]))
            o += sz
            more = c & 1
        out.append((doff, frames, ch, chunks))
    return mode, n, ds, off + 60 + shs + nts, out


def check_container(d, fsb_off, fsb_len):
    """Every chunk enclosing the FSB must declare a size that is consistent with the file.

    Returns a list of complaints. The innermost enclosing chunk is the one that matters
    most -- it is what FMOD uses to bound its read of the FSB -- but an inconsistent
    outer chunk is just as fatal and just as invisible in the FSB itself.
    """
    out = []
    ancestors = []

    def walk(base, end):
        o = base
        while o + 8 <= end:
            sz = struct.unpack_from("<I", d, o + 4)[0]
            cid = d[o:o + 4]
            body = o + 8
            if body <= fsb_off < body + sz:
                ancestors.append((o, cid, sz, body))
                if cid in (b"RIFF", b"LIST") and sz >= 4:
                    walk(body + 4, min(body + sz, end))
                else:
                    walk(body, min(body + sz, end))
                return
            o = body + sz + (sz & 1)

    walk(0, len(d))
    if not ancestors:
        return ["FSB5 is not inside any chunk"]
    for off, cid, sz, body in ancestors:
        tag = cid.decode("ascii", "replace").strip()
        if body + sz > len(d):
            out.append("chunk %s @0x%x declares %d, which runs %d bytes past EOF"
                       % (tag, off, sz, body + sz - len(d)))
        if fsb_off + fsb_len > body + sz:
            out.append("chunk %s @0x%x declares %d, ending %d bytes BEFORE the FSB does "
                       "-- FMOD would read a truncated FSB (this is the ERR_FILE_BAD bug)"
                       % (tag, off, sz, fsb_off + fsb_len - (body + sz)))
    # The metadata's own copy of the FSB offset/length, in a 12-byte SNDH chunk:
    #   "SNDH" size=12 | u32 flags | u32 fsbOffset | u32 fsbLength
    # FMOD sizes its read of the sample blob from this, so a stale value is fatal in
    # exactly the way a short SND chunk is -- and it is invisible in both the FSB and the
    # chunk tree. This is the field that survived the first container fix and still gave
    # ERR_FILE_BAD.
    sndh = d.find(b"SNDH", 0, fsb_off)
    seen = False
    while sndh >= 0:
        if struct.unpack_from("<I", d, sndh + 4)[0] == 12:
            f_off = struct.unpack_from("<I", d, sndh + 12)[0]
            f_len = struct.unpack_from("<I", d, sndh + 16)[0]
            if f_off == fsb_off:
                seen = True
                if f_len != fsb_len:
                    out.append("SNDH @0x%x records fsbLength %d but the FSB is %d bytes "
                               "-- FMOD would read a %s FSB (ERR_FILE_BAD)"
                               % (sndh, f_len, fsb_len,
                                  "truncated" if f_len < fsb_len else "over-long"))
                break
        sndh = d.find(b"SNDH", sndh + 4, fsb_off)
    if not seen:
        out.append("no SNDH chunk records fsbOffset=%d; metadata and FSB cannot be "
                   "cross-checked" % fsb_off)

    # The outermost RIFF should account for the whole file.
    off, cid, sz, body = ancestors[0]
    if cid == b"RIFF" and body + sz != len(d):
        out.append("outer RIFF declares %d, so the file should be %d bytes but is %d"
                   % (sz, body + sz, len(d)))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("bank")
    ap.add_argument("original", nargs="?",
                    help="the untouched bank. Strongly recommended: the name table is the "
                         "one thing transcoding must NOT change, and a short one is "
                         "self-consistent, so it cannot be detected from the built file "
                         "alone -- a parse/emit round-trip of the built bank passes "
                         "happily. Only comparison catches it, and it is what rejected "
                         "all five banks with ERR_FILE_BAD.")
    a = ap.parse_args()

    d = open(a.bank, "rb").read()
    off = d.find(b"FSB5")
    if off < 0:
        print("no FSB5 in %s" % a.bank, file=sys.stderr)
        return 1
    mode, n, ds, data_at, sl = samples(d, off)
    name = os.path.basename(a.bank)
    bad = []
    note = []                              # expected deviations, reported but not failures

    nsm, shs, nts_built, dsz = struct.unpack_from("<IIII", d, off + 8)
    nts = nts_built
    for why in check_container(d, off, 60 + shs + nts + dsz):
        bad.append((-1, why))

    for i, (doff, frames, ch, chunks) in enumerate(sl):
        end = sl[i + 1][0] if i + 1 < n else ds
        avail = end - doff
        if frames == 0:
            bad.append((i, "declares 0 frames"))
            continue
        if avail <= 0:
            bad.append((i, "no data"))
            continue
        if mode == 7:
            need = ((frames + IMA_BLOCK_SAMPLES - 1) // IMA_BLOCK_SAMPLES) \
                   * IMA_BLOCK_BYTES * ch
            if avail < need:
                bad.append((i, "IMA data %d < %d needed for %d frames (%dch): FMOD would "
                               "read past the end" % (avail, need, frames, ch)))
            elif avail >= need + IMA_BLOCK_BYTES * ch:
                # A whole extra block means the encoder stepped a different number of
                # samples per block -- the exact shape of the two bugs that shipped.
                bad.append((i, "IMA data %d exceeds %d by a full block: wrong "
                               "samples-per-block rule?" % (avail, need)))
        elif mode == 11:
            hdr = d[data_at + doff:data_at + doff + 2]
            if len(hdr) < 2 or hdr[0] != 0xFF or (hdr[1] & 0xE0) != 0xE0:
                bad.append((i, "no MPEG sync word at the start of the payload (%s)"
                               % hdr.hex()))

    if a.original:
        od = open(a.original, "rb").read()
        oo = od.find(b"FSB5")
        if oo < 0:
            bad.append((-1, "original has no FSB5"))
        else:
            on, oshs, onts, ods = struct.unpack_from("<IIII", od, oo + 8)
            _, onum, _, _, osl = samples(od, oo)
            if onum != n:
                bad.append((-1, "sample count %d != original's %d" % (n, onum)))
            if onts != nts_built:
                bad.append((-1, "nameTableSize %d != original's %d -- FMOD reads the name "
                                "table by this size and rejects a short one (ERR_FILE_BAD)"
                                % (nts_built, onts)))
            for i, ((_, ofr, och, _), (_, bfr, bch, _)) in enumerate(zip(osl, sl)):
                if och != bch:
                    bad.append((i, "channels %d != original's %d" % (bch, och)))
                    break
                if bfr != ofr:
                    # EXPECTED EXCEPTION: at9tool refuses inputs under 3072 frames, so a
                    # shorter sample is silence-padded and MUST declare the padded length
                    # -- declaring the original length made FMOD emit nothing at all while
                    # reporting success. Anything else is a real mismatch.
                    padded_for_at9 = (mode == 13 and ofr < 3072 and 3072 <= bfr <= 3072 + 256)
                    if padded_for_at9:
                        note.append((i, "frames %d -> %d (padded to at9tool's 3072 "
                                        "minimum; the extra is silence)" % (ofr, bfr)))
                    else:
                        bad.append((i, "frames %d != original's %d" % (bfr, ofr)))
                        break

    label = {7: "IMAADPCM", 11: "MPEG"}.get(mode, "mode%d" % mode)
    if bad:
        for i, why in bad[:12]:
            print("    %5d  FAIL  %s" % (i, why))
        if len(bad) > 12:
            print("    ... and %d more" % (len(bad) - 12))
    for i, why in note[:6]:
        print("    %5d  note  %s" % (i, why))
    if len(note) > 6:
        print("    ... and %d more padded sample(s)" % (len(note) - 6))
    print("  %s: %s, %d sample(s) checked, %d bad, %d expected deviation(s)"
          % (name, label, n, len(bad), len(note)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
