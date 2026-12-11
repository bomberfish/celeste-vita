#!/usr/bin/env python3
"""Parse an FSB5 into an editable model, re-emit it, and prove the bytes are identical.

WHY THIS EXISTS BEFORE THE WRITER. The transcoding pipeline replaces the audio inside
Celeste's banks, which means emitting an FSB5 that FMOD will accept. Any field this code
does not understand is a field it will silently get wrong -- and "silently" is the
operative word: the portrait-halving bug earlier in this project shipped past a
round-trip check because that check only proved the PARSER round-tripped, while the
transform mangled negative offsets. So the rule here is stricter: parse into a model,
emit from the model, and require the emitted bytes to equal the input exactly. A field
that is merely copied as an opaque blob is fine; a field that is reconstructed and comes
back wrong fails loudly.

Format, grounded in src/fmodvita/src/fsb5.c and verified against Celeste's own banks:

  header, 60 bytes (version 1)
    0x00 "FSB5"          0x04 version=1        0x08 numSamples
    0x0C sampleHdrsSize  0x10 nameTableSize    0x14 dataSize
    0x18 mode            0x1C unknown (1 in Celeste's banks)
    0x20 12 bytes zero   0x2C 16-byte hash
  sample headers, packed, one u64 each plus optional chunks
    bit 0      more chunks follow
    bits 1-4   frequency index (fsb5.c freq_of: 0,8000,11000,11025,16000,22050,
               24000,32000,44100,48000,96000)
    bits 5-6   channels - 1
    bits 7-33  data offset / 32
    bits 34-63 frames
  chunk header, u32
    bit 0      another chunk follows
    bits 1-24  size
    bits 25-31 type      (11 = VORBISDATA for these banks)
  name table, present here (nameTableSize 4916 in ui.bank): u32 offset per sample,
  relative to the table start, then NUL-terminated names
  data, each sample 32-byte aligned because the header stores offset/32

mode values: 15 is VORBIS, verified from Celeste's header. The others in FSB5's
enumeration -- notably 7 IMAADPCM and 13 AT9, the two this pipeline needs -- come from
the same published table and are NOT yet verified against a real file. Treat them as
assumptions until something FMOD wrote confirms them.
"""
import struct, sys

FREQ = [0, 8000, 11000, 11025, 16000, 22050, 24000, 32000, 44100, 48000, 96000]
HDR = 60


class Sample:
    __slots__ = ("freq_idx", "channels", "frames", "chunks", "data", "name",
                 "data_offset")

    def __init__(self):
        self.chunks = []          # list of (type, bytes)
        self.name = None


class FSB5:
    def __init__(self):
        self.version = 1
        self.mode = 0
        self.unknown_1c = 0
        self.zero_20 = b"\0" * 12
        self.hash = b"\0" * 16
        self.samples = []
        self.had_names = False


