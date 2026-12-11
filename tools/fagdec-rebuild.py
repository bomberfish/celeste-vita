#!/usr/bin/env python3
"""Rebuild a local SELF from FAGDec segments, requiring its original ELF digest.

No keys, game data, or output binaries are distributed by this tool. Inputs must
come from the user's own title. Raw FAGDec .segN output has decrypted compressed
bytes first, followed by the kernel's program buffer. Only the declared compressed
bytes are consumed; never guess based on an apparently successful decryption log.
"""
import argparse
import hashlib
import importlib.util
from pathlib import Path
import struct
import zlib

_spec = importlib.util.spec_from_file_location('vita_prx', Path(__file__).with_name('read-vita-prx.py'))
prx = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(prx)


def controls(p):
    offset, size = struct.unpack_from('<QQ', p.data, 0x68)
    end = offset + size
    if end > p.header_len:
        raise ValueError('control records extend beyond SELF header')
    while offset < end:
        kind, length, following = struct.unpack_from('<IIQ', p.data, offset)
        if length < 16 or offset + length > end:
            raise ValueError('invalid control record length')
        yield kind, offset, length
        offset += length


def reconstruct(source, prefix=None):
    p = prx.Prx(source)
    if p.elf_filesize > 64 * 1024 * 1024:
        raise ValueError('unexpectedly large ELF')
    elf = bytearray(p.elf_filesize)
    elf[:52] = p.data[p.elf_off:p.elf_off + 52]
    phoff = struct.unpack_from('<I', elf, 28)[0]
    elf[phoff:phoff + 32 * len(p.segs)] = p.data[p.phdr_off:p.phdr_off + 32 * len(p.segs)]
    payloads = []
    for i, seg in enumerate(p.segs):
        if seg['enc'] == prx.ENC_ENCRYPTED:
            if prefix is None:
                raise ValueError('encrypted SELF requires --segments prefix')
            raw = Path(str(prefix) + '.seg' + str(i)).read_bytes()
            if len(raw) < seg['size']:
                raise ValueError('truncated segment %d' % i)
            raw = raw[:seg['size']]
        elif seg['enc'] == prx.ENC_PLAIN:
            raw = p.data[seg['off']:seg['off'] + seg['size']]
        else:
            raise ValueError('unknown encryption flag in segment %d' % i)
        if seg['comp'] == prx.COMP_ZLIB:
            dec = zlib.decompressobj()
            payload = dec.decompress(raw) + dec.flush()
            if not dec.eof or dec.unused_data:
                raise ValueError('invalid zlib boundary in segment %d' % i)
        elif seg['comp'] == prx.COMP_PLAIN:
            payload = raw
        else:
            raise ValueError('unknown compression flag in segment %d' % i)
        offset, length = seg['ph'][1], seg['ph'][4]
        if len(payload) != length or offset + length > len(elf):
            raise ValueError('ELF segment size/range mismatch in segment %d' % i)
        elf[offset:offset + length] = payload
        payloads.append(raw)
    digests = [p.data[o + 36:o + 68] for kind, o, size in controls(p) if kind == 4 and size == 80]
    if len(digests) != 1 or hashlib.sha256(elf).digest() != digests[0]:
        raise ValueError('original ELF SHA256 mismatch; refusing output')
    return p, elf, payloads


def build_self(p, payloads):
    out = bytearray(p.data)
    struct.pack_into('<H', out, 8, 0xc0)
    struct.pack_into('<Q', out, p.appinfo_off + 16, 0)
    for kind, off, size in controls(p):
        if kind == 4:
            struct.pack_into('<I', out, off + 76, 0)
        elif kind == 5:
            out[off + 16:off + size] = bytes(size - 16)
    for i, (seg, raw) in enumerate(zip(p.segs, payloads)):
        out[seg['off']:seg['off'] + seg['size']] = raw
        struct.pack_into('<Q', out, p.seginfo_off + i * 32 + 24, prx.ENC_PLAIN)
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('source', type=Path)
    ap.add_argument('--segments', type=Path, help='FAGDec output prefix before .seg0')
    ap.add_argument('--output', type=Path, help='verified, decrypted SELF; must not exist')
    ap.add_argument('--elf', type=Path, help='verified ELF; must not exist')
    args = ap.parse_args()
    for path in (args.output, args.elf):
        if path is not None and path.exists():
            ap.error('refusing to overwrite ' + str(path))
    try:
        p, elf, payloads = reconstruct(args.source, args.segments)
        data = build_self(p, payloads)
        if args.output:
            with args.output.open('xb') as f:
                f.write(data)
        if args.elf:
            with args.elf.open('xb') as f:
                f.write(elf)
        print('Original ELF SHA256 verified:', hashlib.sha256(elf).hexdigest())
        print('Validated', len(p.segs), 'segments;', len(elf), 'ELF bytes')
    except (OSError, ValueError, struct.error, zlib.error) as exc:
        ap.exit(1, str(exc) + '\n')


if __name__ == '__main__':
    main()
