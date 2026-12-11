#!/bin/sh
# Checks what libfmodvita.a actually exports, against what Celeste.exe imports.
#
# Two things this pins down that a source read cannot:
#
#  1. The archive exports more than the FMOD ABI.  Every internal helper that
#     crosses a translation unit (util.c -> everyone, fsb5.c -> bank.c,
#     mixer.c -> studio_api.c) has to have external linkage, so it appears in the
#     archive's symbol table.  That is namespace-collision surface at the final
#     link, and the mitigation is that every one of them carries an `fv_` or
#     `fsb5_` prefix.  This script FAILS if any unprefixed non-FMOD symbol
#     appears, which is the thing that would actually be dangerous.
#
#  2. Every FMOD name Celeste.exe imports is exported.  Read straight out of the
#     user's own binary, so it cannot go stale against a doc table.
#
# Usage: audit-symbols.sh <path to libfmodvita.a> [<path to Celeste.exe>]
set -e
AR=$1
[ -n "$AR" ] || { echo "usage: audit-symbols.sh <libfmodvita.a> [Celeste.exe]"; exit 2; }
[ -f "$AR" ] || { echo "no archive at '$AR'"; exit 2; }
NM=${NM:-${VITASDK:-/usr/local/vitasdk}/bin/arm-vita-eabi-nm}
command -v "$NM" >/dev/null 2>&1 || NM=nm
EXE=${2:-"$HOME/Library/Application Support/Steam/steamapps/common/Celeste/Celeste.app/Contents/Resources/Celeste.exe"}
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
fail=0

"$NM" --defined-only "$AR" 2>/dev/null | awk '$2=="T"{print $3}' | sort -u > "$T/exported"
total=$(wc -l < "$T/exported" | tr -d ' ')
grep '^FMOD_Studio_' "$T/exported" > "$T/studio" || true
grep '^FMOD_' "$T/exported" | grep -v '^FMOD_Studio_' > "$T/core" || true
grep '^FMODVita_' "$T/exported" > "$T/ext" || true
grep -v '^FMOD' "$T/exported" > "$T/internal" || true

echo "archive: $AR ($(wc -c < "$AR" | tr -d ' ') bytes)"
echo "  exported T symbols total : $total"
echo "  FMOD_Studio_*            : $(wc -l < "$T/studio" | tr -d ' ')"
echo "  core FMOD_* (non-Studio) : $(wc -l < "$T/core" | tr -d ' ')"
echo "  FMODVita_* extensions    : $(wc -l < "$T/ext" | tr -d ' ')"
echo "  internal helpers         : $(wc -l < "$T/internal" | tr -d ' ')"

# --- 1. every internal helper must be namespaced ---
grep -vE '^(fv_|fsb5_)' "$T/internal" > "$T/unprefixed" || true
if [ -s "$T/unprefixed" ]; then
    echo "  FAIL: internal symbols with no fv_/fsb5_ prefix (collision surface):"
    sed 's/^/    /' "$T/unprefixed"
    fail=1
else
    echo "  ok: all internal helpers carry an fv_ / fsb5_ prefix"
fi

# --- 2. every FMOD name the game imports must be exported ---
if [ -f "$EXE" ]; then
    strings -a "$EXE" | grep -oE '^FMOD_(Studio_)?[A-Za-z0-9_]+$' | sort -u > "$T/wanted"
    # FMOD_SDL_Register is deliberately absent: it belongs to FMOD's own SDL
    # output plugin, which this port replaces with sceAudioOut (docs 3).
    grep -v '^FMOD_SDL_Register$' "$T/wanted" > "$T/wanted2"
    comm -23 "$T/wanted2" "$T/exported" > "$T/missing"
    n=$(wc -l < "$T/wanted2" | tr -d ' ')
    if [ -s "$T/missing" ]; then
        echo "  FAIL: $(wc -l < "$T/missing" | tr -d ' ') of $n FMOD names imported by Celeste.exe are NOT exported:"
        sed 's/^/    /' "$T/missing"
        fail=1
    else
        echo "  ok: all $n FMOD names referenced by Celeste.exe are exported"
        echo "      (FMOD_SDL_Register excluded on purpose -- see docs 3)"
    fi
else
    echo "  SKIPPED the Celeste.exe cross-check: no binary at '$EXE'"
fi

[ "$fail" = 0 ] && echo "all symbol checks passed" || echo "SYMBOL CHECKS FAILED"
exit $fail
