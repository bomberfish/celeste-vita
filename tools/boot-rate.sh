#!/usr/bin/env bash
# Boot N times and count clean boots vs code-write-lock stalls, ARCHIVING each stall's log.
#
#   tools/boot-rate.sh <ip> [count]
#
# WHY THE ARCHIVE MATTERS. An earlier version of this loop deleted the log before each boot
# and printed only the matched line, so when boot 13 of 15 stalled, the next boot destroyed
# the thread states and the flush detail before they could be read. The one datum that
# survived -- a 12-byte flush blocked 20.45s -- was the interesting one, and everything
# around it was lost. Stalls are rare enough that losing one costs ~15 minutes.
set -uo pipefail
cd "$(dirname "$0")/.."

IP="${1:?usage: boot-rate.sh <ip> [count]}"
N="${2:-15}"
OUT="work/bootrate/$(date -u +%Y%m%dT%H%M%SZ)"
mkdir -p "$OUT"
clean=0; stalled=0; nover=0

for i in $(seq 1 "$N"); do
  curl -fsS -m 20 -Q "-DELE /ux0:/data/celeste/launcher.log" "ftp://${IP}:1337/" >/dev/null 2>&1
  bash scripts/vita-launch.sh "$IP" CELE00001 >/dev/null 2>&1
  verdict=""
  for _ in $(seq 1 60); do
    sleep 8
    curl -fsS -m 20 "ftp://${IP}:1337/ux0:/data/celeste/launcher.log" -o "$OUT/current.log" 2>/dev/null || continue
    grep -aq "DONE LOADING"            "$OUT/current.log" && { verdict=clean;   break; }
    grep -aq "the bracket holder is in" "$OUT/current.log" && { verdict=stalled; break; }
  done
  case "$verdict" in
    clean)   clean=$((clean+1)); printf 'boot %2d: clean\n' "$i" ;;
    stalled) stalled=$((stalled+1))
             cp "$OUT/current.log" "$OUT/stall-$i.log"
             printf 'boot %2d: STALL (archived %s)\n' "$i" "$OUT/stall-$i.log"
             grep -aE "bracket holder is in|thread 0x|blocked on" "$OUT/current.log" \
               | sed 's/.*runtime: //' | head -6 | sed 's/^/         /' ;;
    *)       nover=$((nover+1)); printf 'boot %2d: no verdict\n' "$i" ;;
  esac
done
rm -f "$OUT/current.log"
printf 'FINAL: %d clean, %d stalled, %d inconclusive of %d -- logs in %s\n' \
  "$clean" "$stalled" "$nover" "$N" "$OUT"
