#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/render-lists-test.exe \
    src/contenthook/UpdateLists.cs src/contenthook/tests/render-lists-test.cs
mono work/host/render-lists-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
mcs -out:work/host/clutter-wave-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/ClutterWave.cs \
    src/contenthook/tests/clutter-wave-test.cs
mono work/host/clutter-wave-test.exe "$1" "$2"
mcs -out:work/host/clutter-cull-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/ClutterCull.cs \
    src/contenthook/tests/clutter-cull-test.cs
mono work/host/clutter-cull-test.exe "$1" "$2"
