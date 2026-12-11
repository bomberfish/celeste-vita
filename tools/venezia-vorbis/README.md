# Virtual-bank FMOD probe

`studio_virtual_probe.c` tests an FMOD 1.10 integration route independently of
the Vita kernel bridge. FMOD sees a PCM16 version of the UI bank through its
public file callbacks. Reads of sample data invoke the packet decoder on the
original compressed VVP fixtures or direct bank reads. No PCM bank is written and no installed bank
is modified. Authored events, mixing and effects remain in FMOD.

This experiment runs on desktop and native Vita FMOD. It accepts the original
150-sample Celeste UI bank and matching privately extracted fixtures. By default
it caches a complete decoded sound per file handle, limited to 8 MiB. Set
`VV_BOUNDED=1` to use `bounded_fixture.c`: a 16 KiB PCM window and a 64 KiB job
request buffer per handle. Backward seeks outside the window restart and replay;
there is no indexed preroll yet. The complete compressed fixture remains in ARM
memory. `peak_pcm` counts only PCM, excluding requests, fixtures, decoder state
and FMOD allocations.

`VV_BANK_READS=1` uses the reusable `vnz_vorbis_fsb` adapter instead of loading a
fixture. It reads each compressed range once through a 4 KiB cache, retaining
unconsumed packets in the 64 KiB request buffer and PCM in a 16 KiB window. Supply
`sources.bin` and `seek.bin` alongside the virtual plan and a setup-header directory in place
of the fixture directory. `bank_sources.py bank output --fmod-library owned.dll`
generates that private metadata and setup directory without converting audio.
`virtual-bank-plan.py` also emits both metadata files. The original FSB seek
table supplies packet preroll anchors, so indexed forward/backward reads no
longer replay the entire preceding track. This host metadata preparation
is not yet the on-device importer requested for production.

## Build on macOS

The opt-in `VV_PORTABLE_FILE=1` compiler definition adds the reusable
`vnz_vorbis_file.h` decoder owner to the portable-cursor path. The native build
uses `-DVNZ_VIRTUAL_FILE=ON`; `VV_PORTABLE_VIEW=1` / `portable-view.txt` still
selects that path at runtime. It maintains separate stream state per open file.
Desktop and native UI/City comparisons pass. Native comparisons align startup
before measuring PCM; they do not establish identical latency. Default-off
native builds remain byte-identical to the frozen two-window history probe.

`bank_registry_probe.c` is a separate all-bank experiment. Build its native
target with `VNZ_BANK_REGISTRY=ON`, `VNZ_PROBE_WORKER_CALLS=ON` and two PCM
windows. `bank_files.c` binds immutable `vnz_vorbis_bank.h` owners to exact FMOD
paths, uses absolute reads for simultaneous file handles, and checks that every
file has closed before freeing metadata. The strings bank passes through.
Music uses streamed virtual metadata to avoid whole-track PCM allocations;
sound effects retain their authored flags. This is not installed game audio.

Native `registry.cfg` contains `worker case updates start_ms`. Cases 0, 1 and 2
play UI, City, and combined City/UI through real-time audio output. Case 3
compares the combined content with a mixer advanced by `System_Update`, while
stream reads remain asynchronous. It waits for audible music before counting
UI triggers. This prevents cold UI loading from shifting the test schedule.
Desktop and native case 3 captures have equal onset/duration and differ by at
most two PCM16 steps. It does not measure real-time latency. The earlier
real-time combined comparison remains failed for unequal event timing; see
the [current audio report](../../docs/audio-venezia-2026-09-25.md).

The owner's desktop FMOD dylibs are x86_64, so build the decoder and probe for
that architecture and run through Rosetta. From the repository root:

```sh
cmake -S src/venezia-vorbis -B work/vv-host-x86 \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES=x86_64
cmake --build work/vv-host-x86 -j4
clang -arch x86_64 -O2 -Wall -Wextra -Werror \
    -I src/fmodvita/include -I src/venezia-vorbis/include \
    tools/venezia-vorbis/studio_virtual_probe.c \
    tools/venezia-vorbis/bounded_fixture.c \
    work/vv-host-x86/libvnz_vorbis_fsb.a \
    work/vv-host-x86/libvnz_vorbis.a -o work/studio-virtual-probe
```

