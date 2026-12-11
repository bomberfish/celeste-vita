#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/flag-test.exe src/contenthook/FlagFast.cs src/contenthook/tests/flag-test.cs
mono work/host/flag-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"

FLAG_MONO_PREFIX="${FLAG_MONO_PREFIX:-/Library/Frameworks/Mono.framework/Versions/Current}"
cc -arch x86_64 -O2 -I"$FLAG_MONO_PREFIX/include/mono-2.0" \
  src/contenthook/tests/flag-embed-test.c \
  -L"$FLAG_MONO_PREFIX/lib" -lmonosgen-2.0 -o work/host/flag-embed-test
work/host/flag-embed-test work/host/flag-test.exe \
  "$FLAG_MONO_PREFIX/lib" "$FLAG_MONO_PREFIX/etc"
