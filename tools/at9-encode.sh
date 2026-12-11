#!/usr/bin/env bash
# Encode 16-bit PCM WAV to ATRAC9 with Sony's at9tool, on whatever host you are on.
#
# WHY A WRAPPER. at9tool.exe is a 32-bit Windows binary and the only ATRAC9 encoder that
# exists -- ffmpeg and LibAtrac9 are decode-only. So every non-Windows host needs Wine,
# and the invocation differs enough between Wine flavours to be worth solving once:
#
#   Windows          run it directly, no translation layer
#   Linux/macOS      `wine` on PATH
#   macOS + CrossOver  needs --bottle and --cx-app, and --cx-app resolves relative to the
#                      bottle's drive_c, so the argument must be a WINDOWS path. Wine maps
#                      Z: to /, hence Z:\Users\...
#
# Set AT9TOOL to the .exe, or drop it in tools/at9/. Override WINE to force a specific
# binary. CX_BOTTLE picks the CrossOver bottle (default: the first that exists).
#
#   tools/at9-encode.sh <in.wav> <out.at9> <bitrate-kbps> [extra at9tool args...]
set -euo pipefail
cd "$(dirname "$0")/.."

IN="${1:?usage: at9-encode.sh <in.wav> <out.at9> <bitrate-kbps> [args...]}"
OUT="${2:?}"
BR="${3:?}"
shift 3

AT9TOOL="${AT9TOOL:-}"
if [ -z "$AT9TOOL" ]; then
  for c in tools/at9/at9tool.exe "$HOME/at9-test/tools/at9tool.exe"; do
    [ -f "$c" ] && { AT9TOOL="$c"; break; }
  done
fi
[ -n "$AT9TOOL" ] && [ -f "$AT9TOOL" ] || {
  echo "error: at9tool.exe not found. Put it in tools/at9/ or set AT9TOOL." >&2
  echo "  It ships with Sony's SDK; there is no open ATRAC9 encoder." >&2
  exit 1; }
AT9TOOL="$(cd "$(dirname "$AT9TOOL")" && pwd)/$(basename "$AT9TOOL")"

# winpath: absolute POSIX path -> the Z: drive Wine maps / onto.
winpath() { printf 'Z:%s' "$(printf '%s' "$1" | sed 's|/|\\|g')"; }
abspath() { case "$1" in /*) printf '%s' "$1" ;; *) printf '%s/%s' "$PWD" "$1" ;; esac; }

RUNNER=()
case "$(uname -s)" in
  MINGW*|MSYS*|CYGWIN*|Windows_NT)
    RUNNER=("$AT9TOOL")                       # native; no path translation at all
    ;;
  Darwin|Linux)
    if [ -n "${WINE:-}" ]; then
      WINEBIN="$WINE"
    elif command -v wine >/dev/null 2>&1; then
      WINEBIN="$(command -v wine)"
    elif command -v wine64 >/dev/null 2>&1; then
      WINEBIN="$(command -v wine64)"
    else
      WINEBIN=""
    fi
    CX="/Applications/CrossOver.app/Contents/SharedSupport/CrossOver/bin/wine"
    if [ -n "$WINEBIN" ]; then
      RUNNER=("$WINEBIN" "$AT9TOOL")
    elif [ -x "$CX" ]; then
      # CrossOver: pick a bottle that exists. The 'default' bottle is commonly a
      # dangling symlink to a bottle that was removed, which fails confusingly, so
      # prefer a real directory over the name 'default'.
      BOTTLE="${CX_BOTTLE:-}"
      if [ -z "$BOTTLE" ]; then
        for b in "$HOME/Library/Application Support/CrossOver/Bottles"/*; do
          [ -d "$b/drive_c" ] || continue
          BOTTLE="$(basename "$b")"
          [ "$BOTTLE" != "default" ] && break
        done
      fi
      [ -n "$BOTTLE" ] || { echo "error: CrossOver found but no usable bottle; set CX_BOTTLE" >&2; exit 1; }
      RUNNER=("$CX" --bottle "$BOTTLE" --cx-app "$(winpath "$AT9TOOL")")
    else
      echo "error: no Wine found. Install wine, or CrossOver, or set WINE=/path/to/wine." >&2
      exit 1
    fi
    ;;
  *)
    echo "error: unsupported host $(uname -s)" >&2; exit 1 ;;
esac

IN_ABS="$(abspath "$IN")"; OUT_ABS="$(abspath "$OUT")"
mkdir -p "$(dirname "$OUT_ABS")"

# at9tool requires 16-bit PCM. Say so rather than letting it fail obscurely.
if command -v sox >/dev/null 2>&1; then
  bits="$(sox --i -b "$IN_ABS" 2>/dev/null || echo 0)"
  [ "$bits" = "16" ] || { echo "error: $IN is ${bits}-bit; at9tool needs 16-bit PCM" >&2; exit 1; }
fi

if [ "${#RUNNER[@]}" -eq 1 ]; then
  # Native Windows: pass through untranslated.
  "${RUNNER[0]}" -e -br "$BR" "$@" "$IN_ABS" "$OUT_ABS"
else
  "${RUNNER[@]}" -e -br "$BR" "$@" "$(winpath "$IN_ABS")" "$(winpath "$OUT_ABS")"
fi
