#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/lightning-edges-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/LightningEdges.cs \
    src/contenthook/tests/lightning-edges-test.cs
mono work/host/lightning-edges-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
