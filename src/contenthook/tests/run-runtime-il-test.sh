#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/runtime-il-test.exe src/contenthook/RuntimeIL.cs \
    src/contenthook/tests/runtime-il-test.cs
mono work/host/runtime-il-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
