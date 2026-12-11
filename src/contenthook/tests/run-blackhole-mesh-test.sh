#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/blackhole-mesh-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/BlackholeMesh.cs \
    src/contenthook/tests/blackhole-mesh-test.cs
mono work/host/blackhole-mesh-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
