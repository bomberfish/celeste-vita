# The code-write lock stall, finally identified

Five attempts failed on this, and every one of them failed the same way: inferring
from register values and stack traces when the kernel could simply be asked.

## What it looks like

Loading stops. The waiter reports, every five seconds:

```
still waiting for the code-write lock after 30s (owner 0x40020449, alive, just
slow, status 0x8, waitType 0x20, waitId 0x400101D7)
```

`status 0x8` is `SCE_THREAD_WAITING`, so "alive, just slow" was never right -- the
holder is not slow, it is blocked.

## What it is blocked on

Every kernel object type carries a name, and the `Get*Info` call that succeeds
identifies the type. Asking:

```
blocked on SEMAPHORE 0x400101D7 '' (count 0 of max 32767)
```

* **A semaphore**, not a mutex -- which is why making the port's own two blocking
  mutexes safepoint-polling did not fix it. It was never one of them.
* **`max 32767`** is `SEM_VALUE_MAX`: this is a POSIX `sem_t` created by the
  pthread layer, not a Vita-native semaphore created by this port.
* **Empty name**, consistent with the same.
* **`count 0`** -- nobody has posted it.
* The **same UID across separate runs, separate owner threads, and both
  coredumps**, so it is one specific long-lived object created early in startup.

## The mechanism this implies

A `sem_t` at count 0 that never gets posted, held across the code-write lock, is
lock inversion through Mono's suspend machinery:

1. A thread takes the code-write lock to emit code -- the earlier coredump showed
   `mono_arch_build_imt_trampoline -> vita_codeman_begin_write -> write_lock`.
2. That path allocates, which triggers a GC, which begins stop-the-world.
3. Stop-the-world waits on a semaphore for every managed thread to acknowledge.
4. One thread cannot acknowledge, because it is blocked acquiring the code-write
   lock -- which the first thread still holds.

Nobody posts the semaphore, so the holder waits forever, and the waiter's log line
correctly reports a live but permanently blocked owner.

## The hole this pointed at -- and why that hypothesis is wrong

The first reading was that `vita_thread_gc_safe_mutex_lock` is the culprit, because
it "spins without polling when the thread is unattached". Reading it settles that it
is not:

```c
if (mono_thread_info_current_unchecked () == NULL) {
        /* unattached: no collector to deadlock against */
        while (sceKernelTryLockMutex (mutex, 1) < 0)
                sceKernelDelayThread (100);
        return;
}
while (sceKernelTryLockMutex (mutex, 1) < 0) {
        mono_threads_state_poll ();
        sceKernelDelayThread (100);
}
```

Both paths are sound. An **attached** waiter polls every 100 us, so it acknowledges
a pending suspend promptly. An **unattached** waiter is not tracked by the
collector, so stop-the-world never waits for it. Neither can be the thread the
handshake is stuck on.

**So the thread that fails to acknowledge is a third thread, not the code-write
waiter.** In cooperative suspend, any thread making a blocking call must be in
GC-safe state or stop-the-world waits for it indefinitely. The candidates are the
port's own blocking calls: the memory-card I/O path (a single log line costs 18-45
ms), the audio mixer, `vita_mmap`, or anything else that blocks while GC-unsafe.
A thread permanently blocked in GC-unsafe state -- rather than merely slow -- is what
turns a handshake into a freeze.

## The next diagnostic, stated precisely

