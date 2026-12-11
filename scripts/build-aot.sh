#!/usr/bin/env bash
# Build LLVM AOT images of the player's own game assemblies and install them.
#
#   scripts/build-aot.sh <vita-ip> [--no-install] [--hooked <file>] [--corlib]
#
# --corlib also precompiles the BCL's mscorlib (generic collections, string and
# math helpers the game calls constantly). It comes from this repo's BCL, not the
# game, and is matched to the runtime by GUID like the others.
#
# The Vita runtime JIT-compiles everything by default. With an image present in
# ux0:data/Celeste/aot/, src/monovita/vita_aot_loader.c links it into executable
# memory at startup and Mono uses its precompiled LLVM code instead -- several
# times faster than the ARM32 JIT on Celeste's float/struct-heavy code (see
# docs/llvm-aot.md). Mono checks the assembly GUID, so an image built from a
# different Celeste.exe is ignored rather than run.
#
# The images are built here, from the copies of Celeste.exe and FNA.dll already
# on the console, so nothing derived from the game is ever part of the VPK.
#
# Methods the port detours at runtime are left to the JIT and never inlined into
# AOT code (--hooked, default src/contenthook/aot-hooked.txt; regenerate it from a
# launcher.log with grep 'aot-hooked:' when hooks change).
#
# CelesteVitaContent (the port's hook assembly) is compiled too; its image only
# matches the exact DLL it was built from, so deploy dist/managed's copy with it.
#
# Requires scripts/build-mono-cross.sh to have produced the cross compiler.
set -euo pipefail
cd "$(dirname "$0")/.."
ROOT=$PWD
IP="${1:?usage: build-aot.sh <vita-ip> [--no-install] [--hooked file]}"
shift
INSTALL=1
INSTALL_ONLY=0
SHIP=0
ASSEMBLIES="FNA Celeste CelesteVitaFast CelesteVitaContent mscorlib System.Core"
LLVM_MODE=1
FETCH=1
INLINE=""
CENSUS="$ROOT/src/contenthook/jit-census.txt"   # BCL methods the game JIT-compiled (jit-census.txt on the device)
OUT="$ROOT/work/aot"
HOOKED="$ROOT/src/contenthook/aot-hooked.txt"
while [ $# -gt 0 ]; do
  case "$1" in
    --no-install) INSTALL=0; shift ;;
    --install-only) INSTALL_ONLY=1; FETCH=0; shift ;;   # upload an --out set built earlier
    --ship) SHIP=1; shift ;;   # also stage the no-game-code images into dist/aot for the VPK
    --corlib) ASSEMBLIES="$ASSEMBLIES mscorlib"; shift ;;
    --only) ASSEMBLIES="$2"; shift 2 ;;
    --no-llvm) LLVM_MODE=0; shift ;;   # Mono's own AOT backend, for isolating LLVM issues
    --local) FETCH=0; shift ;;          # reuse game assemblies fetched by an earlier run
    --census) CENSUS="$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"; shift 2 ;;
                                        # jit-census.log from the device: BCL assemblies
                                        # are compiled for the listed methods only
    --inline) INLINE="$2"; shift 2 ;;   # IL-size inline limit (default 20); lets small
                                        # cross-assembly methods (FNA Vector2, mscorlib
                                        # collections) inline into the game's AOT code
    --out) OUT="$(mkdir -p "$2" && cd "$2" && pwd)"; shift 2 ;;
    --hooked) HOOKED="$(cd "$(dirname "$2")" && pwd)/$(basename "$2")"; shift 2 ;;
    *) echo "unknown option $1" >&2; exit 2 ;;
  esac
done
CROSS="$ROOT/work/llvm-aot/cross/mono/mini/mono-sgen"
LLVM="$ROOT/work/llvm-aot/llvm-usr/bin/"
DATA="ux0:/data/Celeste"
[ -x "$CROSS" ] || { echo "missing cross compiler: run scripts/build-mono-cross.sh" >&2; exit 1; }
[ -f "$HOOKED" ] || { echo "missing hooked-method list $HOOKED" >&2; exit 1; }
mkdir -p "$OUT/in" "$OUT/obj"

if [ "$INSTALL_ONLY" = 0 ]; then
if [ "$FETCH" = 1 ]; then
  for f in Celeste.exe FNA.dll; do
    curl -fsS --connect-timeout 6 --max-time 120 "ftp://$IP:1337/$DATA/$f" -o "$OUT/in/$f"
  done
else
  [ -f "$OUT/in/Celeste.exe" ] || cp "$ROOT/work/aot/in/Celeste.exe" "$ROOT/work/aot/in/FNA.dll" "$OUT/in/"
fi
cp dist/managed/Steamworks.NET.dll "$OUT/in/"

