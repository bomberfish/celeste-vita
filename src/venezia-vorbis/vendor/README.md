Source dependencies, with their original licenses retained:

- Tremor: https://gitlab.xiph.org/xiph/tremor.git,
  commit `820fb3237ea81af44c9cc468c8b4e20128e3e5ad`.
  Packet decoder only; excludes vorbisfile and examples.
- libogg: https://github.com/xiph/ogg.git, v1.3.5,
  commit `e1774cd77f471443541596e09078e78fdc342e4f`.
  Bit reader and public headers only.

Local changes:

- `tremor/info.c` gives the Vorbis signature and tag separator named constant
  objects so MeP's far-data addressing can reach them above 16 MiB.
- `tremor/block.c` factors the four overlap-add loops into one helper. The
  default helper keeps the original scalar arithmetic; `VV_ENABLE_IVC2_OVERLAP`
  selects the separate experimental kernel in `mep/overlap_ivc2.c`.
- `VV_ENABLE_SHARED_LOOKUPS` retains mode lookup tables in `codec_setup_info`.
  Mapping 0, both floor backends and all residue backends read these tables
  without modifying them during synthesis. The wrapper builds them before
  sharing a setup and retains the setup until its last decoder is destroyed.
  `info.c` frees the tables before their referenced setup metadata. Each DSP
  still owns its PCM, overlap state and packet scratch. This option defaults off.
- `tremor/mapping0.c` has optional stage markers through `vv_trace.h`. They
  compile out unless `VV_ENABLE_TRACE` is enabled for a hardware diagnostic.
  Its unused global debug sequence counter was removed after ThreadSanitizer
  found a race during independent packet synthesis; it never affected PCM.
- `tremor/window.c` can call the experimental `mep/window_ivc2.c` kernel with
  `VV_ENABLE_IVC2_WINDOW`. The default remains the original scalar arithmetic;
  the host model checks alignment and exact high-product rounding.
- `tremor/mdct.c` has independent opt-in generic and 32-point SIMD butterfly
  paths. The latter adds a native arithmetic self-check; scalar defaults remain.
- `tremor/codebook.c` has optional bounded first-table bit reads and an
  even-dimension stereo residue loop. Other layouts retain the original path.
- `ogg/include/ogg/config_types.h` supplies C99 fixed-width types without a
  configure step. On MeP, the 32-bit types use `int`/`unsigned int` to match
  Tremor's internal pointer types; MeP's SDK otherwise chooses `long`.

The wrapper, MeP runtime, build files and tests live outside these vendor trees.
The build uses `-fwrapv` for Tremor's intentional two's-complement additions.

No game audio or FMOD codebooks are included.
