#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
fna="${1:?path to FNA.dll}"
game="${2:?path to Celeste.exe}"
mkdir -p work/host
mcs -out:work/host/static-clouds-test.exe -r:"$fna" -r:"$game" \
    src/contenthook/RuntimeIL.cs src/contenthook/RuntimeShape.cs \
    src/contenthook/CrystalBorders.cs src/contenthook/StaticClouds.cs \
    src/contenthook/tests/static-clouds-test.cs
MONO_PATH="$(dirname "$game"):$(dirname "$fna")" mono work/host/static-clouds-test.exe
