#!/usr/bin/env bash
# Transcode a Celeste FMOD bank's samples to MP3 and rebuild the FSB5 as mode 11.
#
#   tools/convert-banks-mpeg.sh <content-dir> <outdir> <bank.bank>...
#
# Sample-at-a-time, like the ATRAC9 path was: decoding every bank to PCM first would need
# ~4.4 GB of intermediates, so each sample is decoded, encoded, and its WAV deleted before
# the next.
#
# WHY THIS REPLACED THE ATRAC9 SCRIPT. mode 13 returns ERR_UNSUPPORTED from this Vita
# FMOD build; mode 11 returns OK. Measured, not assumed -- see
# src/monovita/vita_fmod_at9probe.c.
#
# BITRATES. MP3 has no fixed ladder, so these are plain choices at the same rough quality
# points the ATRAC9 listening test landed on:
#   music  stereo 192k, mono 96k
#   sfx/ui stereo 128k, mono 80k
# LAME is given -h (high quality) and joint stereo; --resample is never used, so a
# sample's original rate is preserved and the FSB5 header stays truthful.
set -uo pipefail
cd "$(dirname "$0")/.."

SRC="${1:?usage: convert-banks-mpeg.sh <content-dir> <outdir> <bank>...}"
OUT="${2:?}"
shift 2
SETUP="dist/vita/Celeste/Content/FMOD/Desktop/fmod_vorbis_setup.bin"
EXTRACT="work/at9/fsbextract"
[ -x "$EXTRACT" ] || { echo "error: build $EXTRACT first" >&2; exit 1; }
[ -f "$SETUP" ]   || { echo "error: no Vorbis setup sidecar at $SETUP" >&2; exit 1; }
command -v lame >/dev/null || { echo "error: lame not on PATH" >&2; exit 1; }
mkdir -p "$OUT"

for bank in "$@"; do
  in="$SRC/$bank"
  [ -f "$in" ] || { echo "skip $bank (not found)"; continue; }
  case "$bank" in *music*) MUSIC=1 ;; *) MUSIC=0 ;; esac

  scratch="work/mpeg/$(basename "$bank" .bank)"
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
    | awk 'NR>1 {print $1, $4, $2, $3}' > "$scratch/list.txt"
  total=$(wc -l < "$scratch/list.txt" | tr -d ' ')
  echo "  $bank: $total sample(s), music=$MUSIC"

  done_n=0; fail=0
  while read -r idx frames rate ch; do
    "$EXTRACT" "$scratch/in.fsb" "$SETUP" "$scratch" "$idx" >/dev/null 2>&1
    wav=$(printf '%s/%04d.wav' "$scratch" "$idx")
    [ -f "$wav" ] || { fail=$((fail+1)); continue; }

    # Trim to the declared length: libvorbis returns whole packets, so a decode runs
    # LONGER than the bank declares and the surplus is decoder tail, not audio.
    trimmed="${wav%.wav}.t.wav"
    if sox "$wav" "$trimmed" trim 0 "${frames}s" 2>/dev/null; then
      mv -f "$trimmed" "$wav"
    else
      fail=$((fail+1)); rm -f "$wav"; continue
    fi

    if [ "$ch" = "1ch" ]; then
      br=$([ "$MUSIC" = 1 ] && echo 96 || echo 80)
    else
      br=$([ "$MUSIC" = 1 ] && echo 192 || echo 128)
    fi
    if lame --quiet -h -b "$br" "$wav" "$(printf '%s/%04d.mp3' "$scratch" "$idx")" \
         2>/dev/null; then
      done_n=$((done_n+1))
    else
      fail=$((fail+1)); echo "    sample $idx ($ch @${br}k) FAILED to encode"
    fi
    rm -f "$wav"
    if [ $((done_n % 200)) -eq 0 ] && [ "$done_n" -gt 0 ]; then
      echo "    $done_n/$total encoded"
    fi
  done < "$scratch/list.txt"

  echo "  $bank: encoded $done_n, failed $fail"
  [ "$fail" -eq 0 ] || { echo "  refusing to build $bank with $fail failure(s)"; continue; }

  python3 tools/fsb5-build-mpeg.py "$in" "$scratch" "$OUT/$bank" || continue
  if ! python3 tools/verify-bank-codec.py "$OUT/$bank" "$in"; then
    echo "  VERIFICATION FAILED for $bank -- moving it aside rather than shipping it"
    mv -f "$OUT/$bank" "$OUT/$bank.rejected"
    continue
  fi
  rm -f "$scratch"/*.mp3 "$scratch/in.fsb"
done
