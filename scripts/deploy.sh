#!/usr/bin/env bash
# Push a freshly built eboot straight onto the Vita, no VPK reinstall.
#
# Installing a VPK just unpacks it to ux0:app/<TITLEID>/, so once a title is
# installed the whole iteration loop is "overwrite eboot.bin". param.sfo only
# needs to change if the title id, name or version changes -- and if you do
# change those, reinstall the VPK once and then come back to this.
#
#   scripts/deploy.sh                    # build + push over USB
#   scripts/deploy.sh --ftp 192.168.1.42 # build + push over Wi-Fi (VitaShell FTP)
#   scripts/deploy.sh --log              # just read back the on-device log
#   scripts/deploy.sh --launcher         # deploy the real game eboot AND managed DLLs
#   scripts/deploy.sh --no-managed       # skip the managed half (eboot only)
#
# The app must not be running: the Vita holds eboot.bin open while it executes.
set -euo pipefail
cd "$(dirname "$0")/.."

TITLE_ID="CELE00001"
SELF="build/src/smoketest/smoketest.self"
# The unstripped ELF the .self is made from; check-velf-gap.py reads this, not the
# .self. Kept beside SELF because it is NOT build/src/$TARGET/$TARGET -- the launcher
# target is called celeste-vita but lives in src/launcher, and deriving the path from
# the target name silently pointed the check at a file that does not exist.
ELF="build/src/smoketest/smoketest"
TARGET="smoketest"
ELF_DIR="build/src/smoketest"
LOG_NAME="celeste-vita-smoketest.log"
LOG_SUBDIR=""            # smoketest logs at the root of ux0:data
FTP_HOST=""
FTP_PORT="1337"
DO_BUILD=1
LOG_ONLY=0
DO_MANAGED=1

while [ $# -gt 0 ]; do
  case "$1" in
    --ftp)      FTP_HOST="${2:?--ftp needs a host or host:port}"; shift 2 ;;
    --log)      LOG_ONLY=1; DO_BUILD=0; shift ;;
    --no-build) DO_BUILD=0; shift ;;
    --no-managed) DO_MANAGED=0; shift ;;
    --launcher) # One title id holds whichever eboot was pushed last, on both the
                # device and the emulator: the smoketest and the launcher are two
                # builds of the same installed app, not two installed apps. This
                # said CELE00001 for a while, which is installed nowhere, so every
                # push silently went to a directory that does not exist.
                TITLE_ID="CELE00001"
                SELF="build/src/launcher/celeste-vita.self"
                ELF="build/src/launcher/celeste-vita"
                TARGET="celeste-vita"
                ELF_DIR="build/src/launcher"
                LOG_NAME="launcher.log"
                LOG_SUBDIR="Celeste/"
                shift ;;
    -h|--help)  sed -n '2,16p' "$0"; exit 0 ;;
    *)          echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

case "$FTP_HOST" in
  *:*) FTP_PORT="${FTP_HOST##*:}"; FTP_HOST="${FTP_HOST%%:*}" ;;
esac

