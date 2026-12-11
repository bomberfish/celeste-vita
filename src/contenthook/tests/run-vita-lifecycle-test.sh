#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -nologo -out:work/host/vita-lifecycle-test.exe \
    src/contenthook/VitaLifecycle.cs src/contenthook/tests/vita-lifecycle-test.cs
mono work/host/vita-lifecycle-test.exe
