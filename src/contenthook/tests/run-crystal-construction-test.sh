#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
fna="${1:?path to FNA.dll}"
game="${2:?path to Celeste.exe}"
mkdir -p work/host
mcs -out:work/host/crystal-construction-test.exe -r:"$fna" -r:"$game" \
    src/contenthook/RuntimeIL.cs src/contenthook/RuntimeShape.cs \
    src/contenthook/CrystalBorders.cs src/contenthook/CrystalFillers.cs \
    src/contenthook/tests/crystal-construction-test.cs
MONO_PATH="$(cd "$(dirname "$game")" && pwd):$(cd "$(dirname "$fna")" && pwd)" \
    mono work/host/crystal-construction-test.exe
