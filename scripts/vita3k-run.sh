#!/usr/bin/env bash
# Run the smoketest under Vita3K, exactly one instance at a time.
#
# The user runs their own Vita3K instances on this machine, so this must never
# kill anything it did not start. Two safeguards: the PID of the instance we
# start is recorded in a pidfile and killed on the next run, and the fallback
# sweep matches only processes whose command line carries OUR title id.
set -uo pipefail
cd "$(dirname "$0")/.."

VITA3K="${VITA3K:-/Applications/Vita3K.app/Contents/MacOS/Vita3K}"
TITLE="${TITLE:-CELE00001}"
PIDFILE="work/vita3k.pid"
SECONDS_TO_RUN="${1:-45}"
shift || true

mkdir -p work

# 1. The instance we started last time, if it is still up.
if [ -f "$PIDFILE" ]; then
  old=$(cat "$PIDFILE" 2>/dev/null || true)
  if [ -n "${old:-}" ] && kill -0 "$old" 2>/dev/null; then
    echo "killing previous tracked instance $old"
    kill -9 "$old" 2>/dev/null || true
  fi
  rm -f "$PIDFILE"
fi

# 2. Anything else of OURS that leaked. The title id is the discriminator: the
#    user's instances do not run our app, so they cannot match this.
# Match on the *executable name* (comm), not on the command line. Matching the
# command line kills any shell whose arguments merely mention Vita3K or the
# title id -- including the shell running this script, which is a very confusing
# way to have a command die.
leaked=$(ps -Ao pid=,comm=,args= \
  | awk -v t="$TITLE" '$2 ~ /Vita3K$/ && index($0, t) > 0 { print $1 }' || true)
if [ -n "$leaked" ]; then
  echo "killing leaked instances of $TITLE: $(echo "$leaked" | tr '\n' ' ')"
  for p in $leaked; do kill -9 "$p" 2>/dev/null || true; done
fi

"$VITA3K" -r "$TITLE" "$@" > work/vita3k-run.log 2>&1 &
pid=$!
echo "$pid" > "$PIDFILE"
echo "started Vita3K pid $pid for ${SECONDS_TO_RUN}s (title $TITLE)"

# Poll rather than sleep so a crash is noticed promptly.
for i in $(seq "$SECONDS_TO_RUN"); do
  kill -0 "$pid" 2>/dev/null || { echo "exited early after ${i}s"; break; }
  sleep 1
done

kill -9 "$pid" 2>/dev/null || true
rm -f "$PIDFILE"
echo "stopped"