def parse(buf):
    if buf[:4] != b"FSB5":
        raise ValueError("not FSB5")
    f = FSB5()
    (f.version, nsamples, shdr_size, name_size, data_size, f.mode,
     f.unknown_1c) = struct.unpack_from("<7I", buf, 4)
    f.zero_20 = buf[0x20:0x2C]
    f.hash = buf[0x2C:HDR]

    o = HDR
    end = HDR + shdr_size
    for _ in range(nsamples):
        v = struct.unpack_from("<Q", buf, o)[0]
        o += 8
        s = Sample()
        s.freq_idx = (v >> 1) & 0xF
        s.channels = ((v >> 5) & 3) + 1
        off = ((v >> 7) & 0x07FFFFFF) * 32
        s.frames = (v >> 34) & 0x3FFFFFFF
        more = v & 1
        while more:
            c = struct.unpack_from("<I", buf, o)[0]
            o += 4
            size = (c >> 1) & 0xFFFFFF
            ctype = (c >> 25) & 0x7F
            s.chunks.append((ctype, buf[o:o + size]))
            o += size
            more = c & 1
        s.data_offset = off
        f.samples.append(s)
    if o != end:
        raise ValueError("sample headers ended at %d, table says %d" % (o, end))

    names_base = end
    f.name_pad = 0
    if name_size:
        f.had_names = True
        offs = struct.unpack_from("<%dI" % nsamples, buf, names_base)
        for s, no in zip(f.samples, offs):
            p = names_base + no
            q = buf.index(b"\0", p)
            s.name = buf[p:q]
        # FMOD pads the name table, and nameTableSize counts the padding. Recovering it
        # HERE, in parse, is the whole point: this used to be computed by main() only, so
        # the CLI round-tripped byte-identically while every library caller silently got
        # name_pad=None and emitted a SHORTER nameTableSize. FMOD then read a truncated
        # name table and rejected the bank with ERR_FILE_BAD -- which is what killed all
        # five transcoded banks, music.bank first purely because it loads first.
        #
        # The same lesson as the SNDH field: if correctness lives in one caller instead of
        # the shared code, the next caller gets it wrong.
        body = sum(len(s.name) + 1 for s in f.samples)
        f.name_pad = name_size - (4 * nsamples + body)
        if f.name_pad < 0:
            raise ValueError("nameTableSize %d is smaller than its own contents (%d)"
                             % (name_size, 4 * nsamples + body))

    data_base = names_base + name_size
    for i, s in enumerate(f.samples):
        nxt = (f.samples[i + 1].data_offset if i + 1 < len(f.samples) else data_size)
        s.data = buf[data_base + s.data_offset: data_base + nxt]
    return f


