#!/usr/bin/env bash
# Headless build -> deploy -> launch -> read-back loop over Wi-Fi.
#
# No touching the device: pushes the eboot, launches it remotely, waits, pulls
# the log back, and symbolises any new coredump. Optionally re-runs whenever a
# source file changes.
#
#   scripts/devloop.sh --ip 192.168.1.42            # one cycle
#   scripts/devloop.sh --ip 192.168.1.42 --watch    # re-run on every save
#   scripts/devloop.sh --ip 192.168.1.42 --run 15   # let it run 15s before reading
#   CV_VITA_IP=192.168.1.42 scripts/devloop.sh      # or set it once
#
# REQUIRES vitacompanion (https://github.com/devnoname120/vitacompanion), a
# taiHEN plugin that runs an always-on FTP server on 1337 and a command server
# on 1338 accepting "launch <TITLEID>", "destroy" and "reboot". VitaShell's own
# FTP works for pushing but cannot launch anything, so it cannot close the loop.
#
# Add to ur0:tai/config.txt under *KERNEL and reboot:
#     ur0:tai/vitacompanion.skprx
#
# Live stdout is a bonus, not a requirement: if you have Net Logging Manager
# (NLMS) pointed at this machine, --listen tails it during the run.
set -euo pipefail
cd "$(dirname "$0")/.."

IP="${CV_VITA_IP:-}"
FTP_PORT=1337
CMD_PORT=1338
NETLOG_PORT=18194
TITLE_ID="CELE00001"
TARGET="smoketest"
LOG_NAME="celeste-vita-smoketest.log"
RUN_SECONDS=8
WATCH=0
LISTEN=0

while [ $# -gt 0 ]; do
  case "$1" in
    --ip)       IP="${2:?}"; shift 2 ;;
    --run)      RUN_SECONDS="${2:?}"; shift 2 ;;
    --watch)    WATCH=1; shift ;;
    --listen)   LISTEN=1; shift ;;
    --launcher) TITLE_ID="CELE00001"; TARGET="celeste-vita"; LOG_NAME="launcher.log"; shift ;;
    -h|--help)  sed -n '2,26p' "$0"; exit 0 ;;
    *)          echo "unknown option: $1" >&2; exit 2 ;;
  esac
done

[ -n "$IP" ] || { echo "error: no IP. Pass --ip or set CV_VITA_IP." >&2; exit 2; }

command -v curl >/dev/null || { echo "error: curl not found" >&2; exit 1; }

# vitacompanion's command port speaks plain text, one command per line.
vita_cmd() {
  local reply
  # -w2 so a missing plugin fails fast instead of hanging the loop.
  reply=$(printf '%s\n' "$1" | nc -w 2 "$IP" "$CMD_PORT" 2>/dev/null || true)
  if [ -z "$reply" ]; then
    echo "  (no reply from ${IP}:${CMD_PORT} -- is vitacompanion loaded?)" >&2
    return 1
  fi
  printf '  %s\n' "$reply"
}

