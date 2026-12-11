#!/usr/bin/env bash
# One test cycle under Vita3K: deploy the freshly built runtime, launch it, and
# photograph the emulator's window while the game loads.
#
# The Vita3K install carries the launcher binary under the smoketest title id
# (CELE00001), which is what "-r CELE00001" starts; the runtime and managed
# assemblies beside it only change when those are rebuilt.
set -uo pipefail
cd "$(dirname "$0")/.."

RUN=${1:-60}
EVERY=${2:-1}
shift || true
shift || true
# Anything left over goes to Vita3K itself, e.g. "-B OpenGL".
EXTRA=("$@")
V="$HOME/Library/Application Support/Vita3K/Vita3K"
APP="$V/fs/ux0/app/CELE00001"
DATA="$V/fs/ux0/data/Celeste"

[ -d "$APP" ] || { echo "error: $APP is missing; install the vpk in Vita3K first" >&2; exit 1; }
[ -f build/src/launcher/celeste-vita.self ] || { echo "error: build first" >&2; exit 1; }

cp build/src/launcher/celeste-vita.self "$APP/eboot.bin"
# The port's own managed assemblies change independently of the binary.
if [ -d dist/managed ]; then
  cp dist/managed/*.dll "$APP/managed/"
fi
: > "$DATA/launcher.log"

mkdir -p work
scripts/vita3k-run.sh $((RUN + 30)) ${EXTRA[@]+"${EXTRA[@]}"} > work/vita3k-runner.log 2>&1 &
runner=$!
/opt/homebrew/bin/python3 scripts/vita3k-shots.py --seconds "$RUN" --every "$EVERY"
wait "$runner" 2>/dev/null || true

# What the run says about itself. "GXM: ending ... scene" is per-frame and was in
# this list once: forty lines of scene endings is what a 60 FPS run produces in
# two thirds of a second, and it pushed every stage line, probe line and error
# off the end of the summary. It is counted instead.
LOG="$DATA/launcher.log"
echo "--- launcher.log: startup"
grep -aE "MV_STAGE|stage:|GAME DISPLAYED|watchdog armed|working directory" "$LOG" | tail -12

echo "--- launcher.log: game state (the probe reports only on change)"
grep -a "\[probe\]" "$LOG" | tail -8

echo "--- launcher.log: runtime and driver"
grep -aE "runtime: monovita:|shell-execute|GXM: mem|peak" "$LOG" | tail -8

echo "--- launcher.log: trouble"
if ! grep -aE "FATAL|EXCEPTION|exception:|ERROR:|error:|Error:" "$LOG" | tail -20; then
  echo "(none)"
fi

echo "--- launcher.log: frames"
echo "scenes ended: $(grep -ac "GXM: ending" "$LOG")"
