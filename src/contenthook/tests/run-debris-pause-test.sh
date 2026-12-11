#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/debris-pause-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/DebrisPause.cs \
    src/contenthook/tests/debris-pause-test.cs
mono work/host/debris-pause-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
