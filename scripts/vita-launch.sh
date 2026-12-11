#!/usr/bin/env bash
# Launch a title, with the whole preamble that is easy to skip by hand.
#
# Doing this ad hoc kept going wrong in two ways: forgetting "nosleep on", so the
# console suspended between runs and had to be woken by hand, and forgetting to
# dismiss a leftover crash dialog, which swallows "launch" silently while
# vitacompanion still answers "Launched." and the app never starts.
set -uo pipefail

IP="${1:?usage: vita-launch.sh <ip> [titleid] [logs-to-clear...]}"
TITLE="${2:-CELE00001}"
shift 2 2>/dev/null || shift $# 
CMD=1338
FTP=1337

cmd() { printf '%s\n' "$1" | nc -w 3 "$IP" "$CMD" 2>/dev/null; }

cmd "nosleep on"  >/dev/null
cmd "screen on"   >/dev/null

# Clear any crash dialog before launching.
for btn in circle cross; do
  cmd "press $btn"   >/dev/null
  cmd "wait 150ms"   >/dev/null
  cmd "release $btn" >/dev/null
done

cmd "destroy" >/dev/null
sleep 2

for log in "$@"; do
  curl -fsS -m 15 -Q "-DELE /ux0:/data/$log" "ftp://${IP}:${FTP}/" >/dev/null 2>&1 || true
done

cmd "launch $TITLE"
