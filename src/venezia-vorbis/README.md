# Venezia Vorbis experiment

A reusable fixed-point Vorbis packet decoder for the Vita's media coprocessor.
The packet API, optional FSB adapter and Vita transport have separate interfaces;
none embeds Celeste paths or requires re-encoding the source audio. See
[BUILD.md](BUILD.md) for standalone host, MeP and Vita builds.

Celeste now has an opt-in [original-bank runtime](../../docs/venezia-integration.md)
under `src/vitaaudio`. It packages these modules and copies original banks during
setup without transcoding. Integrated Temple and Reflection combat recordings,
first-line dialogue, active Farewell entrance movement and a fifteen-load
chapter route pass complete thirty-second digital-output checks. A ten-minute
Temple run also passes. The normal installed game retains converted banks;
original-bank playback is available in a separate beta. Full console sleep is
still unverified. See the [current validation report](../../docs/audio-venezia-2026-09-28.md)
for exact builds, workloads and remaining checks.

The selected native implementation runs at 222 MHz. It combines IVC2 SIMD
kernels with concurrent packet synthesis, preserving serial overlap and output
order. Its packet planner fills bounded PCM windows from actual Vorbis block
sizes and retains short tails without enlarging the cache. The current native
candidate has 32 stream slots; that is a context limit, not a playback guarantee.
The Vita provider reserves 4 MiB of CDRAM before graphics allocation and uses
no diagnostic file logging. Portable defaults remain eight streams and one
16 KiB PCM window. The current compressed-codec experiment uses one 64 KiB FSB
window plus three 64 KiB producer-queue windows per stream; the earlier virtual
PCM-file experiment used two 64 KiB FSB windows.

## Historical development results

These results describe earlier candidates. Their open investigations and failed
runs are retained for context; the current acceptance record is linked above.

Original-bank recordings pass repeated City, Mirror Temple,
Summit and stationary Reflection fight-track comparisons. Farewell recordings also match independent desktop
FMOD playing the original bank; its older MPEG conversion is not an equivalent
sample reference. Recorded music is verified separately from event timing,
movement and lifecycle behavior. Full console sleep and wider gameplay
validation remain open. The installed game still uses converted banks.

A subsequent ten-minute Temple run reported one music-bank callback error and
refused normal cleanup. It recovered by reboot, with player files verified.
The final recording still matches its reference closely, but that does not
resolve the callback failure. A focused repeat confirms an OPEN rejected with
all sixteen decoder slots occupied. The 32-slot candidate passes complete native
PCM replay, owner exit during DECODE, and clean replay from the next client.
Sixteen short streams and four full music streams meet all measured deadlines;
the simultaneous 32-stream stress does not. Fresh FMOD comparisons also pass.
The five-chapter route and long Temple repeat also complete without callback
errors. The repeat's complete final recording passes independent scalar-source
validation; its direct recording-pair comparison remains failed because the
recordings overlap for less than the required 20 seconds. Movement checks are
still in progress.

The [September 26 report](../../docs/audio-venezia-2026-09-26.md) records current
acceptance and limitations. Older hardware results retained below describe
their particular builds and clocks; they do not replace that acceptance record.

An isolated [compressed-codec adapter experiment](../../docs/audio-venezia-direct-2026-09-27.md)
keeps FMOD's original compressed sample storage. Its current bounded producer
admits thirty-two replacement sources and leaves additional sources on native
FMOD. Streamed decoders own independent file descriptors so background reads
cannot disturb FMOD's buffered cursor. City music comparisons and a 14-death
movement test pass, including 156 decoder lifetimes and simultaneous native
fallback. Chapter-load routes also pass lifetime checks.

