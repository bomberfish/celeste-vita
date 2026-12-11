#!/usr/bin/env bash
# fetch-mono.sh — pin, fetch and patch the Mono runtime source tree.
#
# We build mono/mono 6.12.0.199 (the last stable tag of the Mono 6.12 series,
# and the last Mono release before the project was folded into dotnet/runtime)
# from source for arm-vita-eabi.
#
# Why 6.12 and not something newer or older:
#   * Celeste is a .NET Framework 4.5 assembly referencing mscorlib 4.0.0.0.
#     Only the "net_4_x" profile of Mono's own BCL implements that surface.
#   * The only prior art for Mono on Vita (VitaMonoLoader) reuses Unity's
#     proprietary mono-vita.suprx: Mono 2.11, .NET 2.0 profile only, needs a
#     Windows host. Useless for Celeste. So we build our own.
#   * 6.12 still ships the classic autotools build, the ARM32 JIT, the
#     interpreter, SGen with cooperative suspend, and a full net_4_x BCL. All
#     four are load-bearing for this port.
#
# The tree lands in ext/mono (gitignored). mono/mono is a ~1.5 GB repo with
# 20 years of history, so we use a treeless, single-tag, depth-1 fetch: that
# pulls roughly 300 MB instead. Blobs are fetched lazily by the checkout, so
# a working tree still costs a normal amount.
#
# Idempotent: re-running re-verifies the pin and re-applies patches from a
# clean checkout of the tag.

set -euo pipefail

MONO_TAG="mono-6.12.0.199"
MONO_URL="https://github.com/mono/mono.git"

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
MONO_DIR="$ROOT/ext/mono"
PATCH_DIR="$ROOT/patches/mono"
STAMP="$MONO_DIR/.celeste-vita-patched"

log() { printf '[fetch-mono] %s\n' "$*" >&2; }
die() { printf '[fetch-mono] error: %s\n' "$*" >&2; exit 1; }

command -v git >/dev/null || die "git not found"

mkdir -p "$ROOT/ext"

if [ ! -d "$MONO_DIR/.git" ]; then
  log "cloning $MONO_URL @ $MONO_TAG into ext/mono (treeless, depth 1)"
  rm -rf "$MONO_DIR"
  # --filter=blob:none keeps history metadata out of the initial pack;
  # --depth 1 + explicit --branch <tag> means we never download the other
  # ~200 branches. --no-tags stops git from enumerating every release tag.
  git clone \
    --filter=blob:none \
    --depth 1 \
    --no-tags \
    --branch "$MONO_TAG" \
    --single-branch \
    "$MONO_URL" "$MONO_DIR"
else
  log "ext/mono already present; verifying pin"
fi

cd "$MONO_DIR"

# Make sure we are actually on the pinned tag even if the tree was reused
# from an older run that pointed somewhere else.
if ! git rev-parse --verify --quiet "refs/tags/$MONO_TAG^{commit}" >/dev/null; then
  log "fetching tag $MONO_TAG"
  git fetch --depth 1 --filter=blob:none origin "refs/tags/$MONO_TAG:refs/tags/$MONO_TAG"
fi

WANT="$(git rev-parse "refs/tags/$MONO_TAG^{commit}")"
HAVE="$(git rev-parse HEAD)"

if [ "$WANT" != "$HAVE" ] || [ ! -f "$STAMP" ]; then
  log "resetting ext/mono to $MONO_TAG ($WANT)"
  # Hard reset + clean so patch application always starts from pristine
  # upstream. Anything you hand-edited in ext/mono is lost here on purpose:
  # ext/mono is a build input, not a place to keep work. Put changes in
  # patches/mono/ instead.
  git checkout --quiet --detach "$WANT"
  git reset --quiet --hard "$WANT"
  git clean -qfdx -e '.celeste-vita-patched'
  rm -f "$STAMP"
fi

# --- submodules --------------------------------------------------------
# We fetch NONE.
#
# An earlier version of this script pulled external/linker, external/corefx,
# external/corert and external/api-snapshot "to be safe". That cost ~900 MB
# (296 MB of working tree plus 601 MB in .git/modules) and bought nothing: all
# four exist for the managed class-library build, and scripts/build-mono.sh
# configures with
#
#     --disable-mcs-build --disable-libraries --disable-btls --disable-llvm
#     --disable-boehm
#
# so the runtime cross-build never reads them. external/bdwgc is likewise
# unnecessary because we use SGen only (Boehm needs signal-based thread
# suspension, which the Vita cannot provide).
#
# Note that configure.ac itself tries to clone every submodule recursively as
# its last action (configure.ac:6820). patches/mono/0004 gates that on
# MONO_SKIP_SUBMODULE_UPDATE, which build-mono.sh sets. Without that patch a
# first configure run pulls llvm-project and boringssl and appears to hang.
#
# The managed BCL is NOT built from this tree; see docs/mono-port.md for where
# it comes from and why MONO_CORLIB_VERSION must match exactly.

# --- patches -----------------------------------------------------------
# Applied with `git apply` against the pristine tag. Because we hard-reset
# above whenever the stamp is missing, this is idempotent: either the tree
# is already patched (stamp present, same tag) and we do nothing, or we
# start clean and apply everything.
# The stamp covers the patch SET as well as the tag. Keying it on the tag
# alone meant that adding or editing a patch left the tree silently unpatched
# -- the script would report "already applied" and skip the new one.
patch_set_id() {
  if command -v shasum >/dev/null 2>&1; then
    cat "$PATCH_DIR"/*.patch 2>/dev/null | shasum -a 256 | cut -c1-16
  elif command -v sha256sum >/dev/null 2>&1; then
    cat "$PATCH_DIR"/*.patch 2>/dev/null | sha256sum | cut -c1-16
  else
    echo "nohash"
  fi
}
WANT_STAMP="$WANT $(patch_set_id)"

if [ -f "$STAMP" ] && [ "$(cat "$STAMP" 2>/dev/null)" = "$WANT_STAMP" ]; then
  log "patches already applied for $WANT (patch set unchanged); nothing to do"
else
  shopt -s nullglob
  patches=("$PATCH_DIR"/*.patch)
  shopt -u nullglob
  if [ ${#patches[@]} -eq 0 ]; then
    log "no patches in patches/mono/"
  else
    for p in "${patches[@]}"; do
      name="$(basename "$p")"
      if git apply --check --reverse "$p" >/dev/null 2>&1; then
        log "patch already applied: $name"
        continue
      fi
      log "applying: $name"
      git apply --whitespace=nowarn "$p" \
        || die "patch failed: $name (tree is at $MONO_TAG; regenerate the patch)"
    done
  fi
  printf '%s\n' "$WANT_STAMP" > "$STAMP"
fi

log "ext/mono ready at $MONO_TAG"
log "next: scripts/build-mono.sh"