one_cycle() {
  echo "=== build ==="
  cmake --build build --target "$TARGET" >/dev/null
  cmake --build build --target "${TARGET}.self-self" >/dev/null
  ./scripts/check-velf-gap.py "build/src/$TARGET/$TARGET"

  local self="build/src/$TARGET/${TARGET}.self"
  local stamp
  stamp=$(shasum -a 256 "$self" | cut -c1-12)
  mkdir -p work/deployed
  cp -f "build/src/$TARGET/$TARGET" "work/deployed/${TARGET}-${stamp}.elf"
  ls -t work/deployed/${TARGET}-*.elf 2>/dev/null | tail -n +11 | xargs -r rm -f

  echo "=== prepare device ==="
  # nosleep: the console otherwise dims and then suspends after a couple of
  # minutes without button input, which kills an unattended run mid-flight.
  vita_cmd "nosleep on" || true
  vita_cmd "screen on" || true

  # Dismiss any crash dialog left over from a previous run *before* launching.
  # A dialog on screen swallows "launch" silently: vitacompanion still answers
  # "Launched." and the app never starts, so the cycle reports "no log
  # retrieved" as though the build were broken. Cost three cycles to work out
  # once; cheap to make impossible.
  for btn in circle cross; do
    printf 'press %s\n'   "$btn" | nc -w 3 "$IP" "$CMD_PORT" >/dev/null 2>&1 || true
    printf 'wait 150ms\n'       | nc -w 3 "$IP" "$CMD_PORT" >/dev/null 2>&1 || true
    printf 'release %s\n' "$btn" | nc -w 3 "$IP" "$CMD_PORT" >/dev/null 2>&1 || true
  done

  vita_cmd "destroy" || true

  echo "=== push eboot ($(wc -c <"$self" | tr -d ' ') bytes) ==="
  # Clear the old log first so what we read back is definitely from this run.
  curl -fsS -Q "-DELE /ux0:/data/${LOG_NAME}" "ftp://${IP}:${FTP_PORT}/" >/dev/null 2>&1 || true
  ./scripts/vita-push.sh "$IP" "$self" "$TITLE_ID" | sed 's/^/  /'
  if [ "${PIPESTATUS[0]}" -ne 0 ]; then
    echo "  aborting this cycle"
    return 1
  fi

  local listener_pid=""
  if [ "$LISTEN" = 1 ]; then
    echo "=== live output on udp/${NETLOG_PORT} ==="
    ( nc -u -l "$NETLOG_PORT" 2>/dev/null | sed 's/^/  [net] /' ) &
    listener_pid=$!
  fi

  # Remember which dump was newest before launching, so the report below only
  # shows a crash this run actually caused.
  local before
  before=$(curl -fsS "ftp://${IP}:${FTP_PORT}/ux0:/data/" 2>/dev/null \
    | awk '{print $NF}' | grep '\.psp2dmp$' | tail -1 || true)

  echo "=== launch $TITLE_ID ==="
  vita_cmd "launch $TITLE_ID" || true

  echo "=== running for ${RUN_SECONDS}s ==="
  sleep "$RUN_SECONDS"

  [ -n "$listener_pid" ] && kill "$listener_pid" 2>/dev/null || true

  echo "=== on-device log ==="
  curl -fsS "ftp://${IP}:${FTP_PORT}/ux0:/data/${LOG_NAME}" 2>/dev/null \
    | sed 's/^/  /' || echo "  (no log retrieved)"

  # A coredump leaves a system crash dialog on screen, and it swallows the next
  # launch. vitacompanion can inject synthetic input, so dismiss it: press both
  # enter buttons, since which one confirms depends on the system setting.
  dismiss_dialog() {
    local b
    for b in circle cross; do
      printf 'press %s\n' "$b" | nc -w 2 "$IP" "$CMD_PORT" >/dev/null 2>&1 || true
      printf 'wait 120ms\n'   | nc -w 2 "$IP" "$CMD_PORT" >/dev/null 2>&1 || true
      printf 'release %s\n' "$b" | nc -w 2 "$IP" "$CMD_PORT" >/dev/null 2>&1 || true
    done
  }

  echo "=== captured frame ==="
  mkdir -p work/frames
  if curl -fsS -o work/frames/frame.bmp \
      "ftp://${IP}:${FTP_PORT}/ux0:/data/celeste-vita-frame.bmp" 2>/dev/null; then
    ./scripts/check-frame.py work/frames/frame.bmp | sed 's/^/  /' || true
    # Remove it so a stale capture cannot pass for a fresh one next cycle.
    curl -fsS -Q "-DELE /ux0:/data/celeste-vita-frame.bmp" \
      "ftp://${IP}:${FTP_PORT}/" >/dev/null 2>&1 || true
  else
    echo "  (no capture this run)"
  fi

  echo "=== newest coredump ==="
  # vitacompanion's FTP has no wildcard listing, so ask for the directory.
  local newest
  newest=$(curl -fsS "ftp://${IP}:${FTP_PORT}/ux0:/data/" 2>/dev/null \
    | awk '{print $NF}' | grep '\.psp2dmp$' | tail -1 || true)
  if [ -n "$newest" ] && [ "$newest" = "$before" ]; then
    echo "  (none new -- clean exit)"
  elif [ -n "$newest" ]; then
    mkdir -p work/crash
    if curl -fsS -o "work/crash/$newest" \
        "ftp://${IP}:${FTP_PORT}/ux0:/data/$newest" 2>/dev/null; then
      ./scripts/vita-crash.py --dump "work/crash/$newest" | sed 's/^/  /'
    fi
    # Only dismiss if this dump is new to us, so we do not send stray input.
    if [ "$newest" != "$(cat work/crash/.last_seen 2>/dev/null)" ]; then
      echo "  (dismissing the crash dialog)"
      dismiss_dialog
      printf '%s' "$newest" > work/crash/.last_seen
    fi
  else
    echo "  (none)"
  fi
}

if [ "$WATCH" = 0 ]; then
  one_cycle
  exit 0
fi

echo "watching src/ and cmake/ -- ctrl-c to stop"
one_cycle
if command -v fswatch >/dev/null 2>&1; then
  fswatch -o src cmake CMakeLists.txt | while read -r _; do
    echo; echo "########## change detected ##########"
    one_cycle || true
  done
else
  # Polling fallback so this works without fswatch installed.
  last=""
  while true; do
    now=$(find src cmake CMakeLists.txt -type f -newer /tmp 2>/dev/null | sort | xargs -r shasum 2>/dev/null | shasum | cut -d' ' -f1)
    if [ -n "$last" ] && [ "$now" != "$last" ]; then
      echo; echo "########## change detected ##########"
      one_cycle || true
    fi
    last="$now"
    sleep 3
  done
fi
