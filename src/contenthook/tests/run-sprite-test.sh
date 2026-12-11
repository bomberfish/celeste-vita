#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
FNA_PATH="${1:?usage: run-sprite-test.sh /path/to/FNA.dll}"
mkdir -p work/sprite-test
cc -O2 -ffp-contract=off -arch x86_64 -arch arm64 -dynamiclib src/monovita/vita_sprite_vertices.c \
  -o work/sprite-test/libsprite_vertices.dylib
mcs -unsafe -out:work/sprite-test/sprite-vertices-test.exe \
  src/contenthook/tests/sprite-vertices-test.cs
MONO_LOG_LEVEL=error DYLD_LIBRARY_PATH="$PWD/work/sprite-test${DYLD_LIBRARY_PATH:+:$DYLD_LIBRARY_PATH}" \
  mono work/sprite-test/sprite-vertices-test.exe "$FNA_PATH"
SPRITE_MONO_PREFIX="${SPRITE_MONO_PREFIX:-/Library/Frameworks/Mono.framework/Versions/Current}"
cc -arch x86_64 -O2 -ffp-contract=off -DCV_SPRITE_VERIFY_HOST \
  -I"$SPRITE_MONO_PREFIX/include/mono-2.0" -Isrc/monovita \
  src/contenthook/tests/sprite-embed-test.c src/monovita/vita_sprite_hook.c \
  src/monovita/vita_sprite_vertices.c -L"$SPRITE_MONO_PREFIX/lib" -lmonosgen-2.0 \
  -o work/sprite-test/sprite-embed-test
work/sprite-test/sprite-embed-test "$FNA_PATH" "$SPRITE_MONO_PREFIX/lib" "$SPRITE_MONO_PREFIX/etc"
