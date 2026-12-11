#!/usr/bin/env bash
# What frame rate does a configuration actually deliver with vsync ON?
#
# WHY THIS IS SEPARATE FROM THE A/B HARNESS. Every autoperf measurement runs with
# no-vsync.txt, because vsync quantises the frame rate to 60/N and that destroys
# the signal an A/B needs: two arms differing by 4ms of real work can report the
# identical 20 fps, or can differ by 10 fps because one of them crossed a step.
# Removing vsync makes work continuous and comparable.
#
# But 60/N is what the player sees, so the shipping claim has to be measured with
# vsync on rather than inferred from the work figure. The inference is sound --
# work under 33.33ms should land on the 30 fps step -- and the port has already
# had one confident staircase claim turn out to rest on a contaminated control,
# so it gets checked.
#
#   scripts/vita-vsync-check.sh <ip> [cut-spec]
set -uo pipefail
cd "$(dirname "$0")/.."

IP="${1:?usage: vita-vsync-check.sh <ip> [cut-spec]}"
CUTS="${2:-bloom+lighting+displacement+backdrops}"
DIR="ux0:/data/Celeste"
LOG="$DIR/launcher.log"
OUT="work/vsync-check.log"

printf 'destroy\n' | nc -w 6 "$IP" 1338 >/dev/null 2>&1; sleep 2
# Vsync ON means the marker must be GONE, and that is the whole point of the run.
curl -s -Q "-DELE /$DIR/no-vsync.txt" "ftp://${IP}:1337/" >/dev/null 2>&1
curl -s -Q "-DELE /$LOG" "ftp://${IP}:1337/" >/dev/null 2>&1
printf '%s\n' "$CUTS" > work/.vs && curl -sS --max-time 30 -T work/.vs "ftp://${IP}:1337/$DIR/cut-effects.txt" >/dev/null 2>&1

bash scripts/vita-launch.sh "$IP" CELE00001 >/dev/null 2>&1
echo "vsync-check: cuts='$CUTS', vsync ON, up to 660s"

rm -f "$OUT"
deadline=$((SECONDS + 660))
while [ $SECONDS -lt $deadline ]; do
  sleep 25
  if curl -sS --connect-timeout 6 --max-time 45 "ftp://${IP}:1337/$LOG" -o "$OUT.part" 2>/dev/null \
     && [ -s "$OUT.part" ]; then mv -f "$OUT.part" "$OUT"; else rm -f "$OUT.part"; continue; fi
  n=$(python3 tools/autoperf-parse.py "$OUT" --count 2>/dev/null || echo 0)
  [ "$n" -ge 12 ] && break
done

echo
echo "marker absent (vsync on)?  $(grep -ac 'no-vsync.txt present' "$OUT" 2>/dev/null | sed 's/^0$/yes - vsync is ON/;s/^[1-9].*/NO - marker still present, run is invalid/')"
echo "cut applied:               $(grep -a 'cut-effects.txt = ' "$OUT" | head -1 | sed 's/.*= //')"
echo
echo "in-level windows, vsync on:"
python3 - "$OUT" <<'PY'
import re, sys, statistics, collections
s=open(sys.argv[1],'rb').read().decode('utf-8','replace')
if 'DONE LOADING' in s: s=s[s.index('DONE LOADING'):]
fps=[]
for b in re.split(r'GXM: profile ', s)[1:]:
    m=re.match(r'\d+ frames in \d+ms \(([\d.]+) fps\)', b)
    if m and '| LEVEL' in b: fps.append(float(m.group(1)))
if not fps:
    print("  none -- run did not reach a level"); raise SystemExit
print(f"  n={len(fps)}  median={statistics.median(fps):.1f}  min={min(fps):.1f}  max={max(fps):.1f}")
# This used to snap each window to the nearest 60/N step and print that, which
# reported "30fps x21" for a 39.9 fps median -- a classifier that cannot express
# the answer will always agree with whatever it was built to expect. Vsync here is
# a 60 fps ceiling, not a quantiser (the vblank wait is on the display-queue
# thread, three buffers deep), so report the distribution instead.
between = sum(1 for f in fps if 31 < f < 59)
print(f"  {between} of {len(fps)} windows fall BETWEEN the 30 and 60 steps"
      f" -- {'not quantised' if between > len(fps) // 2 else 'possibly quantised'}")
print("  all values: " + ", ".join(f"{f:.1f}" for f in sorted(fps)))
PY