Larger bounded caches/windows and a two-second Studio stream scheduling lead
resolve the tested stationary Temple delivery and relative layer timing.
Complete thirty-second recordings match independent desktop FMOD. A six-second
final-master excerpt also matches continuous SceAudio output within one PCM16
step, with no repeated buffers in the eight-second audit. These results do not
establish general gameplay performance or complete lifecycle acceptance. The first
active Temple run completes its decoder lifetimes but repeats output buffers.
Prioritizing blocked readers and shortening the initial fill reduce the stalls;
uniformly smaller decode batches increase steady-state work. A bounded 3.07 MiB
PCM cache now compares complete compressed content and pins live entries. Packing
variable-sized entries removes accumulated music delay in one active run, but
that run still repeats five output blocks. Complete cached clips can also bypass
the producer. That candidate closes all 312 source lifetimes, yet still fails
continuous output and encounters storage reads over 200 ms. Eight output buffers
pass a subsequent six-second combat excerpt with no repeats and at most one
PCM16 step of difference. The complete music timing also passes, while measured
digital output lead rises from roughly 35 to 77 ms. That run has shorter storage
reads. The full thirty-second combat audit also passes with zero repeats across
3,000 output calls, RMS difference 0.271 PCM16 and maximum one step. All 294
source lifetimes close, with no fallback and verified recovery. Its longest
source read is only 20.838 ms, so tolerance of the earlier 241 ms storage tails
fails a bounded storage challenge: sixteen 250 ms pauses produce 41 repeated
output blocks and 428 ms of final music drift. A deeper decode queue reduces
steady waits but still fails the stress audit
when partially cached sounds start behind blocked jobs. A warm-start follow-up
passes host concurrency, all 194 real PCM fixtures and the full hardware stress
audit. With all sixteen pauses injected, its thirty-second master matches
continuous returned output within one PCM16 step, with zero repeated blocks
and 0.548 ms final music drift. All 284 source lifetimes close without fallback
or failure; recovery and protected-file verification pass. It copies existing
partial prefixes into the initial queue window so recurring sounds can start
while the producer is blocked. The isolated candidate uses three 64 KiB queue
windows and the same 3.07 MiB cache and eight DSP buffers. The build removing
only the injected delays also passes normal Temple combat: 277 lifetimes close,
zero output blocks repeat, the complete master matches within one PCM16 step,
and final music drift is 0.885 ms. Reflection combat also passes with 173 closed
lifetimes, eight deaths, boss beams/projectiles, zero repeated blocks and a
full-master difference of at most one PCM16 step. A six-stop route through City,
Temple, Reflection, Summit, Farewell and City also passes, closing all 112
lifetimes with continuous final City output. Farewell remains in its opening
dialogue during that route. Two ten-minute attempts encounter the existing Mono
startup lock before gameplay; they recover safely but supply no long-session
audio verdict. An isolated JIT candidate releases the code writer around switch
table allocation and before allocator commit. Controlled contention reproduces
the old lock-order cycles; twenty control/candidate sanitizer cases and 128 ARM
instruction cases pass. Temple and Reflection combat also pass on that build,
with no repeated output blocks and at most one PCM16 step of master/output
difference. The exact earlier hardware stall remains unattributed, and other
broad JIT guards remain. Its six-stop chapter route also passes, with 126 closed
lifetimes and continuous final City output within one PCM16 step. Farewell stays
in dialogue during this route. The ten-minute Temple run survives gameplay but
reports an earlier stream-open/read failure during cleanup. All source lifetimes
balance, and protected-file recovery succeeds; allocation versus metadata failure
is being diagnosed. It supplies no accepted long-session audio result.

The cache is also exposed as an optional portable target; its implementation
matches the validated candidate, and its public target passes the existing
cache tests under ASan/UBSan plus standalone host/Vita and C++ consumer builds.
The FMOD integration and scheduler now live in the opt-in `src/vitaaudio`
component. They are not enabled in the default converted-bank build. Long loops,
broader gameplay, memory use and full power lifecycle remain under validation;
the September 27 report records the exact builds and acceptance limits.

## Layers and ownership

| Layer | Current implementation |
|---|---|
| Packet decoder | `decoder.c`, public `include/vnz_vorbis.h`, BSD Tremor/libogg dependencies |
| MeP execution | `mep/runtime.c`, `mep/image.ld`, `mep/fixture_main.c`; private workspace and owned stack |
| Bounded jobs | `jobs.c`, `include/vnz_vorbis_jobs.h`; configurable stream contexts, 64 KiB input/output limits |
| IVC2 kernels | Opt-in overlap, window, MDCT and PCM kernels; host models and exact hardware PCM |
| Vita transport | Experimental `vita/engine.c`, resident `vita/worker.c`, `vita/client.c` and optional `vita/modules.c` loader; isolated native and game probes |
| Container/game adapter | Virtual-bank registry in `tools/venezia-vorbis`; bounded callback I/O into original banks through the native worker |
| Original FSB sample reader | Separate `vnz_vorbis_fsb` library; callback I/O and job transport, bounded compressed and PCM buffers |
| Optional PCM cache | `vnz_vorbis_pcm_cache`; caller-owned storage, exact encoded identity, pinned complete clips and published prefixes; no platform or FMOD dependency |

The core takes complete Vorbis packets, not `.ogg` files or FMOD banks. An Ogg
adapter must demultiplex pages. An FSB adapter must read its length-prefixed
packets and supply identification, comment and setup headers. Celeste's FSB5
banks omit the setup packet and identify it by a CRC; the fixture extractor
obtains it from the owner's FMOD library. No compressed audio is re-encoded.

Keep container parsing, filesystem access, FMOD state and firmware addresses
outside the packet API. The experimental persistent transport copies bounded
requests and PCM, and retains generation-tagged stream handles across jobs;
it does not pass application pointers to the coprocessor. Ownership, seeking,
owner-exit cleanup and LiveArea suspension have isolated tests. Full power
suspend and gameplay capacity remain open requirements. See the
[Vita backend documentation](vita/README.md) for its lifecycle contract.

