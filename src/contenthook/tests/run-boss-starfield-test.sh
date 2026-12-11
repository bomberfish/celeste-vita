#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/boss-starfield-math-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/BossStarfieldMath.cs \
    src/contenthook/tests/boss-starfield-math-test.cs
mono work/host/boss-starfield-math-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
