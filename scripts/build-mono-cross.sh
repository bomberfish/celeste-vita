#!/usr/bin/env bash
# Build the Mono AOT cross compiler: runs on this Mac, emits ARMv7 hard-float
# code for the Vita runtime built by build-mono.sh, through Mono's LLVM 6 fork.
#
# Prerequisites (one-off, see docs/llvm-aot.md):
#   work/llvm-aot/llvm-usr          Mono's LLVM, built from ext/mono/external/llvm-project
#   work/llvm-aot/arm-vita-eabi.h   struct offsets from offsets-tool.py (armv7-vita-eabihf),
#                                   checked against the Vita GCC by work/llvm-aot/check-offsets.sh
#
# The target triple is arm-linux-gnueabihf because configure already knows it as an
# ARM cross target emitting ELF; TARGET_VITA and the hard-float FPU are forced, and the
# struct layouts come from the offsets file, not from any Linux assumption.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
SRC=$ROOT/ext/mono
OUT=$ROOT/work/llvm-aot/cross
LLVM=$ROOT/work/llvm-aot/llvm-usr
OFFSETS=$ROOT/work/llvm-aot/arm-vita-eabi.h
mkdir -p "$OUT"
cd "$OUT"
if [ ! -f config.status ]; then
  arm_fpu=VFP_HARD \
  CC=clang CXX=clang++ \
  CPPFLAGS="-DTARGET_VITA=1" \
  CFLAGS="-O2 -g -Wno-error=implicit-function-declaration -Wno-int-conversion -Wno-incompatible-function-pointer-types -Wno-deprecated-non-prototype" \
  CXXFLAGS="-O2 -g -std=c++14" \
  "$SRC/configure" \
    --host=aarch64-apple-darwin20 --target=arm-linux-gnueabihf \
    --with-cross-offsets="$OFFSETS" \
    --enable-llvm --with-llvm="$LLVM" \
    --enable-cooperative-suspend \
    --disable-boehm --disable-btls --disable-iconv --disable-libraries --disable-mcs-build \
    --disable-nls --enable-dtrace=no --disable-crash-reporting \
    --enable-minimal=com,remoting \
    --with-sgen=yes --disable-shared --enable-static \
    > configure.log 2>&1 || { tail -30 configure.log; exit 1; }
fi
make -j"$(sysctl -n hw.ncpu)" -C mono > make.log 2>&1 || { grep -nE "error:|Error [0-9]" make.log | head -30; exit 1; }
ls -la mono/mini/mono-sgen