## Packet API

1. Call `vv_decoder_create` with the three headers in identification, comment,
   setup order. Header buffers can be released when the call returns.
2. Submit a packet with `vv_decoder_submit`. Its buffer can be reused after
   this synchronous call returns. Use granule position `-1` when unknown;
   provide the exact final frame count with the last packet and EOS set.
3. Repeatedly call `vv_decoder_read` until it returns zero. The output contains
   interleaved signed PCM16; its return value counts frames, not samples or
   bytes. Reserve `frames * channels` samples. Negative returns are errors.
4. Drain pending PCM before submitting another packet. Otherwise submit returns
   `VV_NEED_OUTPUT`. Submitting after EOS requires a restart first.
5. Destroy the decoder when done. `vv_decoder_destroy(NULL)` is allowed.

`vv_decoder_restart` retains setup data and resets overlap/sequence state.
Restarting from the beginning is tested. It is not an arbitrary sample seek:
an adapter must arrange packet preroll and discard output before its target.
The FSB adapter supplies this preroll; a native three-layer City music loop
matches the reference within two PCM16 steps. Other authored transitions still
need gameplay validation.

`vv_setup_create` prepares headers/codebooks once. Pass that setup to
`vv_decoder_create_with_setup` to share it between streams; each decoder keeps
its own DSP, packet, overlap and output state. Each holds a setup reference,
so the caller can release its reference after creation. References are local to
one serial worker, not atomic. The job layer caches up to `VV_JOB_STREAMS` exact
header sets and evicts only unused setups. The eight-stream hardware fixture used
52% less arena memory and 43% less RPC time after sharing, with identical PCM.

Current limits are mono/stereo, headers of at most 256 KiB each and audio
packets of at most 65,535 bytes. A decoder cannot be called concurrently.
The experimental MeP allocator has one global arena and is not a multithreaded
or multi-worker allocator. Upstream Tremor does not check every allocation
failure; this is a trusted-asset experiment, not a hardened untrusted-input
decoder. `VV_NOMEM` does not promise recovery from every internal allocation
failure.

## Bounded job API

`vnz_vorbis_jobs.h` defines a pointer-free little-endian request format around
the packet decoder. Initialize a worker's `vv_jobs` once, then execute OPEN,
DECODE, RESTART and CLOSE jobs serially. OPEN creates a generation-tagged handle;
CLOSE invalidates it. Clear all worker state before freeing its arena.

`VV_JOB_STREAMS` defaults to eight and can be selected through CMake; the MeP
build script accepts `VV_MEP_STREAMS` for the same limit. Objects
sharing a `vv_jobs` instance must use the same definition; the pointer-free job
wire format does not change. A larger limit does not guarantee enough arena
memory or real-time delivery. The current native candidate uses 32.

DECODE returns the number of input packets consumed and output frames written.
When PCM fills, resubmit only the unconsumed packet suffix; a zero-packet job
can drain buffered PCM. Setup and overlap state persist between jobs. Each job
has at most 64 KiB of input and 64 KiB of PCM output. This is a processing API,
not a thread-safe queue, hardware submission API or real-time guarantee.

`vv_jobs_test fixture.vvp reference.pcm` interleaves eight streams with varied
small output buffers, restarts them, and compares every returned byte. All 182
fixtures pass under ASan with the MeP allocator, including eight complete music
tracks. The separate `VV_MEP_JOBS=1` hardware fixture also passes eight streams
inside one RPC. `VV_MEP_SERVICE=1` builds retained state across RPCs; its transport
is still experimental. The isolated mailbox bridge connects it to FMOD, but
its temporary firmware-reset lifecycle is unsuitable for production.

`vv_setup_cache_test first-format.vvp second-format.vvp` checks that warming a
second format preserves the first while empty cache slots remain, then reuses
both through 100 alternating stream lifetimes. Supply fixtures with different
Vorbis headers, such as mono and stereo; the test requires at least two slots.

`vv_mixed_streams_test fixture.vvp scalar-fnv [...]` instead keeps different
fixtures alive together. All 182 fixtures pass in 25 groups under ASan/UBSan
(legacy shift checks excluded), with two complete replays per stream, including
eight distinct full music tracks. The largest observed arena peak is 489,504
bytes. These fixtures use two exact header sets; the result is not a general
memory guarantee for other encoders or a hardware voice-capacity measurement.

## Original-bank metadata

