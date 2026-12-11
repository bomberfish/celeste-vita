# Building the reusable decoder

This source snapshot includes the packet decoder, optional FSB adapter, MeP
build tools and Vita transport. The commands below do not need Celeste sources,
assets or probe programs. Runtime validation remains experimental. Native and
integrated-game full system sleep/wake pass on the development Vita; broader
playthrough coverage remains incomplete.

## Portable libraries

```sh
cmake -S . -B build/host -DVV_BUILD_TESTS=OFF
cmake --build build/host
```

`vnz_vorbis` accepts complete Vorbis packets. `vnz_vorbis_fsb` supplies optional
container parsing and bounded reads through caller callbacks. Neither target
requires FMOD, VitaSDK, game paths or a filesystem implementation. Applications
can also use `add_subdirectory` and link the targets directly. The repository
validation programs require the full development checkout and are disabled by
the command above.

`vnz_vorbis_pcm_cache` is an optional, independent target for reusing decoded
FSB prefixes. Include `vnz_vorbis_pcm_cache.h` and link that target only when the
application needs caching. Its implementation requires C11; the public API uses
C99 types. It needs no decoder, FMOD, Vita SDK or threading library. The caller
provides aligned storage, immutable setup identities and compressed reads through
`vv_fsb_source`. It also serializes cache operations and releases every acquired
entry before resetting or freeing the storage.

Use `vv_pcm_prefix_init_packed` to share a fixed memory budget between differently
sized clips. Cache misses leave decoding to the caller. A successful
`vv_pcm_prefix_acquire_ready` pins an already published prefix without allocating
or evicting; `vv_pcm_prefix_acquire_complete` requires the whole clip. Returned
PCM stays valid until that reference is released. Lookups compare the entire
encoded clip and can perform I/O, so place them appropriately in the application's
audio scheduling. The library does not supply a background producer.

Link the CMake targets so their public definitions reach the consumer. In
particular, `VV_JOB_STREAMS` changes the size of `vv_jobs`; a hand-written
compiler command must use the same value as the library.

The FSB adapter keeps a bounded compressed read cache per stream.
`VV_FSB_READ_BYTES` selects 4096 (default), 16384, 32768 or 65536 bytes.
For storage with high per-read overhead, configure with
`-DVV_FSB_READ_BYTES=65536`; this uses an additional 60 KiB per live stream.
It changes storage read size, independently of the decoded PCM window selected
by `VV_FSB_PCM_BYTES`. The packet decoder and coprocessor image do not change.

## Coprocessor image

Use TeamMolecule mepsdk with the IVC2 compiler patch. This is the selected
32-context packet-planner candidate; packed Huffman lookups are disabled.
Run on Linux with the SDK path and output directory appropriate to your host:

```sh
MEPSDK=/path/to/mep-toolchain \
VV_MEP_IVC2=1 VV_MEP_PCM=1 VV_MEP_MDCT32=1 \
VV_MEP_PRIVATE=1 VV_MEP_STACK=1 VV_MEP_SERVICE=1 \
VV_MEP_STREAMS=32 VV_MEP_BATCH=1 \
VV_MEP_FAST_CODEBOOK=1 VV_MEP_PACKED_CODEBOOK=0 \
VV_MEP_FAST_STEREO_RESIDUE=1 VV_MEP_SHARED_LOOKUPS=1 \
sh mep/build.sh /path/to/mep-output
```

The build validates `decoder.elf` before accepting it. The selected Vita engine
executes at 222 MHz and restores the preceding media clock after each request.
The 32 slots hold decoder contexts. Native tests meet deadlines for sixteen
short streams and four full music streams, but miss them for 32 simultaneous
short streams. The additional slots accommodate overlapping stream lifetimes;
they do not guarantee real-time playback for every combination of sources.

## Vita modules and client

```sh
cmake -S vita -B build/vita \
    -DCMAKE_TOOLCHAIN_FILE=/path/to/vitasdk/share/vita.toolchain.cmake \
    -DVV_VITA_IMAGE=/path/to/mep-output/decoder.elf
cmake --build build/vita --target \
    worker-provider.skprx-self worker-client.suprx-self vnz_vita_client
```

The output contains a resident kernel provider, a user import shim and the
`vnz_vita_client` library. C and C++ applications can include `client.h` and
`modules.h` and link that target directly; the headers declare the C ABI.
Supply module paths to the optional loader; they are
not embedded in the decoder. The provider uses a null logger and performs no
diagnostic file I/O. Its 4 MiB CDRAM reservation should happen before graphics
allocation. Close dependent streams and join callers before closing the client.
The kernel worker retains ownership until its engine is quiescent, including
when the application exits. The provider remains resident after client close.

The packet API and ownership contract are documented in `include/` and
`vita/README.md`. The older experiment results in the README are historical;
the [current validation report](../../docs/audio-venezia-2026-09-28.md) in the
development checkout records acceptance and remaining hardware checks.