The stall log currently describes only the lock's owner. It should describe **every
thread**: for each, whether it is attached, and whether it is in GC-safe or
GC-unsafe state (`mono_thread_info_current_unchecked` / the thread's suspend state),
plus its `waitType`/`waitId` as the owner already gets. The thread that is
GC-unsafe **and** blocked is the answer, and there is no need to guess which one it
is.

`vita_thread_dump_on_lock_stall()` already exists and already walks threads, so this
is a matter of adding the state fields to what it prints -- the same shape of change
as adding `waitType`/`waitId`, which is what cracked the first half of this.

## Why the takeover is still there

Bounded at 30 seconds, with a deliberate fault and a coredump. It corrupts
half-written code, which is worse than the freeze, so it is genuinely a last
resort -- but removing it entirely produced a user-visible hang before the title
screen, so it stays until the mechanism above is actually fixed.

## What the diagnostic cost

Two lines: `waitType` and `waitId` added to a log line whose `SceKernelThreadInfo`
was **already being fetched and thrown away**, and then a probe that tries each
`Get*Info` on the waitId. The information was one field away for five attempts.


## Fixed in part: releasing the bracket around the resolve

### What the evidence turned out to be

Three attempts, each ruled out by measurement rather than by argument:

1. **Serialising JIT compilation** (a recursive gate around `mini_method_compile`).
   Did not work: a stall reproduced with the gate active, with GAME_LOADER *past*
   the gate holding the lock while the main thread waited for it from
   `mono_arch_build_imt_trampoline` -- a path that emits code without going through
   the JIT entry point. Gating every path that takes the lock is just the lock
   again, so the gate was the wrong shape. Reverted.
2. **A leaked bracket.** Mono's error paths inside the bracket at mini.c returned
   without releasing, which on this port is a permanent lock leak (upstream the
   bracket is Apple's per-thread JIT write-protect flag, so leaking it is nearly
   harmless). That was a genuine bug and is fixed, and all three bracket sites are
   audited -- but it was not this cause: the stall reproduced with `depth=1` and no
   leak-reclaim message.
3. **Holding the lock across `mono_resolve_patch_target`** -- this one. That call
   takes Mono's own locks, so holding the port's code-write lock across it inverts
   the order.

### The fix and its measured effect

At the patch loop in `mini.c` (ARM32 takes the `MONO_ARCH_HAVE_PATCH_CODE_NEW`
branch, so the resolve is visible there), the bracket is released around the
resolve and retaken for the store:

```c
mono_codeman_disable_write ();
target = mono_resolve_patch_target (...);   /* computes; takes Mono locks */
mono_codeman_enable_write ();
/* mono_arch_patch_code_new stores, and stays inside the bracket */
```

Safe because of what the lock actually protects: a store to code memory must not
race `sceKernelSyncVMDomain`, the platform's only icache flush. The resolve
computes an address and stores nothing.

| | stall rate | load time |
|---|---|---|
| before | ~40-50% of launches | 55-71 s |
| **after** | **1 of 8 launches** | **66 s every run** |

**Read that carefully.** Under a 45% baseline, one stall in eight has about a 6%
probability, so the sample alone is suggestive rather than conclusive. What makes
it credible is that it is attached to a mechanism that was identified from a
captured stall and then fixed, not to a lucky streak. Load time did not move at
all, which answers the one cost this approach risked -- releasing and retaking per
patch entry adds lock traffic, and it turns out to be free.

Gated by `no-split-bracket.txt`, so it can be reverted from the memory card.

## Still not fixed, and the reason is structural

The surviving stall has a different signature: **no `in compiling a method (JIT)`
mark**, `depth=1`, no leak message. So the lock is held legitimately from outside
the compile path.

Tracing it:

* `vita_codeman_flush_icache` takes the lock itself, so *every* emission path that
  flushes acquires it.
* `mono_arch_patch_code_new` must stay inside the bracket, because it stores to
  code memory -- but it can internally reach trampoline creation, which takes Mono
  locks. Mono's own comment at `mini-runtime.c:1753` says exactly this: "it ends up
  calling mono_create_jump_trampoline ()".

So in that call **the store and the Mono-lock acquisition are intertwined**. There
is no point at which the bracket can be released without dropping protection over a
real store, which is why bracket-splitting can narrow this window but cannot close
it.

### The general fix: shared for stores, exclusive for the flush

The lock over-serialises relative to its own invariant. What must not overlap is a
**store and a flush**; two concurrent stores are harmless. So:

* `begin_write` / `end_write` take a **shared** lock.
* `flush_icache` drops shared, takes **exclusive** (which waits for in-flight
  stores to finish), flushes, releases, retakes shared.

Then a thread holding the lock while blocked on a Mono lock no longer blocks other
writers, and the inversion cannot form regardless of which path holds it.
`sceKernelCreateRWLock` exists in the SDK.

**Not attempted yet, deliberately.** The lock is not a kernel mutex -- it is an
atomic-word owner (`g_write_holder`) with a polling GC-safe wait, recursion depth,
leak reclaim and a 30-second takeover. Converting that is a real concurrency change
to the one mechanism here whose failure mode is an unrecoverable console fault, and
it deserves its own session rather than being the fourth attempt at the end of a
long one.
