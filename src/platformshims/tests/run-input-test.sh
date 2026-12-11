#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
cc -Wall -Wextra -Isrc/platformshims/tests/include \
  src/platformshims/tests/scripted-input-test.c -o work/host/scripted-input-test
for scenario in normal relative early-level stop; do
  work/host/scripted-input-test "$scenario"
done
