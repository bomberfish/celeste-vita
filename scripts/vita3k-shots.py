#!/usr/bin/env python3
"""Photograph the Vita3K window at intervals and say what is on it.

The loading overlay is drawn by the GPU into the presented frame. Vita3K never
writes that frame back into guest memory, so the driver's own BMP capture -- which
reads the display buffer with the CPU -- cannot see it, and neither can anything
else on the guest side. A screenshot of the emulator's window is the only ground
truth available while the hardware is not.

Captures only the emulator's window (found through CoreGraphics, no accessibility
permission needed) and prints one line per shot: how dark it is, how much of it is
pure white, and how much of it is the overlay's own background grey. A dark screen
with a few percent white in a band at the top is the overlay; a dark screen with
nothing is the load period as it was before.

    scripts/vita3k-shots.py --seconds 60 --every 1
"""

import argparse
import os
import re
import subprocess
import sys
import time

import numpy as np
from PIL import Image
import Quartz


def tracked_pid(pidfile):
    """The Vita3K process scripts/vita3k-run.sh started, if it is still up.

    Matching a window by name alone is not safe on this machine: more than one
    Vita3K can be running, and the other one belongs to somebody else's work.
    Photographing it would not error -- it would quietly return a screenshot of a
    different app and invite conclusions drawn from another project's pixels. The
    window's owner pid is the one discriminator that cannot collide, so prefer it
    and fall back to the name only when there is no pidfile to read.
    """
    try:
        with open(pidfile) as f:
            pid = int(f.read().strip())
    except (OSError, ValueError):
        return None
    try:
        os.kill(pid, 0)                 # signal 0: does it exist?
    except OSError:
        return None
    return pid


def find_window(match, pid=None):
    """(window id, title) of the running game's window, or (None, None).

    Vita3K owns TWO windows: its library/main window, titled just
    "Vita3K v0.2.1 <hash>", and the game's, whose title carries the title id and
    a live FPS readout -- "celeste-vita smoketest (CELE00001) | Vulkan | 60 FPS
    (17 ms) | 960x544 | Bilinear". Both must be told apart, and neither the owner
    pid nor the window size can do it: they share the pid, and the library window
    is the LARGER of the two (1280x752 against 960x576), so "pick the biggest"
    reliably picks the wrong one. That was tried, and it photographed the library
    for a whole run while the log showed the game rendering at 60 FPS -- four
    shots with byte-identical statistics, which is the only reason it was caught.

    So both tests are applied, and they answer different questions. The pid says
    the window belongs to the instance our runner started, which matters because
    more than one Vita3K runs on this machine and the other one is somebody
    else's work. The title says the window is the game's rather than the
    library's -- and, because the title only takes that form once a game is
    running, waiting for it is also how we wait for the run to start.
    """
    info = Quartz.CGWindowListCopyWindowInfo(
        Quartz.kCGWindowListOptionOnScreenOnly | Quartz.kCGWindowListExcludeDesktopElements,
        Quartz.kCGNullWindowID,
    )
    for w in info:
        title = w.get("kCGWindowName") or ""
        owner = w.get("kCGWindowOwnerName") or ""
        if pid is not None and int(w.get("kCGWindowOwnerPID", -1)) != pid:
            continue
        if match not in title:
            continue
        who = f"pid {pid}" if pid is not None else f"{owner} (no pidfile)"
        return int(w["kCGWindowNumber"]), f"{title} [{who}]"
    return None, None


def window_fps(wid):
    """The emulator's own FPS, read back out of the window title.

    Free, and worth having: it is the only frame-rate number available while the
    hardware is not, and it comes from the emulator rather than from anything the
    port reports about itself.
    """
    info = Quartz.CGWindowListCopyWindowInfo(
        Quartz.kCGWindowListOptionIncludingWindow, wid)
    for w in info or []:
        m = re.search(r"(\d+) FPS \((\d+) ms\)", w.get("kCGWindowName") or "")
        if m:
            return f"{m.group(1)}fps/{m.group(2)}ms"
    return "?"


def describe(path):
    """Enough of a summary to pick which shots are worth looking at."""
    img = Image.open(path).convert("RGB")
    a = np.asarray(img).astype(np.int16)
    if a.size == 0:
        return "empty"
    h = a.shape[0]

    luma = a.mean(axis=2)
    white = (a > 235).all(axis=2)
    # The overlay's panel colour, 0x101010, allowing for the emulator's scaling.
    panel = (np.abs(a - 16) <= 8).all(axis=2)

    # The overlay lives in a band at the top and one at the bottom; the game's
    # own loading screen fills the whole window instead.
    top = slice(0, max(1, h // 4))
    return (
        f"luma {luma.mean():6.1f}  white {100 * white.mean():5.2f}%  "
        f"panel {100 * panel.mean():5.1f}%  "
        f"top-band white {100 * white[top].mean():5.2f}% panel {100 * panel[top].mean():5.1f}%"
    )


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--match", default="CELE00001")
    ap.add_argument("--seconds", type=int, default=60)
    ap.add_argument("--every", type=float, default=1.0)
    ap.add_argument("--out", default="work/shots")
    ap.add_argument("--wait", type=int, default=60, help="seconds to wait for the window")
    ap.add_argument("--pidfile", default="work/vita3k.pid",
                    help="bind to the Vita3K instance our runner started")
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    for old in os.listdir(args.out):
        if old.endswith(".png"):
            os.remove(os.path.join(args.out, old))

    start = time.time()
    wid = None
    pid = None
    # The runner writes its pidfile a moment after we are started, so this is
    # polled alongside the window rather than read once up front.
    while time.time() - start < args.wait:
        pid = tracked_pid(args.pidfile)
        wid, title = find_window(args.match, pid)
        if wid:
            how = f"pid {pid}" if pid else f"name {args.match!r} (NO PIDFILE)"
            print(f"window {wid} after {time.time() - start:.1f}s via {how}: {title}",
                  flush=True)
            break
        time.sleep(0.25)
    if not wid:
        print(f"no window for {args.match!r}/pid {pid} within {args.wait}s", flush=True)
        return 1

    appeared = time.time()
    n = 0
    misses = 0
    while time.time() - appeared < args.seconds:
        n += 1
        t = time.time() - appeared
        path = os.path.join(args.out, f"{n:03d}_t{t:05.1f}.png")
        subprocess.run(["screencapture", "-x", "-o", "-l", str(wid), path],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if os.path.exists(path):
            misses = 0
            try:
                print(f"t={t:5.1f}s {os.path.basename(path)}  "
                      f"{window_fps(wid)}  {describe(path)}", flush=True)
            except Exception as e:      # a torn capture is not worth aborting for
                print(f"t={t:5.1f}s {os.path.basename(path)}  unreadable: {e}", flush=True)
        else:
            # A window id goes stale if the emulator recreates its window, and
            # `screencapture -l` on a dead id neither writes a file nor returns
            # promptly. Treating that as "the app died" was wrong once already --
            # it reported a run dead that was still presenting frames a hundred
            # seconds later -- so look the window up again before believing it.
            misses += 1
            fresh, title = find_window(args.match, pid or tracked_pid(args.pidfile))
            if fresh and fresh != wid:
                print(f"t={t:5.1f}s window changed to {fresh}: {title}", flush=True)
                wid = fresh
            elif misses >= 3:
                print(f"t={t:5.1f}s no window after {misses} tries; stopping",
                      flush=True)
                break
            else:
                print(f"t={t:5.1f}s capture produced nothing (try {misses})",
                      flush=True)
        time.sleep(args.every)
    return 0


if __name__ == "__main__":
    sys.exit(main())
