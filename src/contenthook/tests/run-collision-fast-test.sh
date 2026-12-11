#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/collision-fast-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/CollisionFast.cs \
    src/contenthook/tests/collision-fast-test.cs
mono work/host/collision-fast-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
