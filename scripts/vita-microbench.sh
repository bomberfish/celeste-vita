#!/usr/bin/env bash
# Run the on-device JIT microbenchmark (microbench.txt) and print its lines.
set -uo pipefail
cd "$(dirname "$0")/.."
IP="${1:?usage: vita-microbench.sh <ip> [out]}"
OUT="${2:-/dev/stdout}"
DIR=ux0:/data/Celeste
: > work/.marker
curl -fsS -T work/.marker "ftp://$IP:1337/$DIR/microbench.txt"
curl -fsS -Q "DELE /$DIR/launcher.log" "ftp://$IP:1337/" >/dev/null 2>&1
bash scripts/vita-launch.sh "$IP" CELE00001 >/dev/null
tmp=$(mktemp)
for i in $(seq 1 60); do
  sleep 4
  curl -s -m 20 "ftp://$IP:1337/$DIR/launcher.log" -o "$tmp" || continue
  grep -qa "microbench managed\|microbench: " "$tmp" && break
  grep -qaE "FATAL|faulting on purpose" "$tmp" && { echo "launch died"; break; }
done
printf 'destroy\n' | nc -w 4 "$IP" 1338 >/dev/null
curl -fsS -Q "DELE /$DIR/microbench.txt" "ftp://$IP:1337/" >/dev/null
grep -a "microbench" "$tmp" | sed 's/^\[celeste-vita\] runtime: //' | tr ';' '\n' > "$OUT"
rm -f "$tmp"
