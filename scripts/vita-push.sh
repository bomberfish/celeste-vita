#!/usr/bin/env bash
# Push an eboot to an installed title, working around a crashed app holding it.
#
# After a GPU fault the app can stay resident even though vitacompanion reports
# "Apps destroyed", and ux0:app/<TITLEID>/ then refuses writes with FTP 550 --
# including new files, so it is the directory that is locked, not just the file.
# It clears on its own shortly after; retrying with backoff is far cheaper than
# rebooting the console.
set -uo pipefail

IP="${1:?usage: vita-push.sh <ip> <self> <titleid>}"
SELF="${2:?}"
TITLE="${3:?}"
CMD=1338
FTP=1337

for attempt in 1 2 3 4 5 6; do
  printf 'destroy\n' | nc -w 4 "$IP" "$CMD" >/dev/null 2>&1 || true
  if curl -fsS -T "$SELF" "ftp://${IP}:${FTP}/ux0:/app/${TITLE}/eboot.bin" >/dev/null 2>&1; then
    echo "pushed on attempt $attempt"
    exit 0
  fi
  # A crash dialog also blocks things; dismiss it and wait a little longer.
  for b in circle cross; do
    printf 'press %s\n'   "$b" | nc -w 3 "$IP" "$CMD" >/dev/null 2>&1 || true
    printf 'wait 120ms\n'      | nc -w 3 "$IP" "$CMD" >/dev/null 2>&1 || true
    printf 'release %s\n' "$b" | nc -w 3 "$IP" "$CMD" >/dev/null 2>&1 || true
  done
  echo "  attempt $attempt refused (app still resident), waiting..."
  sleep $((attempt * 3))
done

echo "error: could not write ux0:app/${TITLE}/eboot.bin after 6 attempts." >&2
echo "  Send 'reboot' to ${IP}:${CMD} and try again." >&2
exit 1
