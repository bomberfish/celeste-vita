# Vita3K as a fallback, and what it cannot tell you

Written while the retail unit was reachable, so that the fallback exists *before*
it is needed rather than being improvised when the device stops answering.

## The short version

Vita3K is a good functional harness and a **bad performance harness**, and this
port has the receipts for both. Use it to check that code runs, that assets decode,
that a save loads. Do not use it to decide anything about speed, memory budgets, or
threading, because every one of those has already been measured to differ.

## What Vita3K exposes, and what it does not

From `Vita3K --help` and `config.yml`, the knobs that bear on fidelity:

| Setting | Effect | Use for hardware-likeness? |
|---|---|---|
| `resolution-multiplier: 1` | Renders at the Vita's real 960x544 | **Yes** — keep at 1, or GPU cost is fictional |
| `cpu-opt: true` | ARM JIT recompiler | Leave on. Turning it off makes the CPU *far slower* than a real Vita, not equal to it |
| `fps-hack: false` | Frame-pacing hack | Leave off |
| `ngs-enable: true` | Audio backend | Irrelevant here; the port ships its own mixer |
| `modules-mode`, `lle-modules` | HLE vs LLE system modules | LLE is closer to real firmware behaviour but slower and less stable |

**There is no CPU throttle.** Nothing in Vita3K models a 444 MHz Cortex-A9 with
the Vita's memory latency. `cpu-opt: false` is not a substitute: it swaps the
recompiler for an interpreter, which lands somewhere far below real hardware, so a
result from it bounds nothing usefully in either direction.

The practical consequence: a change that looks fast on the emulator may be slow on
hardware and vice versa, and *this port has hit that in both directions*.

## Measured divergences, from this port's own work

Each of these cost real time to discover because the emulator said the code was
fine:

1. **CDRAM allocation granularity.** A CDRAM memblock rounds up to 256 KiB on
   hardware. One memblock per texture turned 78.8 MiB of pixels into 281.8 MiB of
   allocations -- 203 MiB of pure rounding. The emulator granted every one of those
   allocations without complaint, so the port shipped a texture allocator that
   could not possibly fit in real CDRAM.

2. **VM-domain ownership.** `sceKernelOpenVMDomain` has exactly one owner thread on
   hardware, and only that thread may write JIT memory; a non-owner's store faults.
   On the emulator every thread could write, so the port held the domain open on the
   main thread for weeks and died the moment Celeste created its first managed
   thread.

3. **A closed domain denies access entirely** on hardware -- a plain store faults,
   not just execution -- which makes the "close to write, open to execute" W^X
   scheme unimplementable. The emulator permits it.

4. **Memory pressure at all.** `USER_RW` went *negative* on hardware while the
   emulator reported plenty free, and an entire third budget (`phycont`, 26 MiB)
   sat idle and unnoticed for several sessions because nothing forced the question.

5. **Thread priorities.** The emulator's scheduler tolerated an audio thread at the
   same priority as the loader. On hardware that produced badly broken audio, and
   the naive fix (top-of-range priority) starved loading so severely that a run went
   seven minutes without reaching the first load stage.

## If the device becomes unreachable

In order, cheapest first:

1. **Check it is really unreachable.** `nc -z <ip> 1337` and `1338`. The Vita
   ignores ICMP, so `ping` failing means nothing. A crashed-but-resident app also
   refuses FTP writes to `ux0:app/<TITLEID>/` while still answering both ports --
   `scripts/vita-push.sh` already retries through that.
2. **`destroy` then relaunch** via `scripts/vita-launch.sh`, which also dismisses a
   leftover crash dialog. A dialog swallows `launch` while vitacompanion still
   answers "Launched.", so a silent failure here looks like a hung app.
