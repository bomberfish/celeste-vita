#!/usr/bin/env bash
# Launch, wait until the log contains a pattern (or a failure), print matches, close.
#   vita-boot-probe.sh <ip> <grep-pattern> [timeout-s]
# FTP stays sequential: one log poll at a time.
set -uo pipefail
cd "$(dirname "$0")/.."
IP="$1"; PAT="$2"; LIMIT="${3:-120}"
DIR=ux0:/data/Celeste
curl -fsS -Q "DELE /$DIR/launcher.log" "ftp://$IP:1337/" >/dev/null 2>&1
bash scripts/vita-launch.sh "$IP" CELE00001 >/dev/null
tmp=$(mktemp); end=$((SECONDS + LIMIT))
while [ $SECONDS -lt $end ]; do
  sleep 5
  curl -s -m 20 "ftp://$IP:1337/$DIR/launcher.log" -o "$tmp" || continue
  grep -qaE "$PAT|FATAL|faulting on purpose" "$tmp" && break
done
printf 'destroy\n' | nc -w 4 "$IP" 1338 >/dev/null
grep -aE "$PAT|FATAL|faulting on purpose" "$tmp" | sed 's/^\[celeste-vita\] runtime: //'
rm -f "$tmp"