`vnz_vorbis_index.h` locates the FSB5 inside a RIFF/FEV bank and reads its sample
ranges, format, setup checksums and seek tables through an exact-read callback.
It uses a 4 KiB metadata cache and skips compressed payloads. The index owns
sample/seekpoint memory; close dependent streams before closing the index.
There are no FMOD, Vita, filesystem or desktop-tool dependencies in this parser.
The caller supplies the encoder's Vorbis block sizes (`0xb8` for these banks).
Unsupported containers, multiple sample banks and malformed ranges fail closed.

All 4,969 samples and 22,366 seekpoints across the six owned original banks match
the independent Python reference, including logical offsets above 4 GiB.
ASan/UBSan checks also cover truncation, I/O failure, invalid seeks and overflow.
The desktop FMOD probe can use `VV_BANK_INDEX=1` with `VV_BANK_READS=1`; three
streaming captures without source/seek sidecars preserve onset and differ from
original output by at most one PCM16 step. The native runtime index and setup
lookup also pass through real-time FMOD playback on Venezia: the latest capture
has the same onset as its original-bank control and differs by at most one
PCM16 step. Runtime generation of the virtual PCM layout is described below.

## Virtual PCM layout

`vnz_vorbis_layout.h` builds the metadata for a PCM16 view from the original bank
and its index. It returns a prefix, suffix and sample ranges; it never reads
compressed payloads or allocates virtual PCM. The caller's file callback supplies
decoded sample bytes and zero-filled alignment/guard gaps. The view owns its
metadata until `vv_fsb_layout_clear`; it borrows no source or index memory.

The builder removes Vorbis setup/seek chunks from the PCM view, retains other
sample chunks including authored loop points, and updates RIFF/SND/SNDH sizes.
It supports 32-byte sample alignment or 2048-byte physical-read alignment,
optional guard gaps and a high-offset test gap. The file must fit FMOD's unsigned
32-bit size field. Metadata is capped at 16 MiB; unsupported wrapper layouts,
odd-sized embedded FSBs and overflowing virtual banks are rejected.

`vnz_vorbis_view.h` supplies a separate file cursor over that immutable layout.
It copies metadata, fills alignment gaps with zeros, and obtains PCM windows
through a caller-supplied callback. It allocates nothing and has no FMOD, Vita
or decoder dependency. Each file owns its cursor; callbacks and shared decoder
access must be serialized by the caller. Sample lookup retains the current
sample and uses binary search after crossing a boundary or seeking elsewhere.
EOF returns a short successful read. Callback errors preserve only the copied
prefix and its cursor position. Host sanitizer checks cover 5,000 samples,
20,000 random reads, malformed windows, partial failure/retry and offsets near
the 32-bit file limit. The integration probe can select it with
`VV_PORTABLE_VIEW=1`. Native UI playback preserves onset and differs by at most
one PCM16 step; the original capture's extra 512 frames are silent. Repeated
City playback exposed a loop timing failure when backward reads discard recent
PCM. With the optional two-window history below, two subsequent native City
captures pass within two steps across more than 30 seconds of audible music
each, including the authored loop and verified decoder cleanup.

All six original banks build under ASan/UBSan without payload reads; five UI
layouts match the existing independent Python plans byte for byte. Synthetic
tests preserve loop/channel chunks when removing an intervening Vorbis chunk,
reject malformed chunk lengths, and exercise cleanup on each I/O failure.
Three desktop FMOD streaming comparisons with the layout directory empty have
matching onset and at most one PCM16 step of difference. Native ARM and Venezia
playback with generated layouts and loaded-library setups also pass. Their
onsets differ from the fresh original by 21.333 ms in opposite directions;
after alignment, audio differs by at most one PCM16 step, with silent unmatched
tails. Preserving loop metadata does not establish correct loop playback.

## Original-bank sample reader

`include/vnz_vorbis_fsb.h` exposes an ARM/host adapter independently of the packet
decoder library. Supply an exact-read callback, the original sample's byte range,
format/frame metadata, its setup header, and a serialized job executor. It reads
FSB5's u16 packet lengths directly; it does not allocate the whole compressed
sample or re-encode audio. Its 64 KiB request retains unconsumed packets, and its
4 KiB read cache retains prefix lookahead across block boundaries. Sequential
decoding reads each compressed range once. The PCM window is 16 KiB per stream.

`vv_fsb_stream_window_limit` can request a smaller decoded window while keeping
that allocation. A caller can use a short first fill, then larger batches for
sustained playback. The limit must contain whole PCM frames. Cached windows can
return more data, and seeking may decode several windows; this is a batch-size
limit, not a time guarantee. The original `vv_fsb_stream_window` API continues
to use the configured full window. Both paths pass all 194 complete PCM/seek/I/O
fixtures, including varied limits down to one frame and invalid-limit recovery.