# --- locate the Vita over USB -------------------------------------------
# Identified by the medium rather than by volume label, which is usually
# "Untitled" but is whatever the card was formatted as.
find_card() {
  local vol name
  for vol in /Volumes/*; do
    [ -d "$vol/app" ] && [ -d "$vol/data" ] || continue
    name=$(diskutil info "$vol" 2>/dev/null | awk -F': *' '/Device \/ Media Name/ {print $2}')
    case "$name" in *"PS Vita"*) printf '%s\n' "$vol"; return 0 ;; esac
  done
  return 1
}

if [ -n "$FTP_HOST" ]; then
  # VitaShell's FTP server exposes the device roots as top-level directories.
  REMOTE_APP="ftp://${FTP_HOST}:${FTP_PORT}/ux0:/app/${TITLE_ID}"
  # The launcher writes its log beside the game data, not at the root of ux0:data
  # (see LAUNCHER_LOG in src/launcher/main.c). This script pointed at the root for
  # a while, so --log reported "no log on device yet" for runs that had in fact
  # written 80 KB, and several runs were read as "produced no output at all".
  REMOTE_LOG="ftp://${FTP_HOST}:${FTP_PORT}/ux0:/data/${LOG_SUBDIR}${LOG_NAME}"
  echo "target: ${FTP_HOST}:${FTP_PORT} (VitaShell FTP)"
else
  CARD=$(find_card) || {
    echo "error: no PS Vita memory card mounted, and no --ftp host given." >&2
    echo "  USB:  VitaShell -> press SELECT to enable USB mass storage" >&2
    echo "  Wi-Fi: VitaShell -> SELECT again for FTP, then pass --ftp <ip>" >&2
    exit 1
  }
  echo "target: $CARD (USB)"
  APP_DIR="$CARD/app/$TITLE_ID"
  LOG_PATH="$CARD/data/${LOG_SUBDIR}$LOG_NAME"
fi

# --- read back the log --------------------------------------------------
show_log() {
  echo "--- ux0:data/$LOG_NAME ---"
  if [ -n "$FTP_HOST" ]; then
    curl -fsS "$REMOTE_LOG" || echo "(no log on device yet)"
  else
    cat "$LOG_PATH" 2>/dev/null || echo "(no log on device yet)"
  fi
}

if [ "$LOG_ONLY" = 1 ]; then
  show_log
  exit 0
fi

# --- build --------------------------------------------------------------
if [ "$DO_BUILD" = 1 ]; then
  : "${VITASDK:?VITASDK is not set}"
  cmake --build build --target "$TARGET" >/dev/null
  # The .self is produced by a separate custom target.
  cmake --build build --target "${TARGET}.self-self" >/dev/null
  if [ "$TARGET" = "celeste-vita" ]; then
    cmake --build build --target celeste-prepare.self-self >/dev/null
  fi
  # Distinguish the two failures. Reporting a missing file as "not enough slack"
  # sent an earlier debugging session after the wrong thing entirely.
  if [ ! -f "$ELF" ]; then
    echo "error: $ELF not built (cannot check SCE metadata slack)" >&2
    exit 1
  fi
  ./scripts/check-velf-gap.py "$ELF" >/dev/null || {
    echo "error: not enough SCE metadata slack; see src/common/velf_pad.c" >&2
    exit 1
  }

  # THE MANAGED HALF. This script used to push eboot.bin and nothing else, which is
  # a trap rather than a limitation: src/contenthook/*.cs compiles into
  # dist/managed/CelesteVitaContent.dll and ships inside the VPK, so editing C#,
  # running this, and watching the device is a loop that can never show the change.
  # It cost an afternoon -- a menu fix was "deployed" four times and tested zero.
  # cmake does not know about the C# sources, so the staleness check is here.
  if [ "$DO_MANAGED" = 1 ] && [ "$TARGET" = "celeste-vita" ]; then
    if [ ! -f dist/managed/CelesteVitaContent.dll ] \
       || [ -n "$(find src/contenthook src/steamstub -name '*.cs' \
                       -newer dist/managed/CelesteVitaContent.dll 2>/dev/null)" ]; then
      echo "managed: C# sources are newer than the assembly; rebuilding"
      bash ./scripts/build-managed.sh >/dev/null || {
        echo "error: managed build failed" >&2; exit 1; }
    fi
  fi
fi

[ -f "$SELF" ] || { echo "error: $SELF not built" >&2; exit 1; }
PREP_SELF="build/src/assetprep/celeste-prepare.self"
if [ "$TARGET" = "celeste-vita" ] && [ ! -f "$PREP_SELF" ]; then
  echo "error: $PREP_SELF not built; the launcher requires its setup helper" >&2
  exit 1
fi
echo "eboot:  $SELF ($(wc -c <"$SELF" | tr -d ' ') bytes)"

# Keep the unstripped ELF for every build we put on the device. Without this a
# rebuild makes any coredump from the previous build unsymbolisable -- which
# already happened once here. scripts/vita-crash.py searches this directory and
# picks the ELF whose entry point matches the dump.
ELF="$ELF_DIR/$TARGET"
if [ ! -f "$ELF" ]; then
  # Loud, not silent: without this copy a coredump from this build cannot be
  # symbolised at all, and the mistake is only discovered when one arrives.
  echo "warning: no unstripped ELF at $ELF -- a crash from this build will not" >&2
  echo "  be symbolisable. Check ELF_DIR for target $TARGET." >&2
fi
if [ -f "$ELF" ]; then
  mkdir -p work/deployed
  stamp=$(shasum -a 256 "$SELF" | cut -c1-12)
  cp -f "$ELF" "work/deployed/${TARGET}-${stamp}.elf"
  # Keep the last 10; they are a few MB each.
  ls -t work/deployed/${TARGET}-*.elf 2>/dev/null | tail -n +11 | xargs -r rm -f
  echo "kept:   work/deployed/${TARGET}-${stamp}.elf (for crash symbolisation)"
fi

# --- push ---------------------------------------------------------------
if [ -n "$FTP_HOST" ]; then
  # Delegate to vita-push.sh rather than a bare curl. A crashed-but-resident app
  # holds ux0:app/<TITLEID>/ open and the write comes back 550; a plain curl then
  # fails and, worse, whatever launches next runs the PREVIOUS build. That has
  # already produced one wrong conclusion in this project, so the retry-with-
  # destroy logic lives in one place and this script uses it.
  if ! bash "$(dirname "$0")/vita-push.sh" "$FTP_HOST" "$SELF" "$TITLE_ID"; then
    echo "error: could not push the eboot; NOT launching, since that would run" >&2
    echo "  the previous build and any result would be about the wrong binary." >&2
    exit 1
  fi
  # Prove the bytes on the device are the bytes just built.
  remote_size=$(curl -sS --max-time 60 "$REMOTE_APP/eboot.bin" 2>/dev/null | wc -c | tr -d ' ')
  local_size=$(wc -c <"$SELF" | tr -d ' ')
  if [ "$remote_size" != "$local_size" ]; then
    echo "error: on-device eboot is $remote_size bytes, built $local_size" >&2
    exit 1
  fi
  echo "pushed over FTP and verified ($local_size bytes)"
  if [ "$TARGET" = "celeste-vita" ]; then
    curl -fsS --max-time 60 -T "$PREP_SELF" "$REMOTE_APP/celeste-prepare.self" >/dev/null
    prep_want=$(shasum -a 256 <"$PREP_SELF" | cut -d' ' -f1)
    prep_got=$(curl -fsS --max-time 60 "$REMOTE_APP/celeste-prepare.self" | shasum -a 256 | cut -d' ' -f1)
    if [ "$prep_want" != "$prep_got" ]; then
      echo "error: setup helper failed readback; do not launch" >&2
      exit 1
    fi
    echo "setup helper: pushed and verified"
  fi

  # Managed assemblies live beside the eboot and are equally part of "the build".
  # Pushed AFTER it so the eboot's own push has already cleared a resident app out of
  # the way (ux0:app/<TITLEID>/ refuses writes with 550 while the app holds it open,
  # and Mono keeps the assembly mapped for as long as the game runs).
  if [ "$DO_MANAGED" = 1 ] && [ "$TARGET" = "celeste-vita" ]; then
    for dll in dist/managed/*.dll; do
      [ -f "$dll" ] || continue
      name="$(basename "$dll")"
      want=$(wc -c <"$dll" | tr -d " ")
      pushed=0
      for attempt in 1 2 3; do
        if curl -fsS -T "$dll" "$REMOTE_APP/managed/$name" >/dev/null 2>&1; then
          pushed=1; break
        fi
        printf "destroy\n" | nc -w 4 "$FTP_HOST" 1338 >/dev/null 2>&1 || true
        sleep $((attempt * 2))
      done
      if [ "$pushed" != 1 ]; then
        echo "error: could not push managed/$name; NOT launching, since the device" >&2
        echo "  would run new native code against a stale assembly." >&2
        exit 1
      fi
      # Same verification the eboot gets: a silent short write here reproduces
      # exactly the bug this block exists to prevent.
      # Compare the CONTENT, not just the length.
      #
      # This was a size check, and a size check cannot see a stale assembly: a PE is padded
      # to a 512-byte boundary, so adding or removing a few methods usually leaves the file
      # exactly the same length. Two consecutive content-hook builds came out at 61952
      # bytes each, which means a failed push would have printed "pushed and verified"
      # while the device kept running the previous assembly. Read-back over FTP is
      # byte-exact for our own VPK install -- verified by hashing both ends -- so hash it.
      wanthash=$(shasum -a 256 <"$dll" | cut -d" " -f1)
      got=$(curl -sS --max-time 60 "$REMOTE_APP/managed/$name" 2>/dev/null | shasum -a 256 | cut -d" " -f1)
      if [ "$got" != "$wanthash" ]; then
        echo "error: on-device managed/$name does not match the build" >&2
        echo "  built     $wanthash" >&2
        echo "  on-device $got" >&2
        exit 1
      fi
      echo "managed: pushed and verified $name ($want bytes, sha256 $(echo "$wanthash" | cut -c1-12))"
    done
  fi

  # Keep the ELF that matches what is now on the device.
  #
  # WHY. scripts/vita-crash.py symbolises a coredump against a local ELF, computing the
  # relocation from the core's own PROCESS_INFO. It cannot tell that the ELF is from a
  # DIFFERENT build than the one that crashed -- it just resolves the shifted addresses
  # and returns confident nonsense. That happened: a dump was read as showing the audio
  # output thread inside fv_bank_open, a function it never calls, because the binary had
  # been rebuilt several times since.
  #
  # So archive the ELF beside a marker naming the eboot it went out as. A dump can then be
  # symbolised against the build that produced it instead of whatever is newest.
  if [ -f "$SELF" ]; then
    mkdir -p work/elf-archive
    stamp=$(date +%Y%m%d-%H%M%S)
    # The ELF, not $SELF. $SELF is the converted eboot, and scripts/vita-crash.py
    # cannot read an entry point out of that -- it needs the unstripped ELF the
    # linker produced. Archiving the wrong one produced an archive that looked
    # complete and could not symbolise anything.
    if [ -f build/src/launcher/celeste-vita ]; then
      cp build/src/launcher/celeste-vita "work/elf-archive/celeste-vita-$stamp.elf" 2>/dev/null || true
    fi
    printf '%s  %s bytes\n' "$stamp" "$local_size" >> work/elf-archive/INDEX
    # Keep the last 12; these are a few MB each.
    ls -1t work/elf-archive/celeste-vita-*.elf 2>/dev/null | tail -n +13 | while read -r old_elf; do
      rm -f "$old_elf"
    done
    echo "archived matching ELF: work/elf-archive/celeste-vita-$stamp.elf"
  fi
  # Remove the stale log so the next run's output is unambiguous.
  curl -fsS -Q "-DELE /ux0:/data/${LOG_SUBDIR}${LOG_NAME}" \
       "ftp://${FTP_HOST}:${FTP_PORT}/" >/dev/null 2>&1 || true
else
  [ -d "$APP_DIR" ] || {
    echo "error: $TITLE_ID is not installed at ux0:app/$TITLE_ID." >&2
    echo "  Install the VPK once in VitaShell, then this script takes over." >&2
    exit 1
  }
  # -X keeps macOS from writing ._ AppleDouble sidecars onto the card.
  cp -X "$SELF" "$APP_DIR/eboot.bin"
  if [ "$TARGET" = "celeste-vita" ]; then
    cp -X "$PREP_SELF" "$APP_DIR/celeste-prepare.self"
    cmp -s "$PREP_SELF" "$APP_DIR/celeste-prepare.self" || {
      echo "error: setup helper failed readback; do not launch" >&2; exit 1;
    }
  fi
  sync
  a=$(shasum -a 256 "$SELF" | cut -d' ' -f1)
  b=$(shasum -a 256 "$APP_DIR/eboot.bin" | cut -d' ' -f1)
  if [ "$a" != "$b" ]; then
    echo "error: checksum mismatch after copy -- do not run it" >&2
    exit 1
  fi
  echo "pushed and verified: ${a:0:16}..."
  rm -f "$LOG_PATH"
fi

echo
echo "Launch it on the Vita, then: scripts/deploy.sh --log"
