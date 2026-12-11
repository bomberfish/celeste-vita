#!/usr/bin/env bash
# Grab a rendered frame off the device and report whether it looks like an image.
#
# WHY THIS EXISTS. The A/B harness measures frame rate and nothing else, so a
# change that renders faster and *wrong* scores as a win. That is a real risk for
# anything touching memory layout: rt-tiled.txt reinterprets how render-target
# bytes are arranged, and reading them back with the wrong layout produces a
# scrambled image rather than an error. Frame rate cannot tell the difference.
#
# The driver already writes frame.bmp when capture.txt says "now" (it polls every
# 30 frames and removes the trigger). This drives that and summarises the result:
# a scrambled frame shows up as extreme row-to-row difference, because tiling
# errors move 32-pixel blocks around.
#
#   scripts/vita-capture-frame.sh <ip> [label]
set -uo pipefail
cd "$(dirname "$0")/.."

IP="${1:?usage: vita-capture-frame.sh <ip> [label]}"
LABEL="${2:-frame}"
DIR="ux0:/data/Celeste"
OUT="work/capture-${LABEL}.bmp"

mkdir -p work
curl -s -Q "-DELE /$DIR/frame.bmp" "ftp://${IP}:1337/" >/dev/null 2>&1
printf 'now\n' > work/.cap
curl -sS --max-time 30 -T work/.cap "ftp://${IP}:1337/$DIR/capture.txt" >/dev/null 2>&1 \
  || { echo "could not request a capture"; exit 1; }

echo "requested; waiting for frame.bmp"
for i in $(seq 1 20); do
  sleep 6
  if curl -sS --connect-timeout 6 --max-time 60 "ftp://${IP}:1337/$DIR/frame.bmp" \
          -o "$OUT.part" 2>/dev/null && python3 tools/check-capture-complete.py "$OUT.part"; then
    mv -f "$OUT.part" "$OUT"; break
  fi
  rm -f "$OUT.part"
done
[ -s "$OUT" ] || { echo "no frame captured"; exit 1; }
echo "captured $OUT ($(wc -c < "$OUT") bytes)"

python3 - "$OUT" <<'PY'
import struct, sys, statistics
d = open(sys.argv[1], 'rb').read()
if d[:2] != b'BM':
    print("  not a BMP; cannot judge"); raise SystemExit
off, = struct.unpack_from('<I', d, 10)
w, h = struct.unpack_from('<ii', d, 18)
bpp, = struct.unpack_from('<H', d, 28)
print(f"  {w}x{abs(h)} {bpp}bpp")
if bpp != 32:
    print("  not 32bpp; skipping the layout check"); raise SystemExit
stride = w * 4
rows = []
for y in range(0, abs(h), max(1, abs(h) // 60)):
    base = off + y * stride
    px = d[base:base + stride]
    if len(px) < stride: break
    rows.append(sum(px[0::4]) / max(1, w))   # mean blue per sampled row
if len(rows) < 8:
    print("  too few rows read"); raise SystemExit
uniq = len({round(v) for v in rows})
diffs = [abs(rows[i] - rows[i-1]) for i in range(1, len(rows))]
print(f"  sampled {len(rows)} rows: {uniq} distinct means, "
      f"mean row-to-row delta {statistics.mean(diffs):.1f}")
# A real Celeste frame varies smoothly down the screen. A blank frame has one
# value everywhere; a tiling error makes neighbouring rows wildly different
# because they come from different 32-pixel blocks.
if uniq <= 2:
    print("  VERDICT: essentially uniform -- blank or single-colour frame")
elif statistics.mean(diffs) > 60:
    print("  VERDICT: violent row-to-row variation -- suspect a layout/tiling error")
else:
    print("  VERDICT: looks like a plausible image")
PY
