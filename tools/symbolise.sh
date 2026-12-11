#!/usr/bin/env bash
# Symbolise an address against the ELF THAT WAS ACTUALLY DEPLOYED.
#
#   tools/symbolise.sh 0x81162F4B [more addrs...]
#
# WHY THIS EXISTS. A captured stall address was symbolised against build/src/launcher/
# celeste-vita after two further rebuilds, and came out as mono_strength_reduction_division
# -- a JIT optimisation pass that never touches code memory, i.e. plainly wrong. The
# addresses are only meaningful against the exact binary that produced them, so deploys
# now archive the ELF to work/deployed/ and this script reads that copy.
set -uo pipefail
cd "$(dirname "$0")/.."
ELF="work/deployed/celeste-vita.elf"
# The Vita relocates the module every boot, so a runtime address must be rebased before
# addr2line sees it. Pass the reference the stall report prints:
#   tools/symbolise.sh --ref 0x811A0000 0x811A6F33
REF_RUNTIME=""
if [ "${1:-}" = "--ref" ]; then REF_RUNTIME="$2"; shift 2; fi
[ -f "$ELF" ] || { echo "no archived ELF at $ELF -- redeploy to create one" >&2; exit 1; }
if [ -f build/src/launcher/celeste-vita ] \
   && [ "$(md5 -q "$ELF")" != "$(md5 -q build/src/launcher/celeste-vita)" ]; then
  echo "note: the build tree has changed since this ELF was deployed."
  echo "      symbolising against the ARCHIVED copy, which is the correct one for"
  echo "      addresses captured from the device."
fi
# STRIP THE THUMB BIT. A return address captured on Thumb has bit 0 set, and addr2line
# given an odd address resolves to the wrong function entirely -- two captured stall sites
# symbolised to mono_strength_reduction_division and load_symfile, both impossible callers,
# purely because of this.
SLIDE=0
if [ -n "$REF_RUNTIME" ]; then
  static=$(/usr/local/vitasdk/bin/arm-vita-eabi-nm "$ELF" \
           | awk '$3=="vita_codeman_begin_write"{print "0x"$1}' | head -1)
  if [ -n "$static" ]; then
    SLIDE=$(( REF_RUNTIME - static ))
    printf 'rebasing by %d (0x%X): reference runtime %s, static %s\n' \
      "$SLIDE" "$SLIDE" "$REF_RUNTIME" "$static"
  else
    echo "could not find vita_codeman_begin_write in $ELF; not rebasing" >&2
  fi
else
  echo "note: no --ref given, so addresses are NOT rebased and will symbolise to the"
  echo "      wrong function -- the module moves every boot. Pass the reference the"
  echo "      stall report prints."
fi
for a in "$@"; do
  masked=$(printf '0x%08X' $(( (a - SLIDE) & ~1 )))
  printf '%s (masked %s) -> ' "$a" "$masked"
  /usr/local/vitasdk/bin/arm-vita-eabi-addr2line -f -C -e "$ELF" "$masked"
done
