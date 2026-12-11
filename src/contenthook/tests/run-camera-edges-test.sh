#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/camera-edges-test.exe \
    src/contenthook/CameraEdges.cs src/contenthook/tests/camera-edges-test.cs
mono work/host/camera-edges-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
