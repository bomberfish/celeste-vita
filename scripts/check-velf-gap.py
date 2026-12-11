#!/usr/bin/env python3
"""Warn when a Vita executable is close to the vita-elf-create slack limit.

vita-elf-create needs ~4216 bytes of unused virtual address space after the end
of the first LOAD segment. The linker leaves whatever happens to be left in the
last alignment page, so this is a function of code size and fails abruptly:

  vita-elf-create: Cannot allocate 4216 bytes for SCE data at end of
  segment 0; segment 1 overlaps

src/common/velf_pad.c keeps the slack large. This script reports the real number
so a future code-size change that eats into it is visible as a warning here
rather than as that message.

    scripts/check-velf-gap.py build/src/smoketest/smoketest
"""
from __future__ import annotations

import subprocess
import sys

# Was 4216, which was the requirement before the official-FMOD stub was linked.
# vita-elf-create sizes the SCE data from the import and export tables, so it grows
# with the symbol surface: 478 weak FMOD imports took it to 8828. Kept a little above
# the observed figure so the check fails before vita-elf-create aborts, and update it
# from the number in vita-elf-create's own message if the surface changes again.
NEEDED = 8828
COMFORTABLE = 16 * 1024


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2

    for path in sys.argv[1:]:
        try:
            out = subprocess.run(
                ["arm-vita-eabi-readelf", "-lW", path],
                capture_output=True, text=True, check=True,
            ).stdout
        except (OSError, subprocess.CalledProcessError) as exc:
            print(f"{path}: could not read ELF headers: {exc}")
            return 1

        loads = []
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 6 and parts[0] == "LOAD":
                loads.append((int(parts[2], 16), int(parts[5], 16)))

        if len(loads) < 2:
            print(f"{path}: only {len(loads)} LOAD segment(s) -- vita-elf-create "
                  f"needs two; a merged layout is rejected as overlapping sections")
            return 1

        (v0, sz0), (v1, _) = loads[0], loads[1]
        gap = v1 - (v0 + sz0)
        state = "ok" if gap >= COMFORTABLE else ("TIGHT" if gap >= NEEDED else "TOO SMALL")
        print(f"{path}: SCE metadata slack {gap} bytes ({state}; needs {NEEDED})")

        if gap < NEEDED:
            print("  -> vita-elf-create will abort. Increase the pad in "
                  "src/common/velf_pad.c by one alignment boundary.")
            return 1
        if gap < COMFORTABLE:
            print("  -> close to the limit; consider increasing the pad in "
                  "src/common/velf_pad.c before it bites.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