Set both `VV_BANK_READS=1` and `VV_BANK_INDEX=1` to discover source ranges and
seekpoints directly in the original UI bank. This path does not read
`sources.bin` or `seek.bin`. Add `VV_BANK_LAYOUT=1` to generate the virtual PCM
layout from the original bank as well, with 2048-byte alignment and 128 KiB
virtual guards. This uses no `map.bin`, `prefix.bin` or `tail.bin`; the plan
directory can be empty. Three desktop streaming audio comparisons pass with
all five sidecars absent. The native probe exposes the same index path
through `native-index.txt` and can combine it with loaded-library setup lookup.
The combined native path passes the UI streaming probe on Venezia. Its latest
capture has the same onset as the original control and differs by at most one
PCM16 step; this is not a gameplay or authored-loop result.

The native `native-layout.txt` switch builds the layout on the Vita and requires
the runtime index. Combine it with native setup lookup to avoid source, seek,
setup and layout sidecar preparation. This still runs only in the independent
probe app; it does not switch Celeste's production banks.

`VV_PORTABLE_VIEW=1` selects the reusable `vnz_vorbis_view.h` file cursor over
the runtime-generated layout. Native probes select it through
`portable-view.txt`. It replaces the probe's linear sample scan with a cached
sample and binary search, while keeping decoder ownership in the caller.
Three desktop UI comparisons preserve onset and differ by at most one PCM16
step; the City loop preserves onset/duration and differs by at most two steps.
These sanitizer runs use original banks and no layout sidecars. Native UI
playback also preserves onset and stays within one step, with a silent
512-frame tail in the original capture. Repeated City playback exposed a loop
timing failure: backward reads repeat recently discarded PCM decoding and leave
the final layer little scheduling margin. `VV_FSB_PCM_WINDOWS=2` tests a second
16 KiB window to retain that history. Two native repeats pass the complete City
comparison with it, including the loop and cleanup, at a 192 KiB PCM cache peak.
The last layer's opening reads finish about 137 ms before the loop rather than
about 9 ms; two repeated decodes become cache reads of roughly 30 microseconds.
The generic library still defaults to one window. Trace rows now write in
4 KiB batches after FMOD release, with native power ticks and checked writes.

The native build option `VNZ_VIRTUAL_GRAPHICS=ON` adds the independent GXM
workload from `tools/vita-venezia-probe/worker_graphics.c`. It starts after the
decoder reserves CDRAM, runs during FMOD playback and continues for ten frames
after worker close. The host checks sampled pixels, the entire final framebuffer
and frame intervals overlapping audio RPCs. This is a synthetic load, not the
FNA renderer or a gameplay performance measurement. The option defaults off.
Native UI and City comparisons now pass within one/two PCM16 steps after
alignment, including the City loop and verified recovery. The City run checks
2,073 frames and its full final framebuffer; 1,594 frame-call intervals overlap
decoder RPCs. UI event latency increases by one 512-frame mixer block in this
pair, while City's 350.688 ms latency is unchanged. Recording onset and unmatched
tails are reported separately in the hardware report.

Generate a small metadata plan from the original UI bank:

```sh
python3 tools/venezia-vorbis/virtual-bank-plan.py \
    /path/to/original/ui.bank work/virtual-ui
```

The plan contains only a bank prefix, suffix and sample layout. Its builder
uses a temporary zero-filled layout on the host, not a runtime bank converter.
No audio is decoded during planning. `--alignment 32` reproduces the unaligned
control; the default 2048-byte alignment avoids decoding neighboring sounds
when FMOD rounds its file reads. `--high-offset` inserts a virtual 2 GiB hole
without allocating or writing it. `--stream` marks UI waves as streaming for
testing FMOD's streaming reads; it is not a recommendation for UI playback.

For music validation, the desktop probe accepts `VV_BANK_NAME=music.bank` with
runtime index/layout generation. `VV_UPDATES` sets the number of mixer updates
(default 300, maximum 18000); `VV_START_MS` seeks the authored event timeline
before playback. The log records its length, final position and every backward
timeline transition. These controls are diagnostics, not game settings.

