#!/usr/bin/env bash
# Transcode Celeste's FMOD banks to ATRAC9 in place (into a staging dir).
#
#   tools/convert-banks-at9.sh <install-content-dir> <outdir> <bank.bank>...
#
# WHY IT WORKS SAMPLE BY SAMPLE. Decoding every bank to PCM first would need ~4.4 GB of
# intermediates (measured from the banks' own sample tables). Each sample is instead
# decoded, encoded, and its WAV deleted before moving on, so peak scratch is one sample.
#
# BITRATES, from listening tests (tools/at9-encode.sh produced the candidates):
#   music banks   stereo 192, mono 96   -- 96 is the highest ATRAC9 offers for mono
#   sfx/ui banks  stereo 120, mono 72
# ATRAC9 accepts only a fixed ladder (mono 36/48/60/72/84/96, stereo 72/96/120/144/168/
# 192/256/320), so these are exact members of it, not rounded targets.
set -uo pipefail
cd "$(dirname "$0")/.."

SRC="${1:?usage: convert-banks-at9.sh <content-dir> <outdir> <bank>...}"
OUT="${2:?}"
shift 2
SETUP="dist/vita/Celeste/Content/FMOD/Desktop/fmod_vorbis_setup.bin"
EXTRACT="work/at9/fsbextract"
[ -x "$EXTRACT" ] || { echo "error: build $EXTRACT first" >&2; exit 1; }
[ -f "$SETUP" ]   || { echo "error: no Vorbis setup sidecar at $SETUP" >&2; exit 1; }
mkdir -p "$OUT"

for bank in "$@"; do
  in="$SRC/$bank"
  [ -f "$in" ] || { echo "skip $bank (not found)"; continue; }
  case "$bank" in *music*) MUSIC=1 ;; *) MUSIC=0 ;; esac
  scratch="work/at9/conv/$(echo "$bank" | tr ' ' '_')"
  rm -rf "$scratch"; mkdir -p "$scratch"

  # Slice the FSB out of the bank so the extractor can address it directly.
  python3 - "$in" "$scratch/in.fsb" <<'PY'
import sys,struct
d=open(sys.argv[1],'rb').read(); i=d.find(b'FSB5')
if i<0: raise SystemExit("no FSB5")
n,shs,nts,ds=struct.unpack_from('<IIII',d,i+8)
open(sys.argv[2],'wb').write(d[i:i+60+shs+nts+ds])
print("  %s: %d samples" % (sys.argv[1].split('/')[-1], n))
PY

  # One line per sample: "index duration rate channels".
  # index, frames, rate, channels -- frames is the DECLARED length, which matters:
  # see the trim below.
  "$EXTRACT" "$scratch/in.fsb" "$SETUP" "$scratch" 2>/dev/null \
    | awk 'NR>1 {print $1, $4, $2, $3}' > "$scratch/list.txt"
  total=$(wc -l < "$scratch/list.txt" | tr -d ' ')
  echo "  $bank: $total sample(s), music=$MUSIC"

  done_n=0; fail=0
  while read -r idx frames rate ch; do
    "$EXTRACT" "$scratch/in.fsb" "$SETUP" "$scratch" "$idx" >/dev/null 2>&1
    wav=$(printf '%s/%04d.wav' "$scratch" "$idx")
    [ -f "$wav" ] || { fail=$((fail+1)); continue; }

    # TRIM TO THE DECLARED LENGTH, THEN PAD ONLY IF THE ENCODER DEMANDS IT.
    #
    # Two separate corrections, both discovered by the ui.bank run:
    #
    #  1. libvorbis returns whole packets, so a decode is LONGER than the length the
    #     bank declares -- Master Bank sample 12 declares 9321 frames and decoded to
    #     10304. Encoding the decode verbatim lengthened every sound by up to ~20ms of
    #     decoder tail. Trimming to `frames` restores the authored length.
    #  2. at9tool refuses inputs under 3072 frames ("input file has to be larger than
    #     3072 Samples"), which is 64 of Celeste's 4969 samples. Those get silence
    #     appended purely to satisfy the encoder; fsb5-build-at9.py then writes the
    #     ORIGINAL frame count into the FSB5, so FMOD stops at the real end and the
    #     padding is never audible.
    trimmed="${wav%.wav}.t.wav"
    if [ "$frames" -lt 3072 ]; then
      sox "$wav" "$trimmed" trim 0 "${frames}s" pad 0 "$((3072 - frames + 64))s" 2>/dev/null
    else
      sox "$wav" "$trimmed" trim 0 "${frames}s" 2>/dev/null
    fi
    if [ -f "$trimmed" ]; then mv -f "$trimmed" "$wav"; else fail=$((fail+1)); rm -f "$wav"; continue; fi
    if [ "$ch" = "1ch" ]; then
      br=$([ "$MUSIC" = 1 ] && echo 96 || echo 72)
    else
      br=$([ "$MUSIC" = 1 ] && echo 192 || echo 120)
    fi
    if AT9TOOL="${AT9TOOL:-$HOME/at9-test/tools/at9tool.exe}" \
       bash tools/at9-encode.sh "$wav" "$(printf '%s/%04d.at9' "$scratch" "$idx")" "$br" \
         >/dev/null 2>&1; then
      done_n=$((done_n+1))
    else
      fail=$((fail+1)); echo "    sample $idx ($ch @${br}k) FAILED to encode"
    fi
    rm -f "$wav"                       # keep peak scratch at one sample
    if [ $((done_n % 200)) -eq 0 ] && [ "$done_n" -gt 0 ]; then
      echo "    $done_n/$total encoded"
    fi
  done < "$scratch/list.txt"

  echo "  $bank: encoded $done_n, failed $fail"
  [ "$fail" -eq 0 ] || { echo "  refusing to build $bank with $fail missing sample(s)"; continue; }
  python3 tools/fsb5-build-at9.py "$in" "$scratch" "$OUT/$bank" || continue

  # NO BANK LEAVES HERE UNVERIFIED. FMOD accepted a bank whose menu sounds were silent
  # and reported no error at all -- 0 load failures, 0 ERROR states, banks LOADED -- so
  # "the game started" is not evidence the audio survived. This checks the metadata
  # faults that produce silence, and it is a real check: reintroducing the frame-count
  # regression makes it fail and name the sound.
  if ! python3 tools/verify-bank-audio.py "$OUT/$bank" "$in"; then
    echo "  VERIFICATION FAILED for $bank -- moving it aside rather than shipping it"
    mv -f "$OUT/$bank" "$OUT/$bank.rejected"
    continue
  fi
  rm -f "$scratch"/*.at9 "$scratch/in.fsb"
done
