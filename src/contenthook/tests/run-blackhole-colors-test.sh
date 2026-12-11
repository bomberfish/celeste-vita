#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/blackhole-colors-test.exe \
    src/contenthook/RuntimeIL.cs src/contenthook/BlackholeColors.cs \
    src/contenthook/tests/blackhole-colors-test.cs
mono work/host/blackhole-colors-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
