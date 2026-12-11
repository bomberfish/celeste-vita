#!/usr/bin/env bash
# Swap the device's FMOD banks between the shipping Vorbis originals and the transcoded
# ones in work/stage, and back again.
#
#   scripts/swap-audio-banks.sh <ip> staged     # push work/stage/*.bank to the device
#   scripts/swap-audio-banks.sh <ip> original   # restore from the Steam install
#   scripts/swap-audio-banks.sh <ip> status     # what is on the device right now
#
# WHY A SWAP SCRIPT RATHER THAN JUST PUSHING. The transcoded banks are a CPU experiment
# with two properties worth being able to undo in one command: IMA is 2.1x larger on
# disk, and its block layout has not been confirmed against an FMOD-authored IMA bank, so
# the first listen could reveal noise rather than audio.
#
# The originals are always re-read from the read-only Steam install, never from a copy
# made by this script -- that install is the only authoritative source and this script
# must never write to it.
set -uo pipefail
cd "$(dirname "$0")/.."

IP="${1:?usage: swap-audio-banks.sh <ip> staged|original|status}"
WHAT="${2:?}"
FIX="$HOME/Library/Application Support/Steam/steamapps/common/Celeste/Celeste.app/Contents/Resources/Content/FMOD/Desktop"
DEV="ftp://${IP}:1337/ux0:/data/celeste/Content/FMOD/Desktop"
STAGE="work/stage"

# FSB5 mode -> codec, so `status` reports what is actually on the device rather than what
# someone believes they pushed.
mode_of() {
  python3 - "$1" <<'PY'
import struct, sys
d = open(sys.argv[1], "rb").read()
i = d.find(b"FSB5")
if i < 0:
    print("no-fsb5"); raise SystemExit
m = struct.unpack_from("<I", d, i + 24)[0]
print({7: "IMAADPCM", 11: "MPEG", 13: "AT9", 15: "VORBIS", 16: "FADPCM"}.get(m, "mode%d" % m))
PY
}

# The range fetch starts AT the FSB5 magic, so mode is at a fixed offset with nothing
# to search for.
mode_of_at0() {
  python3 -c '
import struct, sys
d = open(sys.argv[1], "rb").read()
if len(d) < 28 or d[:4] != b"FSB5":
    print("no-fsb5"); raise SystemExit
m = struct.unpack_from("<I", d, 24)[0]
print({7: "IMAADPCM", 11: "MPEG", 13: "AT9", 15: "VORBIS", 16: "FADPCM"}.get(m, "mode%d" % m))
' "$1"
}

urlenc() { printf '%s' "$1" | sed 's/ /%20/g'; }

case "$WHAT" in
status)
  # Only 64 BYTES are fetched per bank, from the offset where its FSB5 header sits.
  #
  # Two earlier attempts were worse: downloading each bank whole meant pulling music.bank's
  # 375 MB to read one field, which blocked the single-connection FTP server for minutes;
  # and a blind 4 KB prefix missed the header entirely, because a Celeste bank carries a
  # ~120 KB metadata preamble before its FSB. The offset is taken from the local Steam
  # original, which is valid because transcoding replaces the FSB and leaves the preamble
  # byte-for-byte alone.
  tmp=$(mktemp -d)
  sizes=$(curl -sS --max-time 30 "$DEV/" 2>/dev/null)
  for b in "Master Bank.bank" ui.bank sfx.bank music.bank dlc_music.bank dlc_sfx.bank; do
    sz=$(printf '%s\n' "$sizes" | awk -v n="$b" '{ f=""; for (i=9; i<=NF; i++) f = f (i>9 ? " " : "") $i; if (f == n) print $5 }')
    fsboff=""
    if [ -f "$FIX/$b" ]; then
      fsboff=$(python3 -c '
import sys
d = open(sys.argv[1], "rb").read(1 << 21)
i = d.find(b"FSB5")
print(i if i >= 0 else "")
' "$FIX/$b")
    fi
    if [ -n "$fsboff" ] \
       && curl -fsS --max-time 60 -r "${fsboff}-$((fsboff + 63))" \
               "$DEV/$(urlenc "$b")" -o "$tmp/x" 2>/dev/null; then
      printf "  %-22s %12s bytes  %s\n" "$b" "${sz:-?}" "$(mode_of_at0 "$tmp/x")"
    else
      printf "  %-22s %s\n" "$b" "(absent)"
    fi
  done
  rm -rf "$tmp"
  ;;
staged)
  n=0
  for f in "$STAGE"/*.bank; do
    [ -f "$f" ] || { echo "nothing staged in $STAGE"; exit 1; }
    b=$(basename "$f")
    printf "  pushing %-22s %s bytes (%s) ... " "$b" "$(stat -f%z "$f")" "$(mode_of "$f")"
    if curl -fsS --max-time 900 -T "$f" "$DEV/$(urlenc "$b")"; then echo "ok"; n=$((n+1))
    else echo "FAILED"; fi
  done
  echo "  pushed $n bank(s); 'status' to verify, 'original' to undo"
  ;;
original)
  n=0
  for f in "$STAGE"/*.bank; do
    [ -f "$f" ] || continue
    b=$(basename "$f")
    [ -f "$FIX/$b" ] || { echo "  no original for $b"; continue; }
    printf "  restoring %-22s %s bytes ... " "$b" "$(stat -f%z "$FIX/$b")"
    if curl -fsS --max-time 900 -T "$FIX/$b" "$DEV/$(urlenc "$b")"; then echo "ok"; n=$((n+1))
    else echo "FAILED"; fi
  done
  echo "  restored $n bank(s) from the Steam install"
  ;;
*)
  echo "unknown action '$WHAT' (staged|original|status)" >&2; exit 2 ;;
esac
