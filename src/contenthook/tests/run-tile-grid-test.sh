#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/tile-grid-test
mcs -out:work/tile-grid-test/test.exe \
    src/contenthook/TileGridFast.cs src/contenthook/TileReplay.cs \
    src/contenthook/TileStampScan.cs src/contenthook/tests/tile-grid-test.cs
mono work/tile-grid-test/test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
mcs -r:work/tile-grid-test/test.exe -out:work/tile-grid-test/stamps.exe \
    src/contenthook/tests/tile-stamp-test.cs
mono work/tile-grid-test/stamps.exe "$1" "$2"
mcs -r:work/tile-grid-test/test.exe -out:work/tile-grid-test/memory.exe \
    src/contenthook/tests/tile-replay-memory-test.cs
mono work/tile-grid-test/memory.exe
