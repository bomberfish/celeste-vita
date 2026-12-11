#!/usr/bin/env bash
# One-shot build: dependencies, host-side shader tests, then the Vita targets.
set -euo pipefail
cd "$(dirname "$0")/.."

: "${VITASDK:?VITASDK is not set}"

./scripts/fetch-deps.sh

echo "--- managed stubs ---"
./scripts/build-managed.sh

echo "--- mono BCL ---"
# Not fatal: the graphics smoke test does not need a BCL, and the runtime is
# not finished yet.
./scripts/stage-bcl.py || echo "(BCL staging skipped)"

echo "--- host runtime tests ---"
./src/monovita/tests/run-host-test.sh

echo "--- host shader tests ---"
./src/fna3d_gxm/tests/build-host-tests.sh
./work/host/cgtest_synth
# The real corpus is only available if a Celeste install was found; skip quietly.
CELESTE_EFFECTS="${CELESTE_DIR:-}/Content/Effects"
if [ -d "$CELESTE_EFFECTS" ]; then
  ./work/host/cgtest -q "$CELESTE_EFFECTS"/*.xnb
else
  echo "(set CELESTE_DIR to also run the translator over the real shader corpus)"
fi

echo "--- vita build ---"
cmake -B build -DCMAKE_TOOLCHAIN_FILE="$VITASDK/share/vita.toolchain.cmake" -G Ninja
cmake --build build

echo "--- packaging smoke test ---"
cmake --build build --target celeste-vita-smoketest.vpk-vpk
echo
echo "built: build/src/smoketest/celeste-vita-smoketest.vpk"