`VV_FSB_PCM_WINDOWS=2` optionally retains the previous window in a 32 KiB ring.
Small backward reads can then reuse PCM without restarting the decoder or
discarding pending packets. Real seeks invalidate both windows. The default
remains one window; the native FMOD history candidate explicitly selects two.
Both configurations pass all 182 refined-seek fixtures under sanitizers; the
two-window configuration also passes all fixtures without packet-mode hints.
This changes ARM-side buffering, not the MeP image or decoder arena.
Two native City repeats pass with a 192 KiB PCM cache peak across six overlapping
streams. Two expensive loop-opening backward reads fall from roughly 80/67 ms
to 29/26–27 microseconds, leaving about 137 ms before the final layer is needed.
These are isolated playback results, not gameplay voice-capacity measurements.

The adapter copies source metadata and consumes the setup during open. I/O,
executor contexts and optional seekpoints must outlive the stream. Callback
offsets are 64-bit; platform adapters must reject offsets they cannot represent.
Original FSB seek anchors identify a preroll packet and the first output frame
after it. The reader restarts at the nearest earlier anchor, discards preroll
and adjusts the final granule for the new origin. Without an index it replays
from the beginning. It has no knowledge of FMOD, Celeste, Vita
addresses or stdio. The container supplies the setup and block-size metadata.

`vv_fsb_stream_test bank sources.bin sample-index setup.bin reference.pcm [seek.bin]`
checks sequential, unaligned and backward/forward reads, logical offsets above
4 GiB, read failures and truncated packets. `VV_ALL_SEEKPOINTS=1` visits every
supplied anchor; `VV_FAST_SEEK=1` also checks 64 random positions using packet-mode
hints, and `VV_WINDOW_LIMITS=1` varies output sizes down to one frame. The current
64 KiB read/PCM configuration passes these checks for all 4,969 samples and
22,366 usable anchors under ASan/UBSan against the accepted full scalar PCM.

The earlier 182 original-bank fixtures match
independent scalar PCM under AddressSanitizer with the MeP allocator, including
indexed preroll boundaries and exact end trimming after seeks. It also
checks that sequential decoding does not reread compressed data. Private
`sources.bin`/setup metadata can be generated with
`tools/venezia-vorbis/bank_sources.py`; the optional runtime index replaces these
source/seek sidecars. An optional native setup lookup is described below.

`vnz_vorbis_file.h` combines that bounded stream with the virtual file cursor.
Each open file has its own decoder, position and callback contexts; banks share
only immutable layout metadata. A sample resolver supplies source ranges and
setup packets, so this layer has no FMOD, filesystem or Vita dependency.
It opens a decoder only when PCM is read, closes it when switching samples,
and preserves partial-read progress on failure. A failed decoder close prevents
further reads until the caller closes the file and recovers its transport.

Sanitizer tests interleave four files across two distinct banks and compare
complete mono/stereo PCM, seeks, failed sample resolution and failed close.
Both cache configurations pass; the full-track case also passes. An opt-in
FMOD probe uses this owner through `VNZ_VIRTUAL_FILE=ON` and the portable cursor
switch. Desktop UI and City loop comparisons preserve onset/duration and agree
within one/two PCM16 steps. Native UI and City comparisons also pass after
aligning their different startup times, including the authored music loop.
Multi-bank game playback remains experimental.

`vnz_vorbis_bank.h` owns the immutable index, layout and packet-mode profiles
for one original bank. A caller-supplied setup lookup runs during preparation;
the returned packets remain borrowed until the bank closes. Pass the bank's
layout and `vv_fsb_bank_resolve` to `vv_fsb_file_open` for independent readers.
Shared source callbacks must support concurrent absolute reads; a per-file
resolver can replace the source callback/context when necessary. Close every
file before its bank. Metadata preparation does not read compressed payloads.
The host sanitizer test covers original music/SFX banks, four interleaved files,
complete PCM and indexed seeks.

`vita/setups.h` provides a caller-owned cache over a loaded 32-bit module's
readable segments. It uses the same checked portable setup scanner and contains
no proprietary codebooks or fixed module addresses. Prepare it serially and
keep the source module loaded until all borrowing banks and decoders close.

An optional `vv_packet_modes` descriptor lets the reader refine coarse seek
anchors by scanning packet headers. Adjacent blocks contribute `(a + b) / 4`
frames; the scan keeps one complete preroll packet and decodes from there.
This avoids synthesizing and discarding the audio between an anchor and the
requested frame. The reader copies and validates the descriptor during open;
omitting it retains the original seek path. The descriptor must describe the
same setup packet as the sample.

`vv_setup_get_packet_modes` exports the descriptor from a prepared setup.
`vv_fsb_read_packet_modes` is a separate, optional setup-only helper for FSB
callers; using that helper requires linking the packet decoder. The core FSB
reader still has no decoder-library or platform dependency. Cache descriptors
per exact setup/format combination before playback. The experimental FMOD probe
enables this path with `VV_FAST_SEEK=1`; it is not enabled in Celeste.

