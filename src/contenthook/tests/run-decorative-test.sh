#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -nologo -out:work/host/decorative-test.exe src/contenthook/DecorativeBudget.cs src/contenthook/tests/decorative-test.cs
mono work/host/decorative-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
