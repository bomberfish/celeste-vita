#!/usr/bin/env bash
# Upload a staged Celeste data directory to the Vita over FTP.
#
# Batched deliberately: there are ~1200 files, and one curl invocation per file
# spends more time opening and tearing down FTP connections than transferring.
# Each curl call here uploads many files over a single connection.
set -uo pipefail

IP="${1:?usage: vita-sync-data.sh <ip> <local-dir> [remote-dir]}"
SRC="${2:?}"
DST="${3:-ux0:/data/Celeste}"
BATCH="${BATCH:-40}"

# Celeste ships names with spaces ("Master Bank.bank"), and a raw space in an
# FTP URL truncates the path -- curl reports success on a file it never wrote,
# or fails outright. Encode the characters that matter for a URL path; the local
# path is passed to -T separately and stays literal.
urlenc() {
  local s=$1
  s=${s//\%/%25}
  s=${s// /%20}
  s=${s//\#/%23}
  s=${s//\?/%3F}
  printf '%s' "$s"
}

cd "$SRC" || exit 1
# No mapfile: macOS ships bash 3.2, which does not have it.
files=()
while IFS= read -r line; do files+=("$line"); done < <(find . -type f | sed 's|^\./||' | sort)
total=${#files[@]}
echo "syncing $total files from $SRC to $DST"

# Directories first: --ftp-create-dirs only makes the last component.
dirs=()
while IFS= read -r line; do dirs+=("$line"); done < <(find . -type d | sed 's|^\./||' | grep -v '^$' | sort)
# Uploading an empty .keep is the only way to make a directory here, but it MUST
# be removed afterwards. Celeste enumerates whole content directories and reads
# every file it finds without filtering by extension -- PlaybackData.Load() does
# Directory.GetFiles(Content/Tutorials) and hands each one straight to a
# BinaryReader -- so a leftover zero-byte placeholder is not inert, it throws
# EndOfStreamException and takes LoadContent down with it. That cost a debugging
# session: the exception looks like a corrupted game asset, and the six real .bin
# files were all byte-for-byte correct.
#
# The directory survives the deletion, so this leaves exactly what was wanted:
# an empty directory and nothing in it.
for d in "${dirs[@]}"; do
  enc="$(urlenc "$d")"
  curl -sS -m 20 --ftp-create-dirs -T /dev/null "ftp://${IP}:1337/${DST}/${enc}/.keep" >/dev/null 2>&1 || true
  curl -sS -m 20 -Q "-DELE /${DST}/${enc}/.keep" "ftp://${IP}:1337/" >/dev/null 2>&1 || true
done
echo "created ${#dirs[@]} directories (placeholders removed)"

done_n=0; failed=0
while [ $done_n -lt $total ]; do
  args=(); n=0
  while [ $n -lt "$BATCH" ] && [ $((done_n + n)) -lt $total ]; do
    f="${files[$((done_n + n))]}"
    args+=(-T "$f" "ftp://${IP}:1337/${DST}/$(urlenc "$f")")
    n=$((n + 1))
  done
  if ! curl -fsS -m 900 --ftp-create-dirs "${args[@]}" >/dev/null 2>&1; then
    # Fall back to one at a time so a single bad file does not lose the batch.
    for ((i = 0; i < n; i++)); do
      f="${files[$((done_n + i))]}"
      curl -fsS -m 300 --ftp-create-dirs -T "$f" "ftp://${IP}:1337/${DST}/$(urlenc "$f")" >/dev/null 2>&1 \
        || { echo "FAILED: $f"; failed=$((failed + 1)); }
    done
  fi
  done_n=$((done_n + n))
  echo "progress $done_n/$total (failed $failed)"
done
echo "SYNC DONE $done_n/$total, $failed failed"