All 182 sample fixtures pass exact scalar PCM with refined backward/forward
seeks, packet-anchor boundaries, 64 randomized unaligned reads each, and invalid
descriptor checks under ASan/UBSan. The first native three-layer City test now
passes the authored loop at FMOD's default scheduling lead with at most two
PCM16 steps of difference over the aligned recording. See the
[September 25 report](../../docs/audio-venezia-2026-09-25.md) for timing and limits.

`vnz_vorbis_setup.h` provides an optional lookup for setup records in an owned
32-bit FMOD image. The caller supplies readable memory regions and their virtual
addresses; the adapter checks every candidate pointer and complete packet range,
and rejects conflicting records for the requested checksum. Returned bytes are
borrowed from the image and must stay alive until consumed by the decoder. No
setup packets or platform addresses are included in the library. Resolve the
bank's unique checksums once before playback, then cache those borrowed views.
The native probe resolves both required setups from loaded FMOD segments and
passes combined setup/index playback without source, seek or setup sidecar
reads. The firmware transport's suspend/exit lifecycle remains experimental.

## Host build and correctness tests

From the repository root:

```sh
cmake -S src/venezia-vorbis -B work/vv-host -DCMAKE_BUILD_TYPE=Release
cmake --build work/vv-host -j4
work/vv-host/vv_packet_test path/to/fixture.vvp output.pcm
```

The test checks the exact frame count, then restarts and compares 127-frame
reads against full reads byte for byte. `tests/float_reference.c` independently
compares the output against floating-point libvorbis, allowing at most four
PCM steps of fixed-point rounding difference. On macOS with Homebrew libvorbis:

```sh
cc -O2 -I/opt/homebrew/include -L/opt/homebrew/lib \
    src/venezia-vorbis/tests/float_reference.c -lvorbis -logg -lm \
    -o work/vv-float-reference
work/vv-float-reference path/to/fixture.vvp output.pcm
```

Configure a second build with `-DVV_TEST_MEP_ARENA=ON` to exercise the MeP C
runtime on the host. Add `-DVV_TEST_IVC2_OVERLAP_MODEL=ON` to check the vector
call sites' eight-byte alignment, even lengths and nonoverlapping buffers using
scalar arithmetic. These builds can use
`-DCMAKE_C_FLAGS='-fsanitize=address -fno-omit-frame-pointer'`.
The model does not emulate IVC2 instructions or prove their hardware semantics.
`-DVV_TEST_IVC2_WINDOW_MODEL=ON` also checks window multiplication call sites.
All 182 fixtures match the scalar reference under ASan with that model. The
corresponding `VV_MEP_WINDOW=1` kernel builds alongside `VV_MEP_IVC2=1` and passes
the ui-0121 hardware PCM/cleanup check. Its roughly 0.5% timing difference does
not establish a useful speedup. It preserves the signed high
product followed by a one-bit shift, including Tremor's discarded low bit.

Local validation passed 174 short UI/effect/music fixtures plus eight complete
stereo music tracks, including Badeline's fight and Farewell's finale. All
three host builds produced identical PCM. The independent libvorbis comparison
differed by at most two PCM steps. These are correctness results, not speed
measurements or exhaustive coverage of all assets.

Private fixtures and extracted setup packets must stay outside this source
directory. `tools/venezia-vorbis/extract-fixtures.py` takes an owned bank directory,
its FMOD PE library and a local output directory. It creates `VVP1` fixtures:
magic, little-endian final frame count, three length-prefixed headers, packet
count, then length-prefixed audio packets. Every count/length is 32 bits.

## MeP build

The optional `VV_PACKED_CODEBOOK` host setting / `VV_MEP_PACKED_CODEBOOK=1`
MeP setting stores direct Huffman code lengths in unused bits of the existing
lookup words. It avoids a dependent length lookup without increasing table
memory; binary-search hints retain their original representation. The option
is off by default. All 182 fixture hashes, 520 direct/fallback/truncation cases
and 30,240 residue boundary cases pass host sanitizer checks. Native short UI
and four-copy full-track tests produce exact PCM and meet every deadline.
The matched full-track delivery times are 67.369 seconds without packing and
67.236 seconds with it; RPC totals differ by only 0.28%. This single pair does
not establish a useful speedup, so the resident provider keeps its prior image.

The validated local toolchain is TeamMolecule mepsdk commit
`dd639d89078ac9d1238e06068edfcde384947f33`, GCC 6.3, with the IVC2 patch. It runs
under Linux aarch64 in the local `celeste-mep-build:20260924` Docker image.
The work archive records the toolchain's build inputs and log.

```sh
docker run --rm \
    --mount "type=bind,src=$PWD,dst=/repo" \
    --mount "type=bind,src=$PWD/work/venezia-vorbis-20260924,dst=/work" \
    celeste-mep-build:20260924 \
    sh /repo/src/venezia-vorbis/mep/build.sh
```

