#!/usr/bin/env bash
# Fetch and pin third-party sources. Idempotent.
set -euo pipefail
cd "$(dirname "$0")/.."
EXT=ext

# Pinned to the exact FNA3D commit that FNA 21.03.05 -- the build Celeste
# 1.4.0.0 ships -- was released against, plus its MojoShader submodule commit.
FNA3D_COMMIT=dba98a71514cc30f3c19dc19fc0a479be7c90d52
MOJOSHADER_COMMIT=c9037d90fa2f59b6be65d1391ca11d345356bad1
FNA_TAG=21.03.05

mkdir -p "$EXT"

fetch_at() { # <dir> <url> <commit-or-tag>
  local dir=$1 url=$2 rev=$3
  if [ ! -d "$dir/.git" ]; then
    git clone --filter=blob:none --no-checkout "$url" "$dir"
  fi
  git -C "$dir" fetch --depth 1 origin "$rev" 2>/dev/null || git -C "$dir" fetch --tags origin
  git -C "$dir" checkout -q "$rev"
}

fetch_at "$EXT/FNA3D" https://github.com/FNA-XNA/FNA3D.git "$FNA3D_COMMIT"
# FNA3D's .gitmodules still uses the dead git:// protocol, so clone by hand.
fetch_at "$EXT/FNA3D/MojoShader" https://github.com/FNA-XNA/MojoShader.git "$MOJOSHADER_COMMIT"
# FNA itself is reference-only (we never ship it; the user's copy is used).
fetch_at "$EXT/FNA" https://github.com/FNA-XNA/FNA.git "$FNA_TAG"

python3 scripts/patch-ext.py
echo "deps ready: FNA3D@${FNA3D_COMMIT:0:8} MojoShader@${MOJOSHADER_COMMIT:0:8} FNA@$FNA_TAG"
