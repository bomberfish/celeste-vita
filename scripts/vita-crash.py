#!/usr/bin/env python3
"""Symbolise a PS Vita coredump against a locally built ELF.

Automates the analysis that found the first two crashes in this port:

  1. find the newest psp2core dump (on a mounted card, or a local file)
  2. gunzip it -- psp2dmp files are gzipped ELF cores
  3. read each thread's registers out of the THREAD_REG_INFO note
  4. work out the module relocation offset, which is the step that makes or
     breaks the whole exercise: the module is NOT loaded at its link address,
     so symbolising a raw register value gives a confident wrong answer. The
     offset is (core PROCESS_INFO entry) - (ELF entry).
  5. symbolise pc / lr / r12 through addr2line

Reading pc == 0 means a branch through a null function pointer, and r12 usually
holds the intended target, because that is the register ARM's import stubs use.

    scripts/vita-crash.py                        # newest dump on the card
    scripts/vita-crash.py --dump some.psp2dmp --elf build/src/smoketest/smoketest
"""
from __future__ import annotations

import argparse
import glob
import gzip
import os
import re
import struct
import subprocess
import sys

REGS = ["r0","r1","r2","r3","r4","r5","r6","r7","r8","r9","r10","r11","r12",
        "sp","lr","pc","cpsr"]
ADDR2LINE = "arm-vita-eabi-addr2line"
READELF = "arm-vita-eabi-readelf"


def find_card() -> str | None:
    for vol in sorted(glob.glob("/Volumes/*")):
        if os.path.isdir(os.path.join(vol, "app")) and os.path.isdir(os.path.join(vol, "data")):
            try:
                info = subprocess.run(["diskutil", "info", vol],
                                      capture_output=True, text=True).stdout
            except OSError:
                continue
            if "PS Vita" in info:
                return vol
    return None


def newest_dump(card: str) -> str | None:
    dumps = glob.glob(os.path.join(card, "data", "*.psp2dmp"))
    return max(dumps, key=os.path.getmtime) if dumps else None


def read_core(path: str) -> bytes:
    raw = open(path, "rb").read()
    if raw[:2] == b"\x1f\x8b":
        return gzip.decompress(raw)
    return raw


SLOT_FMT = "<6I32s"          # used, mark, sce_id, sce_valid, tid, tid_valid, name
SLOT_SIZE = struct.calcsize(SLOT_FMT)
MARKS = {0: None, 1: "decoding a texture (content hook)",
         2: "reading a texture file (content hook)",
         3: "compiling a method (JIT)", 4: "emitting a trampoline (JIT)"}


def load_segments(core: bytes):
    """[(vaddr, bytes)] for each PT_LOAD in the core."""
    phoff, = struct.unpack_from("<I", core, 0x1c)
    phentsize, phnum = struct.unpack_from("<HH", core, 0x2a)
    out = []
    for i in range(phnum):
        o = phoff + i * phentsize
        p_type, p_offset, p_vaddr, _p_paddr, p_filesz = struct.unpack_from("<IIIII", core, o)
        if p_type == 1 and p_filesz:                       # PT_LOAD
            out.append((p_vaddr, core[p_offset:p_offset + p_filesz]))
    return out


def read_marks(core: bytes, elf: str, offset: int):
    """{thread id: what it was doing}, from the port's marker table in the dump.

    This is the only way to learn what a thread was doing when the process died. The
    platform has no signal delivery, so Mono's crash handler never runs, and a psp2 dump
    flags no faulting thread -- every frame is merely "where that thread happened to be".
    The port therefore records a coarse marker per thread as it enters code worth
    attributing (src/monovita/vita_thread.c, and patches/mono/0022 for the JIT sites),
    which costs one int store and so does not perturb the timing being observed. A dump
    carries the table in its memory image; this digs it back out.

    Returns {} rather than raising if anything does not line up -- the table's address
    comes from the ELF's symbol, and a build without it should degrade quietly.
    """
    try:
        nm = subprocess.run([os.environ.get("NM", "arm-vita-eabi-nm"), elf],
                            capture_output=True, text=True).stdout
    except OSError:
        return {}
    addr = None
    for line in nm.splitlines():
        parts = line.split()
        if len(parts) == 3 and parts[2] == "g_names":
            addr = int(parts[0], 16)
            break
    if addr is None:
        return {}
    want = addr + offset
    for vaddr, blob in load_segments(core):
        if not (vaddr <= want < vaddr + len(blob)):
            continue
        base = want - vaddr
        out = {}
        for i in range(64):
            o = base + i * SLOT_SIZE
            if o + SLOT_SIZE > len(blob):
                break
            used, mark, _sce, _sv, tid, tidv, name = struct.unpack_from(SLOT_FMT, blob, o)
            if used and tidv:
                doing = MARKS.get(mark, "mark %d" % mark)
                if doing:
                    out[tid] = doing
        return out
    return {}


