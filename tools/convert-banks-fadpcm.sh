#!/usr/bin/env bash
# Transcode a bank's samples to FADPCM using FMOD's own encoder (libfsbank).
#
#   tools/convert-banks-fadpcm.sh <content-dir> <outdir> <bank.bank>...
#
# FADPCM is FMOD's recommendation for Vita sound effects
# (qa.fmod.com/t/at9-on-psvita/12419: "For PS Vita we recommend you use FADPCM for
# compressed sound effects and AT9 for music streaming"), and FSB5 mode 16 is confirmed
# accepted by this Vita build.
#
# Unlike the IMA path this does NOT hand-roll a codec: fsbank encodes, and only the
# per-sample bytes are transplanted into the original bank's FSB structure so the bank's
# own frame counts, names and length fields survive.
set -uo pipefail
cd "$(dirname "$0")/.."

SRC="${1:?usage: convert-banks-fadpcm.sh <content-dir> <outdir> <bank>...}"
OUT="${2:?}"
shift 2
SETUP="dist/vita/Celeste/Content/FMOD/Desktop/fmod_vorbis_setup.bin"
EXTRACT="work/at9/fsbextract"
ENC="work/fsbank/fsbankenc"
[ -x "$EXTRACT" ] || { echo "error: build $EXTRACT first" >&2; exit 1; }
[ -x "$ENC" ]     || { echo "error: build $ENC (needs the FMOD Engine api)" >&2; exit 1; }
mkdir -p "$OUT"

for bank in "$@"; do
  in="$SRC/$bank"
  [ -f "$in" ] || { echo "skip $bank (not found)"; continue; }

  scratch="work/fadpcm/$(basename "$bank" .bank)"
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

  # Decode every sample to WAV first: fsbank takes them all in one build, and the
  # subsound ORDER is what maps them back onto the bank's samples.
  : > "$scratch/wavs.txt"
  fail=0
  while read -r idx frames; do
    "$EXTRACT" "$scratch/in.fsb" "$SETUP" "$scratch" "$idx" >/dev/null 2>&1
    wav=$(printf '%s/%04d.wav' "$scratch" "$idx")
    [ -f "$wav" ] || { echo "    sample $idx failed to decode"; fail=$((fail+1)); continue; }
    # Pad to FADPCM's block boundary before fsbank sees the input. Otherwise
    # fsbank stretches an unaligned stream to fit, drifting layered music.
    # The bank builder retains the authored length, so this silence is not played.
    padding=$(( (256 - frames % 256) % 256 ))
    t="${wav%.wav}.t.wav"
    if sox "$wav" "$t" trim 0 "${frames}s" pad 0 "${padding}s" 2>/dev/null; then
      mv -f "$t" "$wav"
    else
      echo "    sample $idx failed to trim/pad"
      fail=$((fail+1))
      continue
    fi
    printf '%s\n' "$wav" >> "$scratch/wavs.txt"
  done < "$scratch/list.txt"
  [ "$fail" -eq 0 ] || { echo "  refusing $bank: $fail sample(s) failed to decode"; continue; }

  echo "  encoding $total sample(s) with fsbank as FADPCM..."
  # shellcheck disable=SC2046
  if ! "$ENC" fadpcm 100 "$scratch/enc.fsb" $(cat "$scratch/wavs.txt"); then
    echo "  fsbank failed for $bank"; continue
  fi

  rebuild=(python3 tools/fsb5-build-from-fsb.py "$in" "$scratch/enc.fsb" 16 "$OUT/$bank")
  if [ "$(basename "$bank")" = "music.bank" ]; then
    rebuild+=(--stream-large-music)
  fi
  "${rebuild[@]}" || continue
  if ! python3 tools/verify-bank-codec.py "$OUT/$bank" "$in"; then
    echo "  VERIFICATION FAILED for $bank -- moving it aside"
    mv -f "$OUT/$bank" "$OUT/$bank.rejected"; continue
  fi
  rm -f "$scratch"/*.wav "$scratch/enc.fsb" "$scratch/in.fsb"
done