def emit(f):
    # Sample headers first, so data offsets are known before the header is written.
    shdr = bytearray()
    data = bytearray()
    for s in f.samples:
        off = len(data)
        if off % 32:
            raise ValueError("sample data must be 32-byte aligned, got %d" % off)
        v = ((off // 32) & 0x07FFFFFF) << 7
        v |= (s.freq_idx & 0xF) << 1
        v |= ((s.channels - 1) & 3) << 5
        v |= (s.frames & 0x3FFFFFFF) << 34
        if s.chunks:
            v |= 1
        shdr += struct.pack("<Q", v)
        for i, (ctype, blob) in enumerate(s.chunks):
            more = 1 if i + 1 < len(s.chunks) else 0
            shdr += struct.pack("<I", more | ((len(blob) & 0xFFFFFF) << 1)
                                | ((ctype & 0x7F) << 25))
            shdr += blob
        data += s.data
        # Pad to the next 32-byte boundary, as the offset field requires.
        if len(data) % 32:
            data += b"\0" * (32 - len(data) % 32)

    names = bytearray()
    if f.had_names:
        n = len(f.samples)
        table = bytearray(4 * n)
        body = bytearray()
        for i, s in enumerate(f.samples):
            struct.pack_into("<I", table, 4 * i, 4 * n + len(body))
            body += s.name + b"\0"
        names = table + body
        # FMOD pads the name table; match whatever the input had (see caller).
        if getattr(f, "name_pad", 0):
            names += b"\0" * f.name_pad

    out = bytearray(HDR)
    out[0:4] = b"FSB5"
    struct.pack_into("<7I", out, 4, f.version, len(f.samples), len(shdr),
                     len(names), len(data), f.mode, f.unknown_1c)
    out[0x20:0x2C] = f.zero_20
    out[0x2C:HDR] = f.hash
    return bytes(out) + bytes(shdr) + bytes(names) + bytes(data)


def main():
    if len(sys.argv) < 2:
        print("usage: fsb5rt.py <file.fsb> [...]", file=sys.stderr)
        return 2
    rc = 0
    for path in sys.argv[1:]:
        buf = open(path, "rb").read()
        f = parse(buf)          # parse now recovers name_pad itself
        out = emit(f)
        same = out == buf
        print("%-28s %d samples  mode %d  names %s  round-trip %s"
              % (path.split("/")[-1], len(f.samples), f.mode,
                 "yes" if f.had_names else "no",
                 "IDENTICAL" if same else "DIFFERS"))
        if not same:
            rc = 1
            print("   in %d bytes, out %d bytes" % (len(buf), len(out)))
            for i in range(min(len(buf), len(out))):
                if buf[i] != out[i]:
                    print("   first difference at 0x%x (in 0x%02x, out 0x%02x)"
                          % (i, buf[i], out[i]))
                    break
    return rc


if __name__ == "__main__":
    sys.exit(main())


def splice_into_bank(bank, new_fsb):
    """Replace the FSB5 inside a .bank and fix EVERY enclosing chunk's size.

    WHY THIS IS A SHARED FUNCTION NOW. Each builder used to patch sizes itself, scanning
    for chunks whose 4CC was RIFF or LIST. In Celeste's banks the FSB actually sits inside
    a `SND ` chunk:

        RIFF @0x0       size=5400792
          SND @0x1d35c  size=5281148   <-- contains the FSB, and is neither RIFF nor LIST

    so that size never got updated. ATRAC9 and MP3 banks SHRANK, leaving an oversized
    declaration that FMOD tolerated, and the fault stayed hidden. IMA banks GREW, the
    declaration became too small, FMOD read a truncated FSB and the game died with
    `System.Exception: FMOD Failed: ERR_FILE_BAD` before reaching the title screen.

    Walking the tree and adjusting every ancestor of the FSB is the only version of this
    that does not depend on which 4CCs happen to be in the file.

    THE `SNDH` CHUNK TOO. Fixing the enclosing chunk sizes was still not enough: the bank
    metadata carries its own copy of the FSB's offset and length in a 12-byte `SNDH`
    chunk,

        "SNDH" size=12 | u32 flags (0x00080003) | u32 fsbOffset | u32 fsbLength

    and FMOD sizes its read of the sample blob from that. Leaving it at the original
    length gives ERR_FILE_BAD for a grown FSB exactly as a short `SND ` does.
    tools/fsb5-build-at9.py already patched this field; the MPEG and IMA builders were
    written fresh and lost it, which is precisely the kind of knowledge a shared helper
    exists to keep.
    """
    fsb_off = bank.find(b"FSB5")
    if fsb_off < 0:
        raise ValueError("no FSB5 in bank")

    # Length of the existing FSB, from its own header.
    n, shs, nts, ds = struct.unpack_from("<IIII", bank, fsb_off + 8)
    old_len = 60 + shs + nts + ds
    delta = len(new_fsb) - old_len

    ancestors = []

    def walk(base, end):
        o = base
        while o + 8 <= end:
            sz = struct.unpack_from("<I", bank, o + 4)[0]
            cid = bank[o:o + 4]
            body = o + 8
            if body <= fsb_off < body + sz:
                ancestors.append((o, cid, sz))
                if cid in (b"RIFF", b"LIST") and sz >= 4:
                    walk(body + 4, min(body + sz, end))
                else:
                    walk(body, min(body + sz, end))
                return
            o = body + sz + (sz & 1)

    walk(0, len(bank))
    if not ancestors:
        raise ValueError("FSB5 is not inside any chunk; refusing to guess")

    out = bytearray(bank[:fsb_off]) + new_fsb + bank[fsb_off + old_len:]
    for off, cid, sz in ancestors:
        struct.pack_into("<I", out, off + 4, sz + delta)
    fixed = [(c.decode("ascii", "replace").strip(), s, s + delta) for _, c, s in ancestors]

    # The metadata's own record of where the FSB is and how long it is.
    sndh = bank.find(b"SNDH", 0, fsb_off)
    while sndh >= 0:
        csz = struct.unpack_from("<I", bank, sndh + 4)[0]
        if csz == 12:
            f_off = struct.unpack_from("<I", bank, sndh + 12)[0]
            f_len = struct.unpack_from("<I", bank, sndh + 16)[0]
            if f_off == fsb_off and f_len == old_len:
                struct.pack_into("<I", out, sndh + 16, len(new_fsb))
                fixed.append(("SNDH.fsbLength", f_len, len(new_fsb)))
                break
        sndh = bank.find(b"SNDH", sndh + 4, fsb_off)
    else:
        raise ValueError("no SNDH chunk recording fsbOffset=%d, fsbLength=%d; refusing to "
                         "write a bank whose metadata would disagree with its FSB"
                         % (fsb_off, old_len))
    if not any(t[0] == "SNDH.fsbLength" for t in fixed):
        raise ValueError("SNDH found but its offset/length did not match the FSB")
    return bytes(out), fixed