def thread_names(core: bytes):
    """{thread id: name} from the dump's THREAD_INFO note.

    Worth having because the alternative is guessing. A psp2 dump records EVERY
    thread and this tool prints them all, so a reader has to decide which frame
    matters from a list of bare hex ids -- and that decision was wrong for a whole
    investigation once: a GC worker parked in sgen's sweep was taken for the faulting
    thread for a dozen runs, purely because the frame recurred and looked relevant.
    Names do not identify the faulter either, but they turn "thread 0x400101fb" into
    "an unnamed pthread, i.e. an SGen worker" versus "cv_watchdog", which is usually
    enough to stop the wrong guess.

    Layout, derived from real dumps: a u32 count, then fixed 0x60-byte records of
    {u32 status, u32 size, u32 thread_id, char name[32], ...}. Located by scanning for
    plausible thread ids rather than trusting the offset, so a layout change degrades
    to "no names" instead of to wrong names.
    """
    out = {}
    for owner, payload in notes(core):
        if owner != "THREAD_INFO":
            continue
        hits = [o for o in range(0, len(payload) - 3, 4)
                if 0x40000000 <= struct.unpack_from("<I", payload, o)[0] < 0x40200000]
        for o in hits:
            tid = struct.unpack_from("<I", payload, o)[0]
            raw = payload[o + 4:o + 4 + 32]
            name = raw.split(b"\0")[0].decode("latin1", "replace").strip()
            if name:
                out[tid] = name
    return out


