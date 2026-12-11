#!/usr/bin/env bash
# Recursively copy an installed Vita app directory to the host.
#
#   tools/fetch-vita-app.sh <ip> <TITLEID> <destdir>
#
# WHY THIS EXISTS. psvpfsparser needs the COMPLETE app directory: it parses sce_pfs/files.db
# and then flattens it against the files actually present, and every failure path there
# returns -1 without logging. A partial copy therefore looks like a decryption failure --
# which cost an afternoon of suspecting the klicensee.
#
# vitacompanion's FTP server takes ONE connection at a time, so this is deliberately
# sequential, and it verifies each file's size against the listing rather than trusting
# curl's exit code (a mid-transfer console reboot yields a truncated file and exit 0 on
# some paths).
set -uo pipefail

IP="${1:?usage: fetch-vita-app.sh <ip> <TITLEID> <destdir>}"
TID="${2:?}"
DST="${3:?}"
BASE="ftp://${IP}:1337/ux0:/app/${TID}"

enc() { printf '%s' "$1" | sed 's/ /%20/g'; }

files=0; bytes=0; failed=0

walk() {                                  # $1 = remote subpath ("" for root)
  local sub="$1" line perms links usr grp size mon day tim name
  curl -sS --max-time 40 "${BASE}/$(enc "$sub")" 2>/dev/null | while read -r perms links usr grp size mon day tim name; do
    [ -z "${name:-}" ] && continue
    case "$name" in .|..) continue;; esac
    if [ "${perms:0:1}" = "d" ]; then
      mkdir -p "$DST/$sub$name"
      echo "DIR|$sub$name/"
    else
      echo "FILE|$sub$name|$size"
    fi
  done
}

# Breadth-first so the whole tree is enumerated before any transfer; keeps the single
# connection doing one thing at a time and makes the total known up front.
queue=("")
: > "$DST/.manifest"
mkdir -p "$DST"
while [ ${#queue[@]} -gt 0 ]; do
  cur="${queue[0]}"; queue=("${queue[@]:1}")
  while IFS='|' read -r kind a b; do
    case "$kind" in
      DIR)  queue+=("$a") ;;
      FILE) printf '%s|%s\n' "$a" "$b" >> "$DST/.manifest" ;;
    esac
  done < <(walk "$cur")
done

total=$(wc -l < "$DST/.manifest" | tr -d ' ')
echo "enumerated $total file(s)"

n=0
while IFS='|' read -r path size; do
  n=$((n+1))
  out="$DST/$path"
  mkdir -p "$(dirname "$out")"
  if [ -f "$out" ] && [ "$(stat -f%z "$out")" = "$size" ]; then
    continue                              # already have it, resumable
  fi
  for try in 1 2 3; do
    if curl -fsS --max-time 900 --limit-rate 3M "${BASE}/$(enc "$path")" -o "$out" \
       && [ "$(stat -f%z "$out" 2>/dev/null)" = "$size" ]; then
      files=$((files+1)); bytes=$((bytes+size))
      [ $((n % 10)) -eq 0 ] && echo "  $n/$total  ($((bytes/1048576)) MB)"
      break
    fi
    [ "$try" = 3 ] && { echo "  FAILED $path"; failed=$((failed+1)); }
    sleep 5
  done
done < "$DST/.manifest"

echo "copied $files file(s), $((bytes/1048576)) MB, $failed failure(s)"
