#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/tentacle-mesh-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/TentacleMath.cs \
    src/contenthook/TentacleMesh.cs \
    src/contenthook/tests/tentacle-mesh-test.cs
mono work/host/tentacle-mesh-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