def notes(core: bytes):
    """Yields (owner, payload) for each PT_NOTE entry."""
    phoff, phentsize, phnum = struct.unpack_from("<I", core, 28)[0], \
        struct.unpack_from("<H", core, 42)[0], struct.unpack_from("<H", core, 44)[0]
    for i in range(phnum):
        base = phoff + i * phentsize
        ptype, off, _, _, filesz = struct.unpack_from("<IIIII", core, base)
        if ptype != 4:  # PT_NOTE
            continue
        pos, end = off, off + filesz
        while pos + 12 <= end:
            namesz, descsz, _ntype = struct.unpack_from("<III", core, pos)
            name_off = pos + 12
            owner = core[name_off:name_off + namesz].split(b"\0")[0].decode("latin1")
            desc_off = name_off + ((namesz + 3) // 4) * 4
            yield owner, core[desc_off:desc_off + descsz]
            pos = desc_off + ((descsz + 3) // 4) * 4


def elf_entry(path: str) -> int:
    out = subprocess.run([READELF, "-h", path], capture_output=True, text=True).stdout
    m = re.search(r"Entry point address:\s*0x([0-9a-fA-F]+)", out)
    if not m:
        sys.exit(f"could not read the entry point of {path}")
    return int(m.group(1), 16)


def symbolise(elf: str, addr: int, offset) -> str:
    if offset is None:
        return "(relocation unknown -- not symbolised)"
    adj = addr - offset
    if adj < 0:
        return "(below the module base -- not this module)"
    out = subprocess.run([ADDR2LINE, "-f", "-C", "-i", "-e", elf, hex(adj)],
                         capture_output=True, text=True).stdout.strip()
    return f"elf=0x{adj:08x}  " + " <- ".join(out.splitlines())


def segments(core: bytes):
    """(vaddr, filesz, offset) for every PT_LOAD in the core."""
    phoff = struct.unpack_from("<I", core, 0x1c)[0]
    phentsize = struct.unpack_from("<H", core, 0x2a)[0]
    phnum = struct.unpack_from("<H", core, 0x2c)[0]
    out = []
    for i in range(phnum):
        base = phoff + i * phentsize
        ptype, off, vaddr = struct.unpack_from("<III", core, base)
        filesz = struct.unpack_from("<I", core, base + 16)[0]
        if ptype == 1 and filesz:
            out.append((vaddr, filesz, off))
    return out


def read_mem(core: bytes, segs, addr: int, length: int):
    for vaddr, filesz, off in segs:
        if vaddr <= addr and addr + length <= vaddr + filesz:
            start = off + (addr - vaddr)
            return core[start:start + length]
    return None


def backtrace(core: bytes, elf: str, sp: int, offset, limit: int = 12) -> None:
    """Scan a thread's stack for return addresses and symbolise them.

    Registers alone are often not enough: abort() shows _kill_r in both pc and
    lr, which says a signal was raised but nothing about who raised it. There is
    no frame pointer to follow, so this walks the stack word by word and reports
    every value that resolves to a function in this module. A scan cannot tell a
    live frame from a stale one, so these are labelled candidates rather than
    presented as a true backtrace.
    """
    if offset is None:
        return
    segs = segments(core)
    data = None
    for span in (0x4000, 0x1000, 0x400):
        data = read_mem(core, segs, sp, span)
        if data:
            break
    if not data:
        print("    (this thread's stack is not in the dump; no backtrace)")
        return
    print("    stack scan (return-address candidates, nearest frame first):")
    shown, seen = 0, set()
    for i in range(0, len(data) - 3, 4):
        word = struct.unpack_from("<I", data, i)[0]
        adj = (word & ~1) - offset
        if not (0x81000000 <= adj < 0x82000000) or adj in seen:
            continue
        seen.add(adj)
        text = symbolise(elf, word & ~1, offset)
        if "??:?" in text and "??" in text.split("<-")[0]:
            continue
        print(f"      sp+0x{i:04x}: {text}")
        shown += 1
        if shown >= limit:
            break
    if shown == 0:
        print("      (nothing resolvable here)")


def tty_text(core: bytes) -> str:
    """The process's captured stdout/stderr, from the TTY_INFO notes.

    This is the only channel that survives a hard fault. The port's own logging
    goes to a file on the card, and a fault can kill the process with the tail of
    that file still unflushed -- so the most interesting lines, the ones just
    before the crash, are exactly the ones missing from it. These notes had been
    sitting in every dump this port has ever produced, unread, and they held the
    reason two SGen options were being silently ignored.

    Both TTY_INFO and TTY_INFO2 appear; either can be empty, and the buffer is
    not cleared between runs, so it can hold several runs' output. Ordinary text
    only -- the note is a fixed-size ring and its tail is padding.
    """
    out = []
    for owner, payload in notes(core):
        if not owner.startswith("TTY_INFO"):
            continue
        # 8-byte note header, then a 4-byte buffer size, then the text.
        body = payload[12:]
        txt = "".join(c if (c == "\n" or 32 <= ord(c) < 127) else "" for c in
                      body.decode("utf-8", "replace"))
        txt = txt.strip()
        if txt:
            out.append(f"--- {owner} ---\n{txt}")
    return "\n\n".join(out)


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--dump", help="psp2dmp path (default: newest on the card)")
    ap.add_argument("--elf",
                    help="the ELF the eboot was built from (default: pick the "
                         "archived build in work/deployed/ that matches the dump)")
    ap.add_argument("--keep", action="store_true", help="keep the decompressed core")
    ap.add_argument("--tty", action="store_true",
                    help="print the captured stdout/stderr (TTY_INFO notes) and "
                         "nothing else -- where Mono's own warnings end up")
    args = ap.parse_args()

    dump = args.dump
    if not dump:
        card = find_card()
        if not card:
            sys.exit("no Vita card mounted and no --dump given")
        dump = newest_dump(card)
        if not dump:
            sys.exit(f"no psp2core dumps in {card}/data")
    print(f"dump: {dump}")
    core = read_core(dump)
    if args.keep:
        open("work/crash/core.elf", "wb").write(core)

    if args.tty:
        txt = tty_text(core)
        print(txt if txt else "(the TTY notes in this dump are empty)")
        return 0

    # --- relocation offset ---------------------------------------------
    app = None
    for owner, payload in notes(core):
        if owner == "APP_INFO":
            m = re.search(r"([A-Z]{4}\d{5})", payload.decode("latin1", "replace"))
            if m:
                app = m.group(1)
    if app:
        print(f"app:  {app}")

    # --- pick the ELF -------------------------------------------------
    # A module keeps its linked entry point's low 12 bits when it loads, so
    # those bits identify which build a dump belongs to. That makes choosing
    # among archived builds automatic instead of a guess.
    def loaded_entries():
        found = []
        for owner, payload in notes(core):
            if owner != "PROCESS_INFO":
                continue
            for i in range(0, len(payload) - 3, 4):
                w = struct.unpack_from("<I", payload, i)[0]
                if 0x81000000 <= w < 0x82000000:
                    found.append(w)
        return found

    loaded = loaded_entries()
    if args.elf:
        elf = args.elf
    else:
        elf = None
        for cand in sorted(glob.glob("work/deployed/*.elf"), key=os.path.getmtime,
                           reverse=True):
            try:
                ce = elf_entry(cand)
            except SystemExit:
                continue
            if any((w & 0xFFF) == (ce & 0xFFF) for w in loaded):
                elf = cand
                break
        if not elf:
            elf = "build/src/smoketest/smoketest"
            print("!! no archived build in work/deployed/ matches this dump; "
                  "falling back to the current build")
    args.elf = elf
    print(f"elf:  {elf}")
    if not os.path.exists(elf):
        sys.exit(f"{elf} not found")

    link_entry = elf_entry(args.elf)

    # Modules load on a page boundary, so the loaded entry point keeps the
    # linked entry's low 12 bits. Scanning PROCESS_INFO for a word that both
    # sits in module address space and matches those bits is far more reliable
    # than trusting a fixed field offset, which differs across firmware.
    offset = 0
    candidates = []
    for owner, payload in notes(core):
        if owner != "PROCESS_INFO":
            continue
        for i in range(0, len(payload) - 3, 4):
            word = struct.unpack_from("<I", payload, i)[0]
            if 0x81000000 <= word < 0x82000000 and (word & 0xFFF) == (link_entry & 0xFFF):
                candidates.append(word)
    if candidates:
        core_entry = candidates[0]
        offset = core_entry - link_entry
        print(f"entry: loaded 0x{core_entry:08x} vs linked 0x{link_entry:08x}"
              f"  -> module relocated by 0x{offset:x}")
        if offset % 0x1000:
            print("      !! not page aligned -- treat the symbols below with suspicion")
    else:
        print("!! could not match the loaded entry point against this ELF.")
        print("   Either the dump is from a different build than --elf, or the")
        print("   crash is not in this module. Symbols would be fiction, so")
        print("   only raw registers are shown.")
        offset = None

    # --- threads --------------------------------------------------------
    names = thread_names(core)
    marks = read_marks(core, elf, offset or 0)
    for owner, payload in notes(core):
        if owner != "THREAD_REG_INFO":
            continue
        _unk, nthreads, entsz = struct.unpack_from("<III", payload, 0)
        off = 12
        for _ in range(nthreads):
            tid = struct.unpack_from("<I", payload, off)[0]
            regs = struct.unpack_from("<17I", payload, off + 4)
            pc, lr, r12 = regs[15], regs[14], regs[12]
            in_module = (offset is not None and
                         0x81000000 <= (pc - offset) < 0x82000000)
            crashed = (pc == 0) or in_module
            # The marker says "this thread is executing OUR code", which is not
            # the same as "this thread crashed" -- every thread is in the dump.
            # Saying so plainly, with the name, because reading it as the faulter
            # cost a long investigation once.
            label = names.get(tid)
            who = f" [{label}]" if label else " [unnamed -- e.g. an SGen worker]"
            doing = marks.get(tid)
            print(f"\n--- thread 0x{tid:08x}{who}"
                  f"{'   <-- running code from this module' if crashed else ''}")
            if doing:
                print(f"    last marked as: {doing}")
            print("    " + "  ".join(f"{REGS[k]}=0x{regs[k]:08x}" for k in range(13)))
            print(f"    sp=0x{regs[13]:08x} lr=0x{lr:08x} pc=0x{pc:08x} cpsr=0x{regs[16]:08x}")
            if pc == 0:
                print("    !! pc == 0: branch through a NULL function pointer.")
                print("       r12 normally holds the intended target (import stub).")
                print(f"    r12: {symbolise(args.elf, r12, offset)}")
                print(f"    lr : {symbolise(args.elf, lr & ~1, offset)}   <-- the caller")
            elif pc >= 0xe0000000:
                print("    pc is in system-module space, not this module. A crash")
                print("    inside libc/kernel code called from here is usually heap")
                print("    corruption (double free, overrun) rather than a bug at pc.")
            elif in_module:
                print(f"    pc : {symbolise(args.elf, pc & ~1, offset)}")
                print(f"    lr : {symbolise(args.elf, lr & ~1, offset)}")
                backtrace(core, args.elf, regs[13], offset)
            off += entsz
    return 0


if __name__ == "__main__":
    sys.exit(main())