# The port's compiled hooks (src/fasthook) name private game and FNA members, so
# they are compiled against publicized copies of exactly these assemblies; the
# copies are only read by the C# compiler (tools/publicize). Installed beside
# the images; enabled on the device by compiled-hooks.txt.
if [[ " $ASSEMBLIES " == *" CelesteVitaFast "* ]]; then
  PUB="$OUT/obj/publicized"; mkdir -p "$PUB"
  [ -f tools/publicize/publicize.exe ] || mcs -nologo -r:"$(ls /Library/Frameworks/Mono.framework/Versions/Current/lib/mono/gac/Mono.Cecil/0.11*/Mono.Cecil.dll | head -1)" -out:tools/publicize/publicize.exe tools/publicize/Publicize.cs
  mono tools/publicize/publicize.exe "$OUT/in/FNA.dll" "$PUB/FNA.dll"
  mono tools/publicize/publicize.exe "$OUT/in/Celeste.exe" "$PUB/Celeste.exe"
  # Also the port's own mscorlib (Mono's), for List<T> internals in tight loops.
  mono tools/publicize/publicize.exe dist/bcl/mscorlib.dll "$PUB/mscorlib.dll"
  mcs -target:library -nologo -unsafe -optimize+ -nostdlib -r:"$PUB/mscorlib.dll" -r:dist/bcl/System.dll \
    -r:"$PUB/FNA.dll" -r:"$PUB/Celeste.exe" -r:dist/managed/CelesteVitaContent.dll \
    -out:"$OUT/in/CelesteVitaFast.dll" src/fasthook/*.cs
  cp "$OUT/in/CelesteVitaFast.dll" "$OUT/CelesteVitaFast.dll"
fi

export MONO_PATH="$ROOT/dist/bcl:$OUT/in:$ROOT/dist/managed"
[ -z "$INLINE" ] || export MONO_INLINELIMIT="$INLINE"
for asm in $ASSEMBLIES; do
  file="$OUT/in/$asm.dll"; [ -f "$file" ] || file="$OUT/in/$asm.exe"
  [ -f "$file" ] || file="$ROOT/dist/bcl/$asm.dll"
  [ -f "$file" ] || file="$ROOT/dist/managed/$asm.dll"
  echo "== $asm"
  if [ "$LLVM_MODE" = 1 ]; then
    opts="llvm,llvm-path=$LLVM,llvm-outfile=$asm-llvm.s,"
  else
    opts=""
  fi
  case "$asm" in
    mscorlib|System|System.Core) [ -z "$CENSUS" ] || opts="${opts}vita-only=$CENSUS," ;;
    # Shippable: calls into the game, never embeds its code.
    CelesteVitaFast) opts="${opts}vita-no-inline-from=Celeste," ;;
  esac
  rm -f "$OUT/obj/$asm-llvm.s"
  ( cd "$OUT/obj" && "$CROSS" --aot=${opts}static,asmonly,mtriple=armv7-linux-gnueabihf,vita-hooked="$HOOKED",outfile="$asm.s" "$file" \
      > "$asm.log" 2>&1 ) || { tail -20 "$OUT/obj/$asm.log"; exit 1; }
  grep -E "vita-hooked: [0-9]|Compiled:" "$OUT/obj/$asm.log"
  arm-vita-eabi-as -mfpu=neon -mfloat-abi=hard -o "$OUT/obj/$asm-mono.o" "$OUT/obj/$asm.s"
  if [ "$LLVM_MODE" = 1 ]; then
    arm-vita-eabi-as -mfpu=neon -mfloat-abi=hard -o "$OUT/obj/$asm-llvm.o" "$OUT/obj/$asm-llvm.s"
    arm-vita-eabi-ld -r -o "$OUT/obj/$asm-full.o" "$OUT/obj/$asm-mono.o" "$OUT/obj/$asm-llvm.o" 2>/dev/null
  else
    arm-vita-eabi-ld -r -o "$OUT/obj/$asm-full.o" "$OUT/obj/$asm-mono.o" 2>/dev/null
  fi
  arm-vita-eabi-strip --strip-debug --strip-unneeded -o "$OUT/$asm.o" "$OUT/obj/$asm-full.o"
  ls -l "$OUT/$asm.o" | awk '{print "   image", $5, "bytes"}'
done
fi

if [ "$SHIP" = 1 ]; then
  # Only images with no game code: the port's hook assembly (built from
  # dist/managed's DLL) and the compiled hooks (references to the game, never its
  # code: vita-no-inline-from=Celeste). The game/FNA/BCL images stay PC-built.
  mkdir -p dist/aot
  for f in CelesteVitaContent.o CelesteVitaFast.o CelesteVitaFast.dll; do
    [ -f "$OUT/$f" ] && cp "$OUT/$f" dist/aot/ && echo "staged dist/aot/$f"
  done
fi

if [ "$INSTALL" = 1 ]; then
  curl -fsS --connect-timeout 6 -Q "MKD /$DATA/aot" "ftp://$IP:1337/" >/dev/null 2>&1 || true
  # Only the images built in this run stay installed.
  for old in $(curl -fsS --connect-timeout 6 --list-only "ftp://$IP:1337/$DATA/aot/" | tr -d '\r'); do
    curl -fsS --connect-timeout 6 -Q "DELE /$DATA/aot/$old" "ftp://$IP:1337/" >/dev/null
  done
  files=""
  for asm in $ASSEMBLIES; do files="$files $asm.o"; done
  [ ! -f "$OUT/CelesteVitaFast.dll" ] || [[ " $ASSEMBLIES " != *" CelesteVitaFast "* ]] || files="$files CelesteVitaFast.dll"
  for f in $files; do
    curl -fsS --connect-timeout 6 --max-time 300 -T "$OUT/$f" "ftp://$IP:1337/$DATA/aot/$f"
    curl -fsS --connect-timeout 6 --max-time 300 "ftp://$IP:1337/$DATA/aot/$f" -o "$OUT/readback.o"
    cmp "$OUT/$f" "$OUT/readback.o" && echo "installed $DATA/aot/$f"
  done
  rm -f "$OUT/readback.o"
fi
