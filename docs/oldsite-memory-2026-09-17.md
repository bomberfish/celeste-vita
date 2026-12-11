# Old Site exit: memory exhaustion

The preserved player log records `System.OutOfMemoryException` in
`CelesteVita.TileReplay.Render`, while allocating a vertex snapshot. The error
reporter then also runs out of memory and Mono reaches the CRT exit path.
The kernel had refused a 2 MiB allocation with `USER_RW -1024K` reported.
This is direct evidence of memory exhaustion; the log does not show a GPU fault.

The installed application already has `ATTRIBUTE2=12`. Its SFO was downloaded
and checked, and the crash log reports 330752 KiB of free USER_RW before starting
Mono. The rebuilt package retains that attribute. No application-memory flag
change was needed.

## Changes

- Mono's aligned heap allocations now request alignment from the Vita kernel.
  The former allocate/align/trim sequence retained the trimmed physical memory
  until the whole memblock could be released. In particular, a 1 MiB large-object
  section required a 2 MiB memblock. The runtime patch preserves accounting and
  the critical region; executable allocations retain their existing path.
- Tile replay keeps bounded vertex/texture buffer capacity across camera changes
  and cache-slot eviction. A separate validity flag prevents stale snapshots
  from being replayed. This avoids repeated large allocations while scrolling.
- An out-of-memory failure in optional snapshot creation releases the cache and
  keeps the grid's already-rendered sprites. Subsequent draws use the segment
  renderer. Exceptions from actual rendering are not swallowed.

`mmap-aligned-off.txt` selects the previous padded allocation for diagnosis.
The switch is read once per process; restart after changing it. Normal play
configuration removes it. Some unused memory can still remain inside partially
released memblocks; direct alignment does not make arbitrary partial frees
possible on Vita.

## Reproduction and validation

The player's continued session is Old Site room 10, with dream state, chase
music, collected-entity flags and respawn point 1144,-1208. A fresh checkpoint
fixture did not reproduce the active chase. The new optional
`AUTOPERF_DEBUG_SESSION` fixture deserializes a copy of that session into the
separate debug slot and rejects area/mode/room mismatches.

The original exit was not reproduced in the controlled runs. The old build
survived a 106-window movement soak with 72 additional deaths and up to five
following chasers. Its free main memory remained at 14 MiB. A separate five-load
control reached 11 MiB free.

| Five loads of the copied Old Site session | Previous build | Memory fixes |
|---|---:|---:|
| Minimum reported free USER_RW | 11 MiB | 28 MiB |
| Peak mapped runtime memory | 173.1 MiB | 156.3 MiB |
| Completed loads | 5 | 5 |
| Allocation failures / cache fallback | 0 / 0 | 0 / 0 |

Both reload runs exercised active chasers, movement and respawns. These are
memory/stability comparisons, not matched movement-FPS comparisons: wall-time
input scripts can take different paths. Their final captures were inspected.
One control launch hit the existing code-write startup stall; it was discarded
and retried after restoring configuration.

Host checks cover the real mapping code with a recording kernel allocator,
4 KiB through 4 MiB alignment, zeroing, allocation failure, misaligned kernel
returns, partial unmaps and release accounting under ASan/UBSan. Existing span
tests also pass. Tile tests compare actual supplied-game rendering bytes across
32 grids and seven mutations, check 1200 texture-stamp cases, verify buffer reuse
while scrolling/evicting, and inject cache allocation failure. All 27 benchmark
harness tests pass, including saved-session transport and exact restoration.

Evidence is under `work/oldsite-exit-20260917/`, including the untouched original
log and fresh save/config backup, control and candidate reload logs, captures,
build manifest, host-test logs and deployment readbacks.

City Crossing's stationary regression check measured **59.9 fps** over 28 accepted
windows, retaining 31 draws and 12 scenes with no rejected draws. Balanced bloom,
lighting, backdrops and displacement remained enabled, with 50% light/bloom
buffers, VSync and 444/222 MHz CPU/GPU clocks. Its capture was inspected.

A City → Temple Search → Farewell `j-16` → City route also completed, with no
allocation failures or cache fallback and at least 30 MiB free USER_RW. The final
City capture was inspected. This checks memory and chapter-transition behavior;
it does not establish improved Farewell frame rate.

Normal title startup passed on the first attempt and its capture was inspected.
Final readback matched the tested executable and managed DLL; package contents
match those same files. The native FMOD library, installed SFO, both ordinary
saves and settings match the fresh pre-test backup byte-for-byte. Play settings
were restored, all session/input/profiling fixtures were removed, and
VitaCompanion acknowledged automatic sleep restored (`nosleep off`).