Output: `work/venezia-vorbis-20260924/decoder-mep/decoder.elf`, map and disassembly.
On Linux without Docker, set `MEPSDK` to the absolute toolchain directory and
pass an output directory as the build script's first argument.
Add Docker option `-e VV_MEP_IVC2=1` for the experimental vector build in
`decoder-mep-ivc2/`. The build runs `tools/venezia-vorbis/check-image.py`; keep
this preflight before every hardware launch. Its corruption tests run with:

```sh
python3 tools/venezia-vorbis/test_check_image.py
```

The image maps file offsets directly at `0x20000000`, with core code beginning
at offset `0x1000`. The RPC entry stays in core mode. VLIW functions live in a
separate `.vtext` section aligned to eight bytes; merging them with core `.text`
can silently misdirect MeP's VLIW64 branches. The validator checks that layout,
function alignment, segment bounds and the reserved communication buffer. It
does not prove instruction correctness or make arbitrary images safe to run.

`-ml -mc=far -mtf` supplies far code/data/function-pointer addressing. Scalar
files disable coprocessor register allocation because this GCC reload path can
emit an invalid coprocessor-to-`$lo` move. Only vector kernels enable IVC2.
Minimal freestanding headers avoid unrelated globals from the libk headers.

The current hardware fixture uses a 4 MiB CDRAM allocation: image below 256 KiB,
arena up to 2 MiB, input at 2 MiB and PCM at 3 MiB. Input and PCM each have a
1 MiB limit. It cannot run the complete long-track fixtures without a streaming
transport. The ARM/kernel harness is built separately with VitaSDK.

The retained service has an experimental compact alternative: build MeP with
`VV_MEP_COMPACT=1` together with `SERVICE`, `PRIVATE` and `STACK`, and configure
the native probe with `-DVNZ_SERVICE_COMPACT=ON`. It reserves 2 MiB, with a
`0x19f000`-byte heap and separate 64 KiB request/output buffers at offsets
`0x1e0000` and `0x1f0000`. Code, private stack and service state stay disjoint.
Both sides use `mep/service_layout.h`; the provider verifies the ELF's descriptor
at offset `0x800` before allocation or media access. A compact provider rejects
legacy images and mismatched layouts. The default provider still accepts the
previously validated 4 MiB images with an empty descriptor gap.

The compact shared-engine test passes exact short-fixture PCM, ordinary codec
error recovery, normal close and reopen on hardware. It rejects a corrupted
layout before touching media. Host sanitizers pass 169 short fixtures through
two service cycles each, plus the earlier 182-fixture mixed-stream arena check.
The compact worker also passes normal clients, external closure, full four-copy
music capacity and eight fixture passes beside FNA, all with verified recovery.
It returns 2 MiB of graphics data to CDRAM in the copied Summit observation.
Compact callback/RPC overlap and full system sleep remain unconfirmed; the
selected backend and production audio remain unchanged.

That build also produces `venezia-decoder-probe.vpk` with its own title ID,
`VNZP00001`. This separate app is now installed and runs the hardware tests;
Celeste's playable executable has been restored. The kernel module, image and
fixture remain separate inputs under the harness's configured data directory;
they are not bundled into the VPK.

## Optimization status

The optional overlap-add kernel processes two 32-bit lanes per IVC2 register,
unrolls eight samples, and uses explicit coprocessor loads/stores to avoid the
SDK intrinsic's stack transfers. Generated VLIW64 bundles pair some address
arithmetic with `cpadd3.w`. The scalar default remains the reference.

Stage sampling identifies MDCT and residue decoding as the largest costs. The
optional generic-butterfly MDCT kernel (`VV_MEP_MDCT=1`) matches all host fixtures
and the corrected hardware image, but is no faster than scalar and stays off.
The window kernel also offers no convincing speedup. The short first-table
Huffman path (`VV_MEP_FAST_CODEBOOK=1`, host `VV_FAST_CODEBOOK=ON`) avoids two far
bit-reader calls while retaining libogg boundary checks. All 182 ASan fixtures
match; hardware decode time falls about 2.8% on ui-0121 and 3.9% on the full
138-second Badeline glitch track. These flags remain opt-in.

