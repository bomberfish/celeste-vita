#!/usr/bin/env bash
# How far does loading get, N times in a row?
#
# WHY THIS EXISTS. The port's remaining blocker is intermittent: some runs
# complete all six of Celeste's load stages, some stall after two, and the point
# varies. Every conclusion drawn from a single run in this project that involved
# that stall has been wrong at least once -- including "the stall is deterministic
# on one map" and "the fast RLE decoder causes it", both of which rested on two
# samples that happened to agree.
#
# So: run it repeatedly, record how far each run got, and report the
# distribution. A change is then judged by whether it moves the distribution, not
# by whether the run you happened to watch looked good.
#
#   scripts/vita-loadtest.sh <ip> [runs] [seconds-per-run]
#
# Reports one line per run and a summary. Does not build or push anything: it
# tests whatever is already on the device, so the thing under test is exactly the
# thing that was deployed.
set -uo pipefail
cd "$(dirname "$0")/.."

IP="${1:?usage: vita-loadtest.sh <ip> [runs] [seconds-per-run]}"
RUNS="${2:-3}"
BUDGET="${3:-420}"
TITLE="CELE00001"
LOG="ux0:/data/Celeste/launcher.log"

# The six stage markers Celeste prints while loading, in the order they appear.
# Reaching all six means AreaData.Load has begun; "LEVELS LOAD" would mean it
# finished, which has never yet been observed on hardware.
stage_count() {
  # grep -c already prints a count and exits 1 when it is zero, so a `|| echo 0`
  # fallback prints a SECOND zero and the caller compares "0\n0" as an integer.
  # Guard on the file existing instead.
  if [ -s "$1" ]; then
    grep -cE ' - (GFX|MTN|AUDIO|GFX DATA|MTN DATA|DIA/FONT) LOAD:' "$1" 2>/dev/null | head -1
  else
    echo 0
  fi
}

echo "load test: $RUNS run(s), up to ${BUDGET}s each, against $IP"
echo "(testing whatever is deployed; this script pushes nothing)"
echo

reached=()
for run in $(seq 1 "$RUNS"); do
  printf 'destroy\n' | nc -w 4 "$IP" 1338 >/dev/null 2>&1 || true
  curl -s -Q "-DELE /$LOG" "ftp://${IP}:1337/" >/dev/null 2>&1 || true
  bash scripts/vita-launch.sh "$IP" "$TITLE" >/dev/null 2>&1 || true

  tmp="work/loadtest-run${run}.log"
  mkdir -p work
  # Start from nothing.
  #
  # curl -o leaves the previous contents in place when a fetch fails, so without
  # this a run can be scored against the PREVIOUS arm's log -- which happened, and
  # produced a "crashed" verdict plus a marker attribution belonging to an earlier
  # configuration. A stale file is worse than no file: it looks like data.
  rm -f "$tmp"
  best=0
  outcome="timeout"
  deadline=$((SECONDS + BUDGET))
  while [ $SECONDS -lt $deadline ]; do
    # Fetch to a scratch file and only promote it if the transfer produced
    # something, so a failed fetch cannot resurrect earlier content.
    if curl -sS --connect-timeout 6 --max-time 40 "ftp://${IP}:1337/$LOG" \
            -o "${tmp}.part" 2>/dev/null && [ -s "${tmp}.part" ]; then
      mv -f "${tmp}.part" "$tmp"
    else
      rm -f "${tmp}.part"
    fi
    n=$(stage_count "$tmp")
    [ "$n" -gt "$best" ] && best=$n
    if grep -qE 'LEVELS LOAD|DONE LOADING' "$tmp" 2>/dev/null; then
      outcome="loaded"; break
    fi
    if grep -qE 'FATAL|OutOfMemoryException' "$tmp" 2>/dev/null; then
      outcome="crashed"; break
    fi
    # Running out of the partition does not print FATAL: the allocator logs a
    # refusal and the process leaves through exit(). Without these two patterns a
    # 25-minute out-of-memory run was scored "timeout", which reads as "still
    # working" -- the opposite of what happened.
    if grep -qE 'CRT exit reached' "$tmp" 2>/dev/null; then
      outcome="exited"; break
    fi
    if grep -qE 'sceKernelAllocMemBlock\([0-9]+ bytes\) FAILED' "$tmp" 2>/dev/null; then
      outcome="oom"; break
    fi
    sleep 20
  done

  maps=$(grep -oE 'maps=[0-9]+/[0-9]+' "$tmp" 2>/dev/null | tail -1)
  rle=$(grep -oE 'RLE decoder replaced|fast RLE decoder disabled' "$tmp" 2>/dev/null | tail -1)
  printf '  run %d: %-8s stages=%d/6 %s  [%s]\n' \
         "$run" "$outcome" "$best" "${maps:-maps=-}" "${rle:-rle=?}"
  reached+=("$best")
done

echo
six=0
for r in "${reached[@]}"; do [ "$r" -ge 6 ] && six=$((six + 1)); done
echo "  reached all six stages: $six of $RUNS"
echo "  per-run stage counts:   ${reached[*]}"
