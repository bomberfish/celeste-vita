#!/usr/bin/env bash
# Apply a measured play configuration or diagnostic variant. Sequential, verified
# transfers; exact originals are saved and restored if an apply fails.
# See docs/perf-2026-09-17-resort.md for measurement conditions and limitations.
# Usage: vita-perf-config.sh <ip> <ship|measure|fast|reset> [--dry-run]
set -euo pipefail
cd "$(dirname "$0")/.."
IP="${1:?Vita IP required}"
MODE="${2:?ship, measure, fast or reset required}"
case "$MODE" in ship|measure|fast|reset) ;; *) echo "unknown mode: $MODE" >&2; exit 2 ;; esac
if [ "$#" -gt 3 ] || { [ "$#" -eq 3 ] && [ "$3" != --dry-run ]; }; then
  echo "usage: $0 <ip> <ship|measure|fast|reset> [--dry-run]" >&2; exit 2
fi
DIR=ux0:/data/Celeste
OWNED=(cut-effects.txt rt-cdram.txt rt-lpddr.txt merge-passes.txt rt-tiled.txt
       probe-viewport.txt pass-timing.txt resolve-order.txt defer-texbind.txt light-scale.txt bloom-scale.txt
       hires-half.txt defer-ending-art.txt profile.txt no-vsync.txt autoinput.txt
       prof-symbols.txt gxm-trace.txt fmod-trace.txt shader-opt.txt rt-reserve-mb.txt
       managed-timing.txt autoinput-stop-at-level.txt native-sprites.txt
       jit-opt.txt jit-inline-limit.txt jit-sprite-inline.txt sprite-fast.txt
       tile-fast.txt pathfinder-grid.txt debug-pathfinder.txt debug-seeker-trace.txt debug-reflection-fall.txt map-lookup.txt
       decorative-lite.txt particle-fast.txt graphics.cfg autodie.txt state-probe.txt
       portrait-probe.txt log-threads.txt gc-log.txt gc-verify.txt
       dialogue-voice.txt debug-dialogue.txt
       sprite-angles.txt crystal-fillers.txt crystal-geometry.txt crystal-neighbors.txt static-clouds.txt
       debug-crystals-expanded.txt debug-crystal-cycle.txt
       dump-on-lock-stall.txt dump-on-map-stall.txt debug-scene.txt debug-session.xml mmap-aligned-off.txt
       fmod-preload-pct.txt fmod-pool-mb.txt autoinput-from-level.txt blur-five.txt flag-fast.txt depth-none.txt grade-fast.txt rt-names.txt debug-route.txt barrier-cull.txt tentacle-math.txt tentacle-mesh.txt boss-starfield-math.txt water-mesh.txt crystal-debris-budget.txt starfield-pause.txt collision-fast.txt camera-edges.txt lightning-edges.txt sine-ease.txt blackhole-colors.txt scene-intervals.txt debris-pause.txt platform-round.txt rider-list.txt update-lists.txt blackhole-mesh.txt render-lists.txt clutter-wave.txt clutter-math.txt clutter-cull.txt clutter-contact.txt tile-empty.txt component-locks.txt component-idle.txt fmod-log-limit.txt
       tracker-types.txt ignorecase-lookups.txt compiled-hooks.txt decal-cull.txt crystal-silhouette.txt gxm-thread.txt)
mkdir -p work
RUN_DIR=$(mktemp -d work/perf-config-XXXXXXXX)
mkdir "$RUN_DIR/wanted" "$RUN_DIR/original"
if [ "$MODE" != reset ]; then
  for name in defer-texbind.txt hires-half.txt native-sprites.txt rt-cdram.txt \
              decorative-lite.txt particle-fast.txt flag-fast.txt rt-names.txt \
              barrier-cull.txt tentacle-math.txt tentacle-mesh.txt boss-starfield-math.txt water-mesh.txt crystal-debris-budget.txt starfield-pause.txt \
              collision-fast.txt camera-edges.txt lightning-edges.txt scene-intervals.txt \
              debris-pause.txt platform-round.txt rider-list.txt \
              update-lists.txt blackhole-mesh.txt resolve-order.txt \
              clutter-cull.txt clutter-contact.txt component-idle.txt \
              sprite-angles.txt crystal-geometry.txt crystal-neighbors.txt static-clouds.txt \
              render-lists.txt fmod-log-limit.txt dialogue-voice.txt \
              tracker-types.txt ignorecase-lookups.txt \
              compiled-hooks.txt decal-cull.txt crystal-silhouette.txt gxm-thread.txt; do
    : > "$RUN_DIR/wanted/$name"
  done
  printf '16\n' > "$RUN_DIR/wanted/rt-reserve-mb.txt"
  printf 'queue\n' > "$RUN_DIR/wanted/sprite-fast.txt"
  printf 'idle\n' > "$RUN_DIR/wanted/crystal-fillers.txt"
  printf 'replay\n' > "$RUN_DIR/wanted/tile-fast.txt"
  printf 'native-offset\n' > "$RUN_DIR/wanted/pathfinder-grid.txt"
  printf 'hudbuffer\n' > "$RUN_DIR/wanted/cut-effects.txt"
  printf 'precision\n' > "$RUN_DIR/wanted/shader-opt.txt"
  printf 'math\n' > "$RUN_DIR/wanted/jit-sprite-inline.txt"
