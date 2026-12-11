#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
fna="${1:?usage: run-sprite-draw-test.sh path/to/FNA.dll}"
mkdir -p work/sprite-draw-test
mcs -out:work/sprite-draw-test/test.exe src/contenthook/SpriteFastPath.cs src/contenthook/tests/sprite-draw-test.cs
mono work/sprite-draw-test/test.exe "$fna"
