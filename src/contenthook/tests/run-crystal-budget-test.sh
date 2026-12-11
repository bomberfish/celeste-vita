#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -out:work/host/crystal-budget-test.exe src/contenthook/RuntimeIL.cs \
    src/contenthook/CrystalDebrisBudget.cs src/contenthook/tests/crystal-budget-test.cs
mono work/host/crystal-budget-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