The probe can temporarily select the supported 333 MHz execution clock and
restore its previous value afterward. The long track's RPC total falls from
about 36.15 seconds at 166 MHz to 18.41 seconds at 333, or 17.68 with fast Huffman
reads. Those are isolated measurements, not a gameplay frame-rate gain. PCM
conversion, further VLIW scheduling and multiple V-Threads remain candidates.
`VV_MEP_PCM=1` now builds an optional stereo conversion kernel: two frames per
register, four pairs unrolled, with scalar fallback for short or unaligned reads.
It shifts, clips and interleaves entirely in IVC2 registers. The host contract
model (`VV_TEST_IVC2_PCM_MODEL=ON`) matches all 182 scalar fixture hashes, including
fragmented reads, under ASan/UBSan. Edge/random self-checks cover signed clipping,
channel order and output tails; native probes run them at service initialization.
The MeP image passes layout validation, and its first stereo UI hardware capture
is byte-identical to the scalar reference with all deadlines and cleanup passing.
The matched four-stream full-track comparison also passes exact PCM, all 1,628
deadlines and cleanup, reducing measured decode time from 75.14 to 73.30 seconds
(2.45%). This uses four copies of one track, not four authored layers or gameplay.
The option remains off by default while integration is experimental.
Do not enable the vector path
or switch production banks on the strength of host tests alone.

`VV_MEP_MDCT32=1` separately replaces the 8/16/32-point butterfly stages.
It keeps all sixteen sample pairs and the shared constants in coprocessor
registers, with one VLIW call per channel. The earlier generic-butterfly option
remains independent. `VV_TEST_IVC2_MDCT32_MODEL=ON` builds a host model and a
full-transform comparison against a separate scalar object. All transform sizes
64–8192 pass 512 randomized trials, and all 182 audio fixtures retain exact PCM
under ASan/UBSan. Native initialization also compares the actual vector kernel
against scalar butterflies on wrapping and smaller values. The UI fixture passes
exact hardware PCM and cleanup. A matched four-stream run reduces full-track
decode time from 70.096 to 68.854 seconds (1.77%), with exact PCM and all 1,628
deadlines met. This option stays off by default.

`VV_MEP_FAST_STEREO_RESIDUE=1` specializes even-dimension stereo residue books
to consume channel pairs without a per-value channel counter. Other channel
counts and odd dimensions retain the original path. The host flag is
`VV_FAST_STEREO_RESIDUE=ON`. Its 30,240 boundary cases cover partial vectors,
truncated packets, shifts and fallback paths; all 182 fixture hashes also match
under sanitizers. The combined MDCT32/residue image passes exact native PCM on
both the UI fixture and the full track. Four-stream decode time is 67.396 seconds,
3.85% below the matched control, with all 1,628 deadlines met and verified cleanup.
These are isolated runs of four copies of one track, not gameplay capacity
measurements; no production integration is enabled.

For fault diagnosis, `VV_MEP_TRACE=1` builds a separate image that writes stage
markers to VVNZRunner's SPRAM scratch word. Pair it with a native harness built
using `-DVNZ_PROBE_TRACE=ON`; the ARM monitor logs the current stage even while
an RPC is pending. These diagnostics are not performance builds. A stalled RPC
requires a power cycle: never kill its app and free memory still in use by MeP.
The fixture harness also accepts one to eight decode passes with a retained
setup, for separating setup cost from sustained work after correctness passes.

`VV_MEP_PRIVATE=1` builds a memory-placement experiment, adding
`-private` to the output directory. It keeps code and RPC words public while
opening the arena, input and PCM as one private workspace. The worker closes
that workspace before returning so ARM can observe its output. One traced
stereo fixture passes with exact PCM in 254,983 microseconds, versus 666,104
microseconds for the public-workspace control. The corrected owned-stack scalar build has a warm fixture estimate of
179,690 microseconds per 866,667 microseconds of stereo audio. This experiment
is not the default or a sustained multi-stream service.

`VV_MEP_STACK=1` reserves a separate 64 KiB stack below the arena and records
its high-water mark. The first veneer stalled during shared-memory setup: it
switched stacks before opening a range that included those live stack frames.
The revised wrapper opens disjoint public code/RPC, private stack and workspace
regions on the firmware stack, switches only around decoding, then restores
the firmware stack before closing mappings. Eight consecutive launches pass exact PCM and cleanup, with at most
5,476 bytes of observed stack use. The bridge logs each reset phase and retains
the allocation on an unexpected reset error instead of returning to the user
harness and allowing the memory to be freed.

With `VV_TEST_MEP_ARENA=ON`, `vv_fixture_test fixture.vvp reference.pcm` tests
the hardware fixture parser's one/eight-pass loop using the host arena. Its
reference comes from `vv_packet_test`. Three mono/stereo fixtures pass under
AddressSanitizer after the wrapper split. This does not emulate the MeP stack
veneer or firmware memory helpers.

The [FMOD adapter probe](../../tools/venezia-vorbis/README.md) serves virtual PCM
through public file callbacks. `VV_BOUNDED=1` uses small PCM windows; the older
whole-sample cache remains available as a comparison control. Both still use
extracted compressed fixtures by default. `VV_BANK_READS=1` selects the direct
original-bank reader and retains the same public FMOD file-callback adapter.