2b. **If FTP accepts connections but every transfer times out, `destroy` will not fix
   it** -- that is the FTP server wedged rather than the app. Observed twice: port 1337
   completes the TCP handshake, `curl` then sits until its timeout with zero bytes, and
   the command port on 1338 keeps answering normally throughout. `destroy` returned
   "Apps destroyed." and FTP stayed stuck.

   The fix is `printf 'reboot\n' | nc <ip> 1338`, which `scripts/vita-push.sh` already
   recommends for a related case. It answers "Rebooting..." and the device is back with
   both ports working in well under a minute, vitacompanion included. **This is a
   remote reboot, not a power cycle** -- no physical access is needed, which is worth
   knowing before asking anyone to go and hold the power button.
3. **Fall back to the emulator for functional work only**, with
   `resolution-multiplier: 1` and `cpu-opt: true`, and treat every timing or memory
   number it produces as meaningless. `scripts/vita3k-run.sh` already tracks its own
   PID so it never kills the user's own instances.
4. **Keep the hardware-only questions queued** rather than answering them on the
   emulator. Anything touching CDRAM, the VM domain, thread scheduling, or load
   timing has to wait for the device. Guessing at them on Vita3K is how items 1-5
   above were introduced.

## Calibrating the emulator against hardware, and why it still cannot replace it

The contingency for the device becoming unreachable was to "figure out how to constrain
Vita3K to real hardware-level performance constraints". With the retail unit down (both
vitacompanion ports closed, no remote recovery possible), that was attempted properly.

### The measured factor

The same port build, the same content, the same two markers it prints on the way up:

| milestone | Vita3K | retail hardware | ratio |
|---|---|---|---|
| `GAME DISPLAYED` | 1873 ms | ~18500 ms | **9.9x** |
| `DONE LOADING` | 5735 ms | 55172 ms | **9.6x** |

So for this workload the emulator is **about ten times faster** than the console. That is a
useful number: an emulator timing divided by ~9.6 is a first-order guess at hardware, and a
change that does not move the emulator number by more than a few percent will not move
hardware either.

### Why a CPU throttle does not get you there

The obvious way to spend that factor is to slow the host: `cpulimit` to ~10%, or fewer cores.
`cpulimit` is not installed here, and more importantly **it would model the wrong thing**.

Every result that mattered in the session this was written during was **I/O-bound, not
CPU-bound**:

* a single log line costs **18-45 ms** on the memory card, which was 24% of load time and all
  of a reported stutter;
* the audio decoder was doing **88-96 card reads per second** on a thread with a 21.3 ms
  deadline;
* texture allocation costs **36-76 ms per `sceKernelAllocMemBlock`** once the partition is
  nearly full.

None of those scale with host CPU. Vita3K serves them from an SSD through the host
filesystem, so they are effectively free there -- the emulator's `launcher.log` is 34 MB
precisely because writing it costs nothing. Throttling the CPU by 10x would leave the I/O gap
untouched and produce a machine that is slow in the wrong places, which is worse than a
machine that is uniformly fast: it invites confident conclusions about the wrong bottleneck.

### The honest position

* **Use the 9.6x factor for CPU-bound questions only**, and treat it as one significant
  figure. Managed frame cost, decode throughput, JIT time: dividing is defensible.
* **Do not use the emulator for anything touching the memory card, CDRAM, the VM domain or
  thread scheduling.** Those were already listed as divergences in this document; the
  calibration does not rescue them, it explains why it cannot.
* **A functional pass on the emulator is worth exactly what the earlier entries say**, and
  one more trap belongs with them: check *which build* it ran. A 60-second Vita3K run was
  offered as evidence that a new two-thread audio path did not deadlock, and its own log said
  `3 output buffers` -- the stale build, without the change. The emulator will happily run
  something other than what was just compiled.

## The rule of thumb this port arrived at

The emulator is systematically **more permissive**. It grants allocations the
kernel would refuse, allows writes the MMU would fault, and schedules threads more
forgivingly. So:

* Emulator says it works, hardware disagrees -- **common**, and the reason for most
  of the entries above.
* Emulator says it is broken -- **believe it**, that is a real bug.
