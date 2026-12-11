#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
mcs -nologo -out:work/host/particle-test.exe src/contenthook/ParticleFast.cs src/contenthook/tests/particle-test.cs
mono work/host/particle-test.exe "${1:?path to FNA.dll}" "${2:?path to Celeste.exe}"
