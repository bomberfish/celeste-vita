#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/update-lists-test.exe \
    src/contenthook/UpdateLists.cs src/contenthook/tests/update-lists-test.cs
mono work/host/update-lists-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
