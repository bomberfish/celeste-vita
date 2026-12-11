#!/usr/bin/env bash
# Send a key to the running Vita3K window (its keyboard map turns these into
# Vita buttons: x = cross, Return = start, arrows = d-pad).
#
# Refuses unless Vita3K is already frontmost after being asked to come forward,
# so a failed activation types into whatever the user happens to be doing rather
# than into the emulator.
set -uo pipefail
KEY="${1:-x}"

osascript -e 'tell application "System Events" to tell process "Vita3K" to set frontmost to true' >/dev/null 2>&1
sleep 0.6
front=$(osascript -e 'tell application "System Events" to name of first application process whose frontmost is true' 2>/dev/null || true)
if [ "$front" != "Vita3K" ]; then
  echo "not sending '$KEY': frontmost app is '${front:-unknown}', not Vita3K" >&2
  exit 1
fi
# Both forms, because SDL sees them differently: `keystroke` posts a character
# event, `key code` posts a raw keydown/keyup pair, and only the latter reaches a
# game reading the keyboard as a device. Key codes are US-layout virtual codes.
case "$KEY" in
  x) code=7 ;;
  c) code=8 ;;
  z) code=6 ;;
  v) code=9 ;;
  return|enter) code=36 ;;
  up)    code=126 ;;
  down)  code=125 ;;
  left)  code=123 ;;
  right) code=124 ;;
  *) code="" ;;
esac

osascript -e "tell application \"System Events\" to keystroke \"$KEY\"" >/dev/null 2>&1
if [ -n "$code" ]; then
  osascript -e "tell application \"System Events\" to key code $code" >/dev/null 2>&1
fi
echo "sent '$KEY'${code:+ (key code $code)} to Vita3K"
