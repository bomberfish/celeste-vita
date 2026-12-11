#!/bin/sh
# Builds and runs the monovita host validation harnesses on the development
# machine (NOT the Vita).
#
# Only the parts of the runtime port that are pure logic are compiled here.
# vita_mmap.c itself cannot be: it needs psp2 headers, a kernel mutex and a real
# allocator. Its interval algebra can, and that is the part worth testing, so it
# lives in vita_span.h by itself.
#
#   spantest   the live-span set: every removal shape, span exhaustion, and an
#              exhaustive plus randomised comparison against a byte-map model
#
# Usage: run-host-test.sh
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
OUT=$(cd "$HERE/../../.." && pwd)/work/host
mkdir -p "$OUT"

CC=${CC:-cc}
# -fsanitize=address catches the failure this code would actually have: an
# off-by-one that writes one span past the end of the array. Left on because the
# harness runs in well under a second either way.
CFLAGS="-std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined"

echo "--- building spantest"
$CC $CFLAGS "$HERE/spantest.c" -o "$OUT/spantest"

echo "--- spantest"
"$OUT/spantest"
