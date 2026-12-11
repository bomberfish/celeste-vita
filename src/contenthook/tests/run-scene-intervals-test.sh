#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/scene-intervals-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/SceneIntervals.cs \
    src/contenthook/tests/scene-intervals-test.cs
mono work/host/scene-intervals-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
