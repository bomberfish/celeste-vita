#!/usr/bin/env bash
# Transcode a bank's samples to IMA ADPCM and rebuild the FSB5 as mode 7.
#
#   tools/convert-banks-ima.sh <content-dir> <outdir> <bank.bank>...
#
# IMA is the right codec for short sfx: sample-accurate (no MP3-style encoder priming to
# delay an attack), fixed 4.5 bits/sample, and decoded with two table lookups and an add.
# It is also simple enough to encode ON the Vita, which is what the on-device tier needs.
set -uo pipefail
cd "$(dirname "$0")/.."

SRC="${1:?usage: convert-banks-ima.sh <content-dir> <outdir> <bank>...}"
OUT="${2:?}"
shift 2
SETUP="dist/vita/Celeste/Content/FMOD/Desktop/fmod_vorbis_setup.bin"
EXTRACT="work/at9/fsbextract"
IMAENC="work/ima/imaenc"
[ -x "$EXTRACT" ] || { echo "error: build $EXTRACT first" >&2; exit 1; }
[ -x "$IMAENC" ]  || cc -O2 -o "$IMAENC" tools/imaenc.c || exit 1
mkdir -p "$OUT"

for bank in "$@"; do
  in="$SRC/$bank"
  [ -f "$in" ] || { echo "skip $bank (not found)"; continue; }

  scratch="work/ima/$(basename "$bank" .bank)"
  rm -rf "$scratch"; mkdir -p "$scratch"

  python3 - "$in" "$scratch/in.fsb" <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read()
i = d.find(b"FSB5")
n, shs, nts, ds = struct.unpack_from("<IIII", d, i + 8)
open(sys.argv[2], "wb").write(d[i:i + 60 + shs + nts + ds])
print("  %s: %d samples" % (sys.argv[1].split("/")[-1], n))
PY

  "$EXTRACT" "$scratch/in.fsb" "$SETUP" "$scratch" 2>/dev/null \
    | awk 'NR>1 {print $1, $4}' > "$scratch/list.txt"
  total=$(wc -l < "$scratch/list.txt" | tr -d ' ')
  echo "  $bank: $total sample(s)"

  done_n=0; fail=0
  while read -r idx frames; do
    "$EXTRACT" "$scratch/in.fsb" "$SETUP" "$scratch" "$idx" >/dev/null 2>&1
    wav=$(printf '%s/%04d.wav' "$scratch" "$idx")
    [ -f "$wav" ] || { fail=$((fail+1)); continue; }
    # Trim to the declared length; a libvorbis decode overruns by up to a packet.
    t="${wav%.wav}.t.wav"
    if sox "$wav" "$t" trim 0 "${frames}s" 2>/dev/null; then mv -f "$t" "$wav"; fi
    if "$IMAENC" "$wav" "$(printf '%s/%04d.ima' "$scratch" "$idx")" >/dev/null 2>&1; then
      done_n=$((done_n+1))
    else
      fail=$((fail+1)); echo "    sample $idx FAILED to encode"
    fi
    rm -f "$wav"
    if [ $((done_n % 400)) -eq 0 ] && [ "$done_n" -gt 0 ]; then
      echo "    $done_n/$total encoded"
    fi
  done < "$scratch/list.txt"

  echo "  $bank: encoded $done_n, failed $fail"
  [ "$fail" -eq 0 ] || { echo "  refusing to build $bank with $fail failure(s)"; continue; }
  python3 tools/fsb5-build-ima.py "$in" "$scratch" "$OUT/$bank" || continue
  # Gate on verification: checks the IMA block arithmetic AND the enclosing chunk sizes.
  # The container half exists because a builder once patched only RIFF/LIST and left the
  # `SND ` chunk short, which killed the game with ERR_FILE_BAD while the FSB itself was
  # perfectly valid.
  if ! python3 tools/verify-bank-codec.py "$OUT/$bank" "$in"; then
    echo "  VERIFICATION FAILED for $bank -- moving it aside rather than shipping it"
    mv -f "$OUT/$bank" "$OUT/$bank.rejected"
    continue
  fi
  rm -f "$scratch"/*.ima "$scratch/in.fsb"
done
