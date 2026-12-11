#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/rider-list-test.exe \
    src/contenthook/RiderList.cs src/contenthook/tests/rider-list-test.cs
mono work/host/rider-list-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
