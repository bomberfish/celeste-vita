#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -Isrc/platformshims/tests/include \
    src/platformshims/tests/vita-lifecycle-test.c -o work/host/vita-lifecycle-test
work/host/vita-lifecycle-test