`VV_PRIME_UPDATES` starts the event paused and runs that many updates before
unpausing. `VV_STREAM_DELAY_MS` overrides the streaming scheduling lead time
(zero preserves FMOD's default). FMOD 1.10 stores this value in output frames;
the probe converts milliseconds at its fixed 48 kHz output rate and checks the
readback. Older experimental builds wrote the millisecond value directly and
must not be used to assess this setting.

Use `VV_FORCE_STREAM=1` for bounded music playback. The original City event loads
three complete samples unless its WAV loading flags select streaming; bounded
decoder buffers alone do not bound FMOD's sample memory. Comparisons use a
private original-Vorbis control with the same flags and an unchanged compressed
payload. Outside UI tests, the default preserves the source loading flags.

The first desktop City loop comparison starts at 220 seconds and crosses the
authored 224-second loop back to 10.666 seconds. All three distinct layers have
matching onset and loop timing. The mixed output differs by at most two PCM16
steps (the stricter one-step check fails); peak adapter PCM is 96 KiB across
six overlapping streams. This is a desktop result, not a Vita deadline test.
At the default scheduling lead, native real-time layered captures differ even
between original-FMOD repeats. A 500 ms lead with 100 paused updates makes the
original repeats exact over their common recording. ARM and Venezia then match
within two steps over the onset-aligned City loop excerpt. Raw capture onsets
and recording ends still differ; this is not equal startup latency. The probe
logs atomic capture positions around event start and unpause so bank-loading
silence can be distinguished from playback latency. Capture completion alone
is not a music equivalence check.

A 3,000-update native comparison now keeps the two-step limit across nearly
30 seconds of audible music. Start/unpause markers account for the raw onset
shift: both runs begin audio 48,449 frames after unpause, measured at 512-frame
block granularity. The extra non-silent recording tail remains reported. This
uses the same diagnostic lead/priming settings; default-latency playback and
safe suspend/exit still need validation before production integration.

```sh
DYLD_LIBRARY_PATH=/path/to/fmod/dylibs work/studio-virtual-probe \
    /path/to/fmod/dylibs/libfmodstudio.dylib /path/to/original/banks \
    work/virtual-ui /path/to/private/fixtures work/virtual.wav \
    event:/ui/main/rollover_up
```

Replace the plan argument with `-` for the original-bank control. Both runs
capture FMOD's mixed output through its non-real-time WAV writer. Alternatively,
`VV_CAPTURE_DSP=1` captures a bounded master-bus buffer and writes it afterward.
The Vita probe uses that path because its native WAV writer cannot open the
output file in this harness. The DSP performs no allocation or file I/O. Set
`VV_LOG_READS=1` to log virtual read offsets and sizes. Set `VV_PACED=1` for
streaming tests: FMOD's asynchronous open worker needs wall time even when
mixing offline. An unpaced streaming run can finish before loading and produce
silence. Exit success alone is insufficient; compare the actual captured audio.

`VV_TRACE_IO=1` records up to 4,096 virtual read/seek callbacks in memory, with
monotonic times and mixer-frame positions. The probe dumps them only after
FMOD release has joined its callbacks; overflow is reported. Use this instead
of per-read file logging when diagnosing real-time stream scheduling.
`VV_FAST_SEEK=1` prepares cached packet-mode descriptors and refines coarse FSB
seek anchors with header scans, retaining the required preroll packet. It
changes neither compressed bank data nor the MeP job protocol.

For memory checks, compile both the host library and probe with
`-fsanitize=address -fno-omit-frame-pointer`. Original compressed audio, packet
fixtures, metadata plans and rendered output belong under ignored `work/`.

`python3 tools/venezia-vorbis/compare-captures.py original.wav virtual.wav`
reports PCM16 error before and after onset alignment, startup shift, duration
and unmatched tails. Alignment only compares sample content; it does not turn
a delayed or truncated capture into an equivalent playback result. The tool
reports measurements without imposing a universal mixed-audio tolerance.

## Results on 2026-09-24

- Nine UI events render non-silent output within one signed PCM16 step of the
  original desktop FMOD output. The tests include savefile rollover events
  which load several samples.
- For `rollover_up`, alignment reduces four decoded samples to one and the
  decoder's PCM cache peak from 1,075,200 to 4,480 bytes. Output is byte-identical
  between aligned and unaligned virtual layouts.
- A 2,187,753,472-byte virtual bank successfully reads audio above 2 GiB and
  produces identical output to the ordinary virtual layout. Its metadata uses
  only 131,448 bytes on disk. The native Vita probe also passes the corresponding high-offset test.
- Forced streaming of `button_select` above 2 GiB passes AddressSanitizer and
  matches a forced-streaming original-Vorbis control within one PCM step, with
  the same captured onset and duration. The callback still caches that entire
  438,400-byte sound. This is not evidence of bounded real-time decode.

Private evidence: `work/venezia-vorbis-20260924/virtual-ui*/`. The broader
[audio report](../../docs/audio-venezia-2026-09-24.md) tracks hardware blockers
and the requirements before production integration.

## Native results and limitations

Build `tools/vita-fmod-probe`'s `virtual.self-self` target for the independent
VNZP00001 test app. See that tool's README for its private input layout. The
shared probe takes explicit FILE log streams because Vita's `freopen` on
stdout/stderr silently discards writes. `studio_virtual_probe.h` also exposes a
test-only synchronous fixture-decoder hook; the native `mep-*` cases bind it to
`virtual_mep.c`. No proprietary assets are packaged with these tools.

Native `rollover_up` output differs from original FMOD Vorbis by at most one
PCM16 step. Aligned and >2 GiB virtual layouts produce identical WAV files.
The real FMOD callback invoking Venezia also produces that identical WAV, with
successful firmware-patch restoration, memory release and module unload.

Cold streaming does not pass equivalent playback: the ARM adapter starts
21.333 ms late (at most one PCM step different after alignment), while the
one-shot MeP adapter starts 704 ms late and cuts the quiet tail. This exposes
the full-sound decode/startup delay. A non-silent capture alone is not a quality
pass. Do not switch music banks based on the short-sound result.

The native `bounded-*` cases use ARM jobs; `mep-bounded-*` cases use the retained
MeP service through `tools/vita-venezia-probe/mailbox_client.c`. The latter keeps
a dedicated user thread inside the kernel session and exchanges one serialized
job at a time through uncached CDRAM. FMOD release must join its callbacks before
the worker is stopped. An unresolved call retains its process and allocation.

The opt-in `VNZ_PROBE_SYSCALL` native build loads a small user shim after the
kernel provider. It moves the session out of module startup and passes eight
successive short sessions with paired reset, plus the native real-time audio
comparison. The syscall export cannot be unloaded in the observed firmware;
it stays idle until the test runner reboots and checks the player baseline.
The per-session buffers, mappings, firmware patch and clock override are still
released/restored before the worker returns. It is not a production lifecycle
implementation; active process exit and suspend/resume still need handling.

Native bounded ARM streaming has the same captured onset as original FMOD and
differs by at most one PCM16 step. The bounded MeP capture starts 74.7 ms later
and has the same maximum difference after alignment. Its PCM cache is 16 KiB,
down from 438,400 bytes for the tested sound. These are paced non-real-time
mixer captures, not gameplay deadline measurements.

The standalone bounded reader passes sequential, unaligned, backward/forward
and end-boundary reads against independent full PCM under ASan, including a
138-second track. A full-track hardware test decodes successfully but has an
unresolved user-worker shutdown after kernel cleanup. Keep this transport in
the independent probe. Production assets and Celeste's executable are unchanged.

Subsequent full-track retries complete worker join and unload, including at the
supported 333 MHz execution clock, which the bridge restores afterward. At that
clock, bounded and direct-bank MeP captures match the original onset and differ
by at most one PCM16 step. The direct-bank capture reads the tested 54,816-byte
compressed sample in fourteen file reads and produces the same WAV as the ARM
adapter. The earlier shutdown failure remains unexplained.

The direct reader passes all 182 samples under ASan, including full music
tracks. Three desktop FMOD controls cover a short sound, a layered event and
forced streaming; each matches original onset and stays within one PCM16 step.
Set `VV_REALTIME=1` for actual audio output and FMOD's own mixer/streaming threads;
without it, captures remain paced non-real-time tests. A real-time short sound
does not establish sustained music, seek/loop or game-suspend correctness.
