#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/../../.."
mkdir -p work/host
clang -O1 -g -Wall -Wextra -Werror -pthread -fno-fast-math -ffp-contract=off \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    src/platformshims/tests/vita-pathfinder-test.c -o work/host/vita-pathfinder-test
work/host/vita-pathfinder-test
