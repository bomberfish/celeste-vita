#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -nologo -out:work/host/exit-save-test.exe \
    src/contenthook/ExitSave.cs src/contenthook/tests/exit-save-test.cs
mono work/host/exit-save-test.exe