fi
case "$MODE" in
  measure) : > "$RUN_DIR/wanted/profile.txt"; : > "$RUN_DIR/wanted/no-vsync.txt" ;;
  fast) : > "$RUN_DIR/wanted/no-vsync.txt" ;;
esac
effects=1
preset=1
if [ "$MODE" = fast ]; then effects=0; preset=0; fi
printf 'preset=%d\nbloom=%d\nlighting=%d\nbackdrops=1\ndisplacement=1\ndetail=1\nlight-scale=50\nbloom-scale=50\n' \
  "$preset" "$effects" "$effects" > "$RUN_DIR/wanted/graphics.cfg"
if [ "${3:-}" = --dry-run ]; then
  echo "$MODE configuration prepared in $RUN_DIR/wanted; device not contacted"
  [ "$MODE" != ship ] || echo 'VSync: enable in existing Saves/settings.celeste; preserve all other settings bytes'
  for file in "$RUN_DIR"/wanted/*; do
    printf '%s: ' "$(basename "$file")"
    if [ -s "$file" ]; then tr '\n' ' ' < "$file"; fi
    printf '\n'
  done
  exit 0
fi
list() { curl -fsS --connect-timeout 6 --max-time 30 --list-only "ftp://$IP:1337/$DIR/" | tr -d '\r'; }
get() { curl -fsS --connect-timeout 6 --max-time 30 "ftp://$IP:1337/$DIR/$1" -o "$2"; }
put() {
  curl -fsS --connect-timeout 6 --max-time 30 -T "$1" "ftp://$IP:1337/$DIR/$2" || return 1
  get "$2" "$RUN_DIR/readback" || return 1
  cmp -s "$1" "$RUN_DIR/readback"
}
clear_owned() {
  list > "$RUN_DIR/listing" || return 1
  for name in "${OWNED[@]}"; do
    if grep -Fxq "$name" "$RUN_DIR/listing"; then
      curl -fsS --connect-timeout 6 --max-time 30 -Q "DELE /$DIR/$name" "ftp://$IP:1337/" >/dev/null || return 1
    fi
  done
}
rollback() {
  result=$?
  trap - EXIT INT TERM
  if [ "$result" -ne 0 ]; then
    echo "apply failed; restoring $RUN_DIR/original" >&2
    if clear_owned; then
      for file in "$RUN_DIR"/original/*; do
        [ -f "$file" ] || continue
        put "$file" "$(basename "$file")" || echo "RESTORE FAILED: $file" >&2
      done
    else
      echo "RESTORE FAILED: reconnect and restore $RUN_DIR/original" >&2
    fi
    put "$RUN_DIR/original-settings.celeste" Saves/settings.celeste || echo 'RESTORE FAILED: Saves/settings.celeste' >&2
  fi
  exit "$result"
}
printf 'destroy\n' | nc -w 6 "$IP" 1338 >/dev/null
list > "$RUN_DIR/listing"
for name in "${OWNED[@]}"; do
  if grep -Fxq "$name" "$RUN_DIR/listing"; then get "$name" "$RUN_DIR/original/$name"; fi
done
get Saves/settings.celeste "$RUN_DIR/original-settings.celeste"
if [ "$MODE" = ship ]; then
  python3 tools/vita-vsync-settings.py "$RUN_DIR/original-settings.celeste" "$RUN_DIR/wanted-settings.celeste"
fi
trap rollback EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
clear_owned
for file in "$RUN_DIR"/wanted/*; do put "$file" "$(basename "$file")"; done
if [ "$MODE" = ship ]; then put "$RUN_DIR/wanted-settings.celeste" Saves/settings.celeste; fi
list > "$RUN_DIR/listing"
for name in "${OWNED[@]}"; do
  if [ ! -f "$RUN_DIR/wanted/$name" ] && grep -Fxq "$name" "$RUN_DIR/listing"; then
    echo "unexpected marker survived: $name" >&2; exit 1
  fi
done
echo "Applied and verified $MODE; exact previous configuration: $RUN_DIR/original"
echo "Launch with: bash scripts/vita-launch.sh $IP CELE00001"
