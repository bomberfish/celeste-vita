#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/platform-rounding-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/PlatformRounding.cs \
    src/contenthook/tests/platform-rounding-test.cs
mono work/host/platform-rounding-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
