#!/bin/sh
# Builds and runs the fmodvita host validation harnesses on the development
# machine (NOT the Vita).
#
# Only the pure-parsing/decoding layers are compiled: bank.c, fsb5.c,
# vorbis_setup.c and util.c. mixer.c, core_api.c and studio_api.c need psp2
# headers and pthreads and are excluded on purpose -- these harnesses prove the
# container work and the Vorbis reconstruction are right, not that the ABI layer
# behaves. See the comment at the top of each .c file.
#
#   audit-disclosure  the NO-OP / DEGRADED inventory, and the check that no
#                     exported entry point fakes success (source-only, no banks)
#   host_bank_test    .bank / STDT / FSB5 parsing against the real banks
#   host_decode_test  real Vorbis decode, needs the FVVS sidecar
#
# Also BUILT here but deliberately NOT run: host_peak_survey, which decodes every
# sample in a bank to measure how hot the audio is authored. It asserts nothing and
# cannot fail -- it is a measurement tool, and decoding a few thousand samples is
# too slow to belong in a test run. This script prints the exact command to invoke
# it, with paths resolved, as its last line -- the binaries land in $OUT, which is
# not the same place the other host harnesses in this project use.
#

# test/audit-symbols.sh is NOT run here: it needs a built libfmodvita.a. Run it
# separately against the archive from your Vita build.
#
# The sidecar is built from the USER'S OWN FMOD library by
# extract_vorbis_setup.py; nothing is redistributed. If that library cannot be
# found the decode test is skipped rather than silently passing.
#
# Usage: run-host-test.sh [<dir containing Master Bank.bank>]
set -e
HERE=$(cd "$(dirname "$0")" && pwd)
SRC="$HERE/.."
OUT=${OUT:-/tmp/fmodvita-hosttest}
CELESTE=${CELESTE:-"$HOME/Library/Application Support/Steam/steamapps/common/Celeste/Celeste.app/Contents/Resources"}
BANKS=${1:-"$CELESTE/Content/FMOD/Desktop"}
FMODLIB=${FMODLIB:-"$CELESTE/everest-lib/lib64-win-x64/fmod64.dll"}
VORBIS_PREFIX=${VORBIS_PREFIX:-/opt/homebrew}

mkdir -p "$OUT"
COMMON="$SRC/src/util.c $SRC/src/fsb5.c $SRC/src/bank.c $SRC/src/vorbis_setup.c"
CFLAGS="-std=c99 -g -O1 -Wall -Wextra -I$SRC/include -I$SRC/src -I$VORBIS_PREFIX/include"
LDFLAGS="-L$VORBIS_PREFIX/lib -lvorbis -logg -lm"

# shellcheck disable=SC2086
cc $CFLAGS $COMMON "$HERE/host_bank_test.c"   -o "$OUT/host_bank_test"   $LDFLAGS
# shellcheck disable=SC2086
cc $CFLAGS $COMMON "$HERE/host_decode_test.c" -o "$OUT/host_decode_test" $LDFLAGS
cc $CFLAGS $COMMON "$HERE/host_peak_survey.c"  -o "$OUT/host_peak_survey"  $LDFLAGS

echo "=== audit-disclosure (honesty inventory + silent-stub check) ==="
python3 "$HERE/audit-disclosure.py"

echo
echo "=== host_bank_test ==="
"$OUT/host_bank_test" "$BANKS"

echo
echo "=== host_decode_test ==="
if [ ! -f "$FMODLIB" ]; then
    echo "SKIPPED: no FMOD library at '$FMODLIB'."
    echo "Set FMODLIB to the user's own fmod64.dll to run the decode test."
    exit 0
fi
python3 "$HERE/extract_vorbis_setup.py" "$FMODLIB" "$OUT/fmod_vorbis_setup.bin"
"$OUT/host_decode_test" "$BANKS" "$OUT/fmod_vorbis_setup.bin"

echo
echo "host_peak_survey was built but not run (it is a measurement, not a test):"
echo "  $OUT/host_peak_survey \"$BANKS\" \"$OUT/fmod_vorbis_setup.bin\" ui.bank sfx.bank"
