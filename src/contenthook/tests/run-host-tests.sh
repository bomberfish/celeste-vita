#!/usr/bin/env bash
# Host tests for the content hook's data layer.
#
# The hook replaces Monocle.VirtualTexture::Reload outright, so its .data
# decoder has to agree with the game's byte for byte -- a wrong pixel here is a
# wrong pixel everywhere in the game, and finding that out on a console over FTP
# is not a debugging loop anyone wants. tools/atlasconv/refdecode.py is the
# oracle: an independent transliteration of the same CIL, in a different
# language, so agreement is evidence rather than a restatement.
#
# Pass a directory of Celeste .data files to compare against (defaults to
# CELESTE_DIR's atlases). Without one, only the self-contained checks run.
set -uo pipefail
cd "$(dirname "$0")/../../.."

OUT=work/host
mkdir -p "$OUT"

CSC=""
for c in mcs csc; do command -v "$c" >/dev/null 2>&1 && { CSC="$c"; break; }; done
[ -n "$CSC" ] || { echo "error: no C# compiler (mcs or csc)" >&2; exit 1; }

"$CSC" -nologo -out:"$OUT/decodetest.exe" \
  src/contenthook/tests/decodetest.cs \
  src/contenthook/CvtxImage.cs \
  src/contenthook/CvtxPak.cs \
  src/contenthook/DataImage.cs || exit 1
echo "built $OUT/decodetest.exe"

SAMPLE="${1:-}"
if [ -z "$SAMPLE" ] && [ -n "${CELESTE_DIR:-}" ]; then
  SAMPLE="$CELESTE_DIR/Content/Graphics/Atlases"
fi
if [ -z "$SAMPLE" ] || [ ! -d "$SAMPLE" ]; then
  echo "no atlas directory given; skipping the oracle comparison"
  echo "  (pass one, or set CELESTE_DIR, to compare against refdecode.py)"
  exit 0
fi

# A fixed pseudo-random sample covering both the alpha and no-alpha branches.
# The oracle is deliberately slow, so this is a sample and says so.
WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT
python3 - "$SAMPLE" "$WORK" <<'PY'
import os, random, shutil, struct, sys
src, dst = sys.argv[1], sys.argv[2]
rows = []
for root, _, files in os.walk(src):
    for f in files:
        if not f.endswith(".data"):
            continue
        p = os.path.join(root, f)
        try:
            with open(p, "rb") as fh:
                w, h, a = struct.unpack("<iib", fh.read(9))
        except Exception:
            continue
        if 0 < w <= 2048 and 0 < h <= 2048:
            rows.append((a, p))
withA = [p for a, p in rows if a == 1]
without = [p for a, p in rows if a == 0]
random.seed(7)
pick  = random.sample(withA, min(6, len(withA)))
pick += random.sample(without, min(6, len(without)))
for i, p in enumerate(pick):
    shutil.copy(p, os.path.join(dst, "%02d_%s" % (i, os.path.basename(p))))
print("sampled %d atlases (%d with alpha, %d without)"
      % (len(pick), min(6, len(withA)), min(6, len(without))))
PY

fail=0; n=0
for f in "$WORK"/*.data; do
  [ -e "$f" ] || continue
  n=$((n + 1))
  python3 tools/atlasconv/refdecode.py "$f" "$WORK/ref.bin" >/dev/null 2>&1 || {
    echo "  FAIL oracle could not decode $(basename "$f")"; fail=$((fail + 1)); continue; }
  oracle=$(shasum -a 256 "$WORK/ref.bin" | cut -d' ' -f1 | cut -c1-16)
  mine=$(mono "$OUT/decodetest.exe" "$WORK" 2>/dev/null \
         | grep -F "$(basename "$f")" | grep -oE "sha [0-9a-f]+" | cut -d' ' -f2)
  if [ "$oracle" = "$mine" ]; then
    echo "  ok   $(basename "$f") $oracle"
  else
    echo "  FAIL $(basename "$f"): oracle $oracle, C# ${mine:-<none>}"
    fail=$((fail + 1))
  fi
done

echo "$n compared against the oracle, $fail mismatched"
[ "$fail" -eq 0 ]

# ---------------------------------------------------------------- RLE decoder
#
# The hook also replaces Celeste.RunLengthEncoding.Decode, which every string in
# every map passes through, so it gets the same treatment as the .data decoder:
# compared against the game's own implementation rather than trusted.
echo
echo "== FastRle vs the game's decoder =="
if command -v mcs >/dev/null 2>&1; then
  if mcs -out:work/host/rletest.exe \
        src/contenthook/tests/rletest.cs \
        src/contenthook/FastRle.cs 2>&1; then
    if mono work/host/rletest.exe; then
      :
    else
      echo "  RLE decoder does NOT match the game's output"
      exit 1
    fi
  else
    echo "  could not build the RLE test"
    exit 1
  fi
else
  echo "  (mcs not found; skipped)"
fi
