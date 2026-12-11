#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/water-mesh-test.exe src/contenthook/RuntimeIL.cs \
    src/contenthook/WaterMesh.cs src/contenthook/tests/water-mesh-test.cs
mono work/host/water-mesh-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
