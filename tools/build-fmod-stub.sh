#!/usr/bin/env bash
# Build a stub for the official libfmodstudio.suprx with RENAMED C symbols.
#
# WHY RENAME. src/fmodvita already defines FMOD_* -- it is the port's own
# reimplementation, and it stays as the fallback. A stub for the real module would
# define the same names and the link would fail on duplicate symbols. But a Vita
# import is resolved BY NID, not by name: the generated assembly is three words (a
# weak flag, the library NID, the function NID) under an arbitrary label. So the
# label can be anything, and prefixing it with fmodreal_ lets both live in one
# binary:
#
#     FMOD_Studio_System_Create           -> src/fmodvita (fallback)
#     fmodreal_FMOD_Studio_System_Create  -> the official module, by NID
#
# Which one Celeste reaches is then a runtime decision in the P/Invoke resolver
# rather than a link-time one, which is what makes the fallback possible at all.
#
# WEAK IMPORTS, deliberately. The weak variant lets the app load when the player has
# not supplied the modules; the symbols are then NULL and the resolver keeps using
# the fallback. A strong import would make the modules mandatory, which contradicts
# the whole design.
#
#   tools/build-fmod-stub.sh <outdir>
set -euo pipefail
cd "$(dirname "$0")/.."

OUT="${1:?usage: build-fmod-stub.sh <outdir>}"
YML="tools/fmod/fmod_studio.yml"
PREFIX="fmodreal_"

command -v vita-libs-gen >/dev/null || { echo "vita-libs-gen not found" >&2; exit 1; }
[ -f "$YML" ] || { echo "$YML missing; run tools/gen-fmod-nids.py" >&2; exit 1; }

# The library name that vita-libs-gen will embed in every generated filename.
LIBNAME="$(awk '/^    libraries:/{f=1;next} f&&/^      [A-Za-z]/{gsub(/[ :]/,"");print;exit}' "$YML")"
[ -n "$LIBNAME" ] || { echo "could not read the library name from $YML" >&2; exit 1; }
echo "library: $LIBNAME"

WORK="$OUT/work"
rm -rf "$WORK"; mkdir -p "$WORK"
vita-libs-gen "$YML" "$WORK" >/dev/null

# Rename the exported label in every generated stub. The NID words are untouched,
# so the import still resolves to the same function in the module.
shopt -s nullglob
count=0
for s in "$WORK"/*.S; do
  base="$(basename "$s" .S)"
  # vita-libs-gen names each file <module>_<library>_<function>.S, so strip the
  # longest leading match up to and including the library name. Derived from the
  # YAML rather than hardcoded: the library was renamed once already (fmodstudio ->
  # libfmodstudio) and a stale literal here silently renamed nothing, which is
  # indistinguishable from success until the link fails on duplicate symbols.
  sym="${base##*_${LIBNAME}_}"
  if [ "$sym" = "$base" ]; then
    echo "unexpected stub filename '$base' (expected *_${LIBNAME}_*)" >&2
    exit 1
  fi
  # POSIX character classes, not \s. BSD/macOS sed does not implement \s, so the
  # .global and .type patterns silently matched nothing while the label pattern --
  # which needs no whitespace class -- worked. The result assembled and archived
  # cleanly but left fmodreal_* as a LOCAL symbol and an undefined reference to the
  # unprefixed name, so every weak extern in the dispatch table resolved to NULL and
  # the log read "0 of 478 imports bound". Verified below rather than assumed.
  sed -i.bak \
    -e "s/^\([[:space:]]*\.global[[:space:]]\{1,\}\)${sym}\$/\1${PREFIX}${sym}/" \
    -e "s/^\([[:space:]]*\.type[[:space:]]\{1,\}\)${sym},/\1${PREFIX}${sym},/" \
    -e "s/^${sym}:/${PREFIX}${sym}:/" \
    "$s"
  rm -f "$s.bak"
  count=$((count + 1))
done

# Assemble weak (module optional) and build one archive.
mkdir -p "$OUT"
objs=()
for s in "$WORK"/*.S; do
  o="${s%.S}.o"
  arm-vita-eabi-gcc -c -DGEN_WEAK_EXPORTS=1 -o "$o" "$s"
  objs+=("$o")
done
rm -f "$OUT/libfmodreal_stub.a"
arm-vita-eabi-ar rcs "$OUT/libfmodreal_stub.a" "${objs[@]}"

# Verify what was actually produced. The point of the rename is that the dispatch
# table can take the address of each stub from another translation unit, which needs
# the symbol to be GLOBAL -- a local symbol links fine and silently yields NULL.
nm="$(arm-vita-eabi-nm "$OUT/libfmodreal_stub.a")"
glob=$(printf '%s\n' "$nm" | awk '$2=="T" && $3 ~ /^'"${PREFIX}"'/' | wc -l | tr -d ' ')
loc=$(printf '%s\n'  "$nm" | awk '$2=="t" && $3 ~ /^'"${PREFIX}"'/' | wc -l | tr -d ' ')
undef=$(printf '%s\n' "$nm" | awk '$1=="U" && $2 ~ /^FMOD_/' | wc -l | tr -d ' ')
fail=0
[ "$glob" -eq "$count" ] || { echo "expected $count global ${PREFIX}* symbols, got $glob" >&2; fail=1; }
[ "$loc"  -eq 0 ]        || { echo "$loc ${PREFIX}* symbols are LOCAL; the rename did not take" >&2; fail=1; }
[ "$undef" -eq 0 ]       || { echo "$undef undefined unprefixed FMOD_* refs leaked from the stubs" >&2; fail=1; }
[ "$fail" -eq 0 ] || exit 1

echo "built $OUT/libfmodreal_stub.a ($count symbols, prefix '${PREFIX}', weak imports;" \
     "$glob global, 0 local, 0 stray FMOD_* refs)"
