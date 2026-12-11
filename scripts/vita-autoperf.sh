#!/usr/bin/env bash
# Measure gameplay frame cost across effect-cut arms, unattended.
#
# WHY THIS EXISTS. Every performance conclusion in this port that rested on one
# watched run has been wrong at least once -- "bloom cutting moved 2/5 to 5/8
# windows" was retracted because the control arm was a different build, and a
# "driver is 27% of frame time" claim was retracted because the profiler billed
# itself to its own subject. The fix is not more care while watching: it is to
# stop watching. Run every arm the same way, against the same build, and compare
# distributions.
#
# It can run unattended because two pieces already exist:
#   * scripts/autoinput/hw-gameplay.txt drives title -> file -> gameplay with no
#     hands (verified: 14 scenes, 31 draws, 64 gameplay-shaped profile windows).
#   * `reboot` over vitacompanion recovers a wedged FTP server remotely, so a
#     hang does not end the night (docs/emulator-vs-hardware.md, "If FTP accepts
#     connections but every transfer times out").
#
#   scripts/vita-autoperf.sh <ip> [arm ...]
#
# An arm is a cut-effects spec: "none", "bloom", "bloom+lighting", ... Results
# append to work/autoperf.tsv, one row per arm, with the median of the gameplay
# windows. Builds nothing and pushes no code: it tests what is deployed, so the
# thing measured is the thing that was built.
set -uo pipefail
# Bash otherwise resumes reading this file between arms. Freeze its source so
# editing the harness during a long hardware run cannot corrupt the active run.
if [ "${CV_AUTOPERF_FROZEN:-0}" != 1 ]; then
  export CV_AUTOPERF_FROZEN=1
  exec bash -c "$(cat "$0")" "$0" "$@"
fi
cd "$(dirname "$0")/.."

IP="${1:?usage: vita-autoperf.sh <ip> [arm ...]}"
shift || true
ARMS=("$@")
[ ${#ARMS[@]} -eq 0 ] && ARMS=(none bloom lighting displacement backdrops)

TITLE="CELE00001"
DIR="ux0:/data/Celeste"
LOG="$DIR/launcher.log"
OUT="${AUTOPERF_OUT:-work/autoperf.tsv}"
BUDGET="${AUTOPERF_BUDGET:-660}"   # autoinput does not reach a level until ~300s
WANT="${AUTOPERF_WINDOWS:-10}"     # in-level windows (14 scenes), not title-screen ones
SCENE="${AUTOPERF_SCENE:-level}"   # menu measures the idle title screen after loading
DEBUG_SCENE="${AUTOPERF_DEBUG_SCENE:-}"  # area|mode|checkpoint|room; uses debug save
DEBUG_INPUT="${AUTOPERF_DEBUG_INPUT:-}"  # optional movement, timed from gameplay
DEBUG_SESSION="${AUTOPERF_DEBUG_SESSION:-}"  # optional Session XML, loaded in debug slot
INPUT="${AUTOPERF_INPUT:-scripts/autoinput/hw-gameplay-circle.txt}"
# This console uses circle-confirm; set AUTOPERF_INPUT to hw-gameplay.txt for
# cross-confirm, or to another replay appropriate to the current save/menu.
SKIP="${AUTOPERF_SKIP:-2}"         # discard initial settling windows
RUN_DIR="work/autoperf-$(date +%Y%m%d-%H%M%S)-$$"
mkdir -p work "$(dirname "$OUT")"

# Keep treatment state explicit. In particular, hires-half used to survive every
# arm, and profile/autoinput were assumed to have been set by a previous session.
# The baseline uses all effects with the runtime's 50% lighting/bloom defaults;
# the player's graphics.cfg and diagnostic markers are restored when the run ends.
OWNED=(cut-effects.txt rt-cdram.txt rt-lpddr.txt merge-passes.txt rt-tiled.txt
       sprite-angles.txt crystal-fillers.txt crystal-geometry.txt crystal-neighbors.txt static-clouds.txt
       debug-crystals-expanded.txt debug-crystal-cycle.txt
       probe-viewport.txt pass-timing.txt resolve-order.txt defer-texbind.txt light-scale.txt bloom-scale.txt
       hires-half.txt defer-ending-art.txt profile.txt no-vsync.txt autoinput.txt
       prof-symbols.txt gxm-trace.txt fmod-trace.txt shader-opt.txt rt-reserve-mb.txt
       managed-timing.txt autoinput-stop-at-level.txt native-sprites.txt debug-session.xml
       jit-opt.txt jit-inline-limit.txt jit-sprite-inline.txt sprite-fast.txt tile-fast.txt
       pathfinder-grid.txt debug-pathfinder.txt debug-seeker-trace.txt debug-reflection-fall.txt map-lookup.txt
       decorative-lite.txt particle-fast.txt graphics.cfg debug-scene.txt
       debug-dialogue.txt
       fmod-preload-pct.txt fmod-pool-mb.txt autoinput-from-level.txt blur-five.txt flag-fast.txt depth-none.txt grade-fast.txt rt-names.txt debug-route.txt barrier-cull.txt tentacle-math.txt tentacle-mesh.txt boss-starfield-math.txt water-mesh.txt crystal-debris-budget.txt starfield-pause.txt collision-fast.txt camera-edges.txt lightning-edges.txt sine-ease.txt blackhole-colors.txt scene-intervals.txt debris-pause.txt platform-round.txt rider-list.txt update-lists.txt blackhole-mesh.txt render-lists.txt clutter-wave.txt clutter-math.txt clutter-cull.txt clutter-contact.txt tile-empty.txt component-locks.txt component-idle.txt fmod-log-limit.txt tracker-types.txt ignorecase-lookups.txt compiled-hooks.txt decal-cull.txt crystal-silhouette.txt gxm-thread.txt)
if [ -n "$DEBUG_INPUT" ] && { [ -z "$DEBUG_SCENE" ] || [ ! -f "$DEBUG_INPUT" ]; }; then
  echo "AUTOPERF_DEBUG_INPUT requires a debug scene and an existing replay file" >&2
  exit 2
fi
if [ -n "$DEBUG_SESSION" ] && { [ -z "$DEBUG_SCENE" ] || [ ! -f "$DEBUG_SESSION" ]; }; then
  echo "AUTOPERF_DEBUG_SESSION requires a debug scene and an existing Session XML file" >&2
  exit 2
fi
case "$SCENE" in
  level)
    if [ -z "$DEBUG_SCENE" ] && [ ! -f "$INPUT" ]; then
      echo "missing AUTOPERF_INPUT: $INPUT" >&2; exit 2
    fi ;;
  menu)
    [ -z "$DEBUG_SCENE" ] || { echo "debug scenes require AUTOPERF_SCENE=level" >&2; exit 2; } ;;
  *) echo "AUTOPERF_SCENE must be level or menu" >&2; exit 2 ;;
esac
for arm in "${ARMS[@]}"; do
  if [ -n "$DEBUG_INPUT" ] && [[ ",${arm//+/,}," = *,stationary,* ]]; then
    echo "A movement replay cannot be labelled stationary" >&2
    exit 2
  fi
  for tok in $(printf '%s' "$arm" | tr ',+' ' '); do
    case "$tok" in
      none|cdram|lpddr|merge|tiled|defertex|hireshalf|shaderfast|shaderprecision|shaderaggressive|probe2|probe4|bloom|lighting|displacement|backdrops|hudbuffer|gameplay|dustedges|mirrors|depthnone|gradefast|rtnames|barriercull|tentaclemath|tentaclemesh|bossstarfield|watermesh|crystalbudget|starfieldpause|collisionfast|lightningedges|sineease|blackholecolors|sceneintervals|debrispause|platformround|riderlist|updatelists|renderlists|clutterwave|cluttermath|cluttercull|cluttercontact|tileempty|componentlocks|componentidle|fmodloglimit|blackholemesh|tilestamps) ;;
      light50|light75|light100|bloom50|bloom75|bloom100|reserve16|reserve32|managedtiming|manageddetail|stationary|nativesprites|inline100|inline500|inlinemath|inlinesprites|spritefast|spritequeue|tilefast|tilereplay|decorlite|particlefast|vsync|fmodtrace|preload0|preload15|preload20|preload30|pool56|flagfast|passtiming|resolveorder) ;;
      pathfindergrid|pathfindernative|pathfinderoffset) ;;
      cameraedges|spriteangles|crystalfillers|crystalgeometry|crystalneighbors|staticclouds) ;;
      trackertypes|ignorecase|compiled|decalcull|silhouette|gxmthread|gxmthread12|gxmthreadhi|gxmthread12hi) ;;
      *) echo "unknown arm token: $tok" >&2; exit 2 ;;
    esac
  done
done

say() { printf '%s %s\n' "$(date +%H:%M:%S)" "$*"; }

ftp_list() {
  curl -fsS --connect-timeout 6 --max-time 30 --list-only \
    "ftp://${IP}:1337/$DIR/" | tr -d '\r'
}
put_verified() {
  local source="$1" name="$2"
  curl -fsS --connect-timeout 6 --max-time 30 -T "$source" "ftp://${IP}:1337/$DIR/$name" \
    && curl -fsS --connect-timeout 6 --max-time 30 "ftp://${IP}:1337/$DIR/$name" -o "$RUN_DIR/readback" \
    && cmp -s "$source" "$RUN_DIR/readback"
}
clear_owned() {
  local listing name
  listing=$(ftp_list) || return 1
  for name in "${OWNED[@]}"; do
    if printf '%s\n' "$listing" | grep -Fxq "$name"; then
      curl -fsS --connect-timeout 6 --max-time 30 -Q "DELE /$DIR/$name" \
        "ftp://${IP}:1337/" >/dev/null || return 1
    fi
  done
  listing=$(ftp_list) || return 1
  for name in "${OWNED[@]}"; do
    if printf '%s\n' "$listing" | grep -Fxq "$name"; then
      say "could not clear $name"; return 1
    fi
  done
}

restore_config() {
  local result=$? name failed=0
  trap - EXIT
  printf 'destroy\n' | nc -w 6 "$IP" 1338 >/dev/null 2>&1
  if clear_owned; then
    for name in "${OWNED[@]}"; do
      [ -f "$RUN_DIR/original/$name" ] || continue
      put_verified "$RUN_DIR/original/$name" "$name" || failed=1
    done
  else
    failed=1
  fi
  put_verified "$RUN_DIR/original-settings.celeste" Saves/settings.celeste || failed=1
  if [ "$failed" = 1 ]; then
    say "RESTORE FAILED: originals are in $RUN_DIR/original; do not leave autoinput enabled"
    exit 1
  fi
  say "restored original configuration; logs kept in $RUN_DIR"
  exit "$result"
}

# --- recovery ---------------------------------------------------------------
# Ordered cheapest first, and deliberately ending at `reboot` rather than at
# "ask a human": the whole point is that nobody is awake.
ftp_ok() { curl -sS --connect-timeout 6 --max-time 25 "ftp://${IP}:1337/${DIR}/" -o /dev/null 2>/dev/null; }
cmd_ok() { nc -z -w 4 "$IP" 1338 >/dev/null 2>&1; }

recover() {
  say "recover: probing"
  if ftp_ok; then say "recover: FTP fine"; return 0; fi
  if cmd_ok; then
    # FTP dead but the command port answers: that is the wedged-FTP case, and
    # `destroy` does not fix it. reboot does, in under a minute, with no hands.
    say "recover: FTP wedged, command port alive -> reboot"
    printf 'reboot\n' | nc -w 6 "$IP" 1338 >/dev/null 2>&1
  else
    say "recover: neither port answering; waiting in case it is mid-reboot"
  fi
  for i in $(seq 1 30); do
    sleep 10
    if ftp_ok && cmd_ok; then say "recover: back after $((i*10))s"; return 0; fi
  done
  say "recover: FAILED -- device unreachable, needs hands"
  return 1
}

# --- one arm ----------------------------------------------------------------
run_arm() {
  local arm="$1" tmp listing
  run_sequence=$((run_sequence + 1))
  # Full option lists can exceed the host's 255-byte filename limit.
  tmp="$RUN_DIR/${run_sequence}-${attempt}.log"
  printf '%s\n' "$arm" > "$RUN_DIR/${run_sequence}-${attempt}.arm"

  recover || return 1
  printf 'destroy\n' | nc -w 6 "$IP" 1338 >/dev/null 2>&1
  sleep 2

  # Stale log is worse than no log: it looks like data. A failed curl -o leaves
  # the previous arm's contents in place, which is how an arm once got scored
  # against its predecessor.
  listing=$(ftp_list) || return 1
  if printf '%s\n' "$listing" | grep -Fxq launcher.log; then
    curl -fsS --connect-timeout 6 --max-time 30 -Q "DELE /$LOG" \
      "ftp://${IP}:1337/" >/dev/null || return 1
  fi
  listing=$(ftp_list) || return 1
  if printf '%s\n' "$listing" | grep -Fxq launcher.log; then
    say "could not clear the previous launch log"; return 1
  fi

  # Set the arm.
  #
  # An arm is comma-separated tokens. Effect names accumulate into cut-effects.txt
  # (the game's own spec syntax joins them with '+'); pool names select where
  # render-target surfaces are allocated. So "bloom,cdram" cuts bloom AND puts
  # targets in CDRAM, and "none" clears every marker so the control is genuinely
  # the shipping path rather than a leftover from the previous arm.
  #
  # Every marker is removed first. An arm that inherits the previous arm's marker
  # is the failure this whole harness exists to avoid.
  local cuts="" tok pct f want_vsync=0
  clear_owned || return 1
  printf 'preset=1\nbloom=1\nlighting=1\nbackdrops=1\ndisplacement=1\ndetail=1\nlight-scale=50\nbloom-scale=50\n' > "$RUN_DIR/graphics.cfg"
  put_verified "$RUN_DIR/graphics.cfg" graphics.cfg || return 1
  : > work/.marker
  put_verified work/.marker profile.txt || return 1
  if [ -n "$DEBUG_SCENE" ]; then
    printf '%s\n' "$DEBUG_SCENE" > "$RUN_DIR/debug-scene.txt"
    put_verified "$RUN_DIR/debug-scene.txt" debug-scene.txt || return 1
    if [ -n "$DEBUG_SESSION" ]; then
      put_verified "$DEBUG_SESSION" debug-session.xml || return 1
    fi
    if [ -n "$DEBUG_INPUT" ]; then
      put_verified "$DEBUG_INPUT" autoinput.txt || return 1
      put_verified work/.marker autoinput-from-level.txt || return 1
    fi
  elif [ "$SCENE" = level ]; then
    put_verified "$INPUT" autoinput.txt || return 1
  fi
  for tok in $(printf '%s' "$arm" | tr ',+' ' '); do
    case "$tok" in
      none) ;;
      vsync) want_vsync=1 ;;
      cdram) put_verified work/.marker rt-cdram.txt || return 1 ;;
      lpddr) put_verified work/.marker rt-lpddr.txt || return 1 ;;
      merge) put_verified work/.marker merge-passes.txt || return 1 ;;
      tiled) put_verified work/.marker rt-tiled.txt || return 1 ;;
      depthnone) put_verified work/.marker depth-none.txt || return 1 ;;
      gradefast) put_verified work/.marker grade-fast.txt || return 1 ;;
      rtnames) put_verified work/.marker rt-names.txt || return 1 ;;
      barriercull) put_verified work/.marker barrier-cull.txt || return 1 ;;
      tentaclemath) put_verified work/.marker tentacle-math.txt || return 1 ;;
      tentaclemesh) put_verified work/.marker tentacle-mesh.txt || return 1 ;;
      bossstarfield) put_verified work/.marker boss-starfield-math.txt || return 1 ;;
      watermesh) put_verified work/.marker water-mesh.txt || return 1 ;;
      crystalbudget) put_verified work/.marker crystal-debris-budget.txt || return 1 ;;
      staticclouds) put_verified work/.marker static-clouds.txt || return 1 ;;
      spriteangles) put_verified work/.marker sprite-angles.txt || return 1 ;;
      crystalneighbors) put_verified work/.marker crystal-neighbors.txt || return 1 ;;
      crystalgeometry) put_verified work/.marker crystal-geometry.txt || return 1 ;;
      crystalfillers)
        printf 'idle\n' > "$RUN_DIR/crystal-fillers.txt"
        put_verified "$RUN_DIR/crystal-fillers.txt" crystal-fillers.txt || return 1 ;;
      starfieldpause) put_verified work/.marker starfield-pause.txt || return 1 ;;
      cameraedges) put_verified work/.marker camera-edges.txt || return 1 ;;
      trackertypes) put_verified work/.marker tracker-types.txt || return 1 ;;
      ignorecase) put_verified work/.marker ignorecase-lookups.txt || return 1 ;;
      compiled) put_verified work/.marker compiled-hooks.txt || return 1 ;;
      decalcull) put_verified work/.marker decal-cull.txt || return 1 ;;
      silhouette) put_verified work/.marker crystal-silhouette.txt || return 1 ;;
      gxmthread) put_verified work/.marker gxm-thread.txt || return 1 ;;
      gxmthread12|gxmthreadhi|gxmthread12hi)
        : > "$RUN_DIR/gxm-thread.txt"
        case "$tok" in *12*) printf 'cores=12\n' >> "$RUN_DIR/gxm-thread.txt" ;; esac
        case "$tok" in *hi) printf 'prio=88\n' >> "$RUN_DIR/gxm-thread.txt" ;; esac
        put_verified "$RUN_DIR/gxm-thread.txt" gxm-thread.txt || return 1 ;;
      collisionfast) put_verified work/.marker collision-fast.txt || return 1 ;;
      pathfindergrid) put_verified work/.marker pathfinder-grid.txt || return 1 ;;
      pathfindernative)
        printf 'native\n' > "$RUN_DIR/pathfinder-grid.txt"
        put_verified "$RUN_DIR/pathfinder-grid.txt" pathfinder-grid.txt || return 1 ;;
      pathfinderoffset)
        printf 'native-offset\n' > "$RUN_DIR/pathfinder-grid.txt"
        put_verified "$RUN_DIR/pathfinder-grid.txt" pathfinder-grid.txt || return 1 ;;
      lightningedges) put_verified work/.marker lightning-edges.txt || return 1 ;;
      sineease) put_verified work/.marker sine-ease.txt || return 1 ;;
      blackholecolors) put_verified work/.marker blackhole-colors.txt || return 1 ;;
      sceneintervals) put_verified work/.marker scene-intervals.txt || return 1 ;;
      debrispause) put_verified work/.marker debris-pause.txt || return 1 ;;
      platformround) put_verified work/.marker platform-round.txt || return 1 ;;
      riderlist) put_verified work/.marker rider-list.txt || return 1 ;;
      updatelists) put_verified work/.marker update-lists.txt || return 1 ;;
      renderlists) put_verified work/.marker render-lists.txt || return 1 ;;
      clutterwave) put_verified work/.marker clutter-wave.txt || return 1 ;;
      cluttermath) put_verified work/.marker clutter-math.txt || return 1 ;;
      cluttercull) put_verified work/.marker clutter-cull.txt || return 1 ;;
      cluttercontact) put_verified work/.marker clutter-contact.txt || return 1 ;;
      tileempty) put_verified work/.marker tile-empty.txt || return 1 ;;
      componentlocks) put_verified work/.marker component-locks.txt || return 1 ;;
      componentidle) put_verified work/.marker component-idle.txt || return 1 ;;
      fmodloglimit) put_verified work/.marker fmod-log-limit.txt || return 1 ;;
      blackholemesh) put_verified work/.marker blackhole-mesh.txt || return 1 ;;
      defertex) put_verified work/.marker defer-texbind.txt || return 1 ;;
      hireshalf) put_verified work/.marker hires-half.txt || return 1 ;;
      managedtiming) put_verified work/.marker managed-timing.txt || return 1 ;;
      fmodtrace) put_verified work/.marker fmod-trace.txt || return 1 ;;
      passtiming) put_verified work/.marker pass-timing.txt || return 1 ;;
      resolveorder) put_verified work/.marker resolve-order.txt || return 1 ;;
      preload0|preload15|preload20|preload30)
        printf '%s\n' "${tok#preload}" > "$RUN_DIR/fmod-preload-pct.txt"
        put_verified "$RUN_DIR/fmod-preload-pct.txt" fmod-preload-pct.txt || return 1 ;;
      pool56)
        printf '56\n' > "$RUN_DIR/fmod-pool-mb.txt"
        put_verified "$RUN_DIR/fmod-pool-mb.txt" fmod-pool-mb.txt || return 1 ;;
      manageddetail)
        printf 'detail\n' > "$RUN_DIR/managed-timing.txt"
        put_verified "$RUN_DIR/managed-timing.txt" managed-timing.txt || return 1 ;;
      stationary) put_verified work/.marker autoinput-stop-at-level.txt || return 1 ;;
      nativesprites) put_verified work/.marker native-sprites.txt || return 1 ;;
      tilefast) put_verified work/.marker tile-fast.txt || return 1 ;;
      tilereplay|tilestamps)
        printf '%s\n' "${tok#tile}" > "$RUN_DIR/tile-fast.txt"
        put_verified "$RUN_DIR/tile-fast.txt" tile-fast.txt || return 1 ;;
      decorlite) put_verified work/.marker decorative-lite.txt || return 1 ;;
      particlefast) put_verified work/.marker particle-fast.txt || return 1 ;;
      flagfast) put_verified work/.marker flag-fast.txt || return 1 ;;
      spritefast) put_verified work/.marker sprite-fast.txt || return 1 ;;
      spritequeue)
        printf 'queue\n' > "$RUN_DIR/sprite-fast.txt"
        put_verified "$RUN_DIR/sprite-fast.txt" sprite-fast.txt || return 1 ;;
      inlinemath|inlinesprites)
        printf '%s\n' "${tok#inline}" > "$RUN_DIR/jit-sprite-inline.txt"
        put_verified "$RUN_DIR/jit-sprite-inline.txt" jit-sprite-inline.txt || return 1 ;;
      inline100|inline500)
        printf '%s\n' "${tok#inline}" > "$RUN_DIR/jit-inline-limit.txt"
        put_verified "$RUN_DIR/jit-inline-limit.txt" jit-inline-limit.txt || return 1 ;;
      shaderfast|shaderprecision|shaderaggressive)
        printf '%s\n' "${tok#shader}" > "$RUN_DIR/shader-opt.txt"
        put_verified "$RUN_DIR/shader-opt.txt" shader-opt.txt || return 1 ;;
      reserve16|reserve32)
        printf '%s\n' "${tok#reserve}" > "$RUN_DIR/rt-reserve-mb.txt"
        put_verified "$RUN_DIR/rt-reserve-mb.txt" rt-reserve-mb.txt || return 1 ;;
      # lightNN / bloomNN set a render-resolution percentage for that effect.
      # At least one digit is REQUIRED, or these patterns would swallow the cut
      # tokens themselves: "bloom" matches bloom[0-9]* (the * allows zero digits)
      # and "lighting" matches light*. Both would silently stop being cuts.
      light[0-9][0-9]*|bloom[0-9][0-9]*)
        pct="${tok#light}"; pct="${pct#bloom}"
        case "$tok" in light*) f=light-scale.txt ;; *) f=bloom-scale.txt ;; esac
        printf '%s\n' "$pct" > work/.scale
        put_verified work/.scale "$f" || return 1 ;;
      # probeN renders everything into a 1/N corner. A MEASUREMENT, not a config:
      # the image is deliberately wrong, and the point is what happens to the
      # frame time when fragment work drops by N-squared and nothing else does.
      probe2|probe4)
        printf '%s\n' "${tok#probe}" > work/.probe
        put_verified work/.probe probe-viewport.txt || return 1 ;;
      *) cuts="${cuts:+$cuts+}$tok" ;;
    esac
  done
  if [ -n "$cuts" ]; then
    printf '%s\n' "$cuts" > work/.arm
    put_verified work/.arm cut-effects.txt \
      || { say "  $arm: could not write cut marker"; return 1; }
  fi
  if [ "$want_vsync" = 0 ]; then
    put_verified work/.marker no-vsync.txt || return 1
    put_verified "$RUN_DIR/original-settings.celeste" Saves/settings.celeste || return 1
  else
    python3 tools/vita-vsync-settings.py "$RUN_DIR/original-settings.celeste" \
      "$RUN_DIR/vsync-settings.celeste" || return 1
    put_verified "$RUN_DIR/vsync-settings.celeste" Saves/settings.celeste || return 1
  fi
  ARM_CUTS="$cuts"

  bash scripts/vita-launch.sh "$IP" "$TITLE" >/dev/null 2>&1
  say "  $arm: launched, up to ${BUDGET}s"

  local deadline=$((SECONDS + BUDGET)) windows=0 last_windows=-1 last_progress=$SECONDS
  while [ $SECONDS -lt $deadline ]; do
    sleep 25
    if curl -sS --connect-timeout 6 --max-time 45 "ftp://${IP}:1337/$LOG" -o "$tmp.part" 2>/dev/null \
       && [ -s "$tmp.part" ]; then
      mv -f "$tmp.part" "$tmp"
    else
      rm -f "$tmp.part"
      continue
    fi
    windows=$(grep -ac 'GXM: profile' "$tmp" 2>/dev/null || echo 0)
    if [ "$windows" != "$last_windows" ]; then
      last_windows="$windows"
      last_progress=$SECONDS
    elif [ $((SECONDS - last_progress)) -ge 120 ] && grep -qa 'code-write: depth=1 waiters=1' "$tmp"; then
      # The runtime watchdog can keep logging while managed loading is stuck.
      # Healthy map loading sometimes presents no frames for 30s; require two
      # minutes without a new profile window plus the known contention signature.
      say "  $arm: no frame progress for 120s with code-write contention; retrying launch"
      break
    fi
    if grep -qaE '(native-sprites|sprite-fast|tile-fast|decorative-lite|particle-fast|flag-fast|grade-fast|rt-names|barrier-cull|tentacle-math|tentacle-mesh|boss-starfield-math|water-mesh|crystal-debris-budget|crystal-fillers|crystal-borders|crystal-neighbors|static-clouds|starfield-pause|collision-fast|camera-edges|pathfinder-grid|lightning-edges|sine-ease|blackhole-colors|scene-intervals|debris-pause|platform-round|rider-list|update-lists|render-lists|clutter-wave|clutter-math|clutter-cull|clutter-contact|blackhole-mesh|tracker-types|ignorecase-lookups|image-render|crystal-border-render|decal-cull|player-collider|barrier-render|wind-snow|floaty-moves|string-prefix|tilegrid-clip|blur-quality): .*failed|GXM: rt-names failed|\[debug-scene\] failed:' "$tmp" 2>/dev/null; then
      say "  $arm: optimization verification failed"; break
    fi
    if grep -qa 'pathfinder-grid: native setup unavailable' "$tmp" 2>/dev/null; then
      say "  $arm: native pathfinder fell back to managed search"; break
    fi
    if grep -qaE 'FATAL|OutOfMemoryException|CRT exit reached|monovita: faulting on purpose|codeman: sceKernelAllocMemBlockForVM.*failed' "$tmp" 2>/dev/null; then
      say "  $arm: died early"; break
    fi
    # Enough gameplay windows to take a median from.
    if [ "$(python3 tools/autoperf-parse.py "$tmp" --scene "$SCENE" --debug-scene "$DEBUG_SCENE" --arm "$arm" --skip "$SKIP" --count 2>/dev/null || echo 0)" -ge "$WANT" ]; then
      say "  $arm: $WANT $SCENE windows collected"; break
    fi
  done

  local parse_args=(--scene "$SCENE" --debug-scene "$DEBUG_SCENE")
  if [ -n "$DEBUG_INPUT" ]; then parse_args+=(--debug-input); fi
  python3 tools/autoperf-parse.py "$tmp" "${parse_args[@]}" --skip "$SKIP" --arm "$arm" --cuts "$ARM_CUTS" >> "$OUT"
  tail -1 "$OUT" | sed 's/^/  /'
  if [ "${AUTOPERF_CAPTURE:-0}" = 1 ] && [ "$(tail -1 "$OUT" | cut -f2)" = yes ]; then
    # Long option lists can exceed the filesystem's component-length limit.
    # The run directory and sequence already identify the exact arm and retry.
    bash scripts/vita-capture-frame.sh "$IP" "$(basename "$RUN_DIR")-$run_sequence-$attempt" || return 1
  fi
}

# Retry a stalled arm rather than recording a hole.
#
# MEASURED REASON. The code-write lock stall hits roughly 40% of launches (2 of
# 5 arms in the first full matrix), and it stalls during loading, so the arm
# produces no gameplay windows at all. Without retries a six-arm matrix comes
# back with two holes and the comparison is missing exactly the arms that
# happened to be unlucky -- which is indistinguishable, in the results table,
# from an arm that made the game slower.
#
# Only "stalled" and "nodata" are retried. A MISMATCH is a harness bug and
# retrying it would just produce another wrong row.
# One retry, not two. The code-write lock stall is transient and a single retry
# covers it; a deterministic failure is not helped by repetition, and the CDRAM
# arm spent 33 minutes proving that by failing three identical times.
RETRIES="${AUTOPERF_RETRIES:-1}"

# Snapshot before the first mutation; a failed download must not become an
# apparently absent marker. Failed attempts keep separate logs for diagnosis.
recover || exit 1
mkdir -p "$RUN_DIR/original"
listing=$(ftp_list) || exit 1
for name in "${OWNED[@]}"; do
  if printf '%s\n' "$listing" | grep -Fxq "$name"; then
    curl -fsS --connect-timeout 6 --max-time 30 "ftp://${IP}:1337/$DIR/$name" \
      -o "$RUN_DIR/original/$name" || exit 1
  fi
done
curl -fsS --connect-timeout 6 --max-time 30 "ftp://${IP}:1337/$DIR/Saves/settings.celeste" \
  -o "$RUN_DIR/original-settings.celeste" || exit 1
trap restore_config EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

say "autoperf: ${#ARMS[@]} arm(s) against $IP -> $OUT (up to $((RETRIES + 1)) attempt(s) each)"
[ -s "$OUT" ] || printf 'arm\tvalid\tn\tfps\twork_us\tupdate_us\tdraw_us\tdraws\tscenes\n' > "$OUT"
run_sequence=0
for arm in "${ARMS[@]}"; do
  attempt=0
  while :; do
    run_arm "$arm" || { say "  $arm: attempt aborted; refusing to use a stale result"; exit 1; }
    verdict=$(tail -1 "$OUT" | cut -f2)
    case "$verdict" in
      yes) break ;;
      MISMATCH) say "  $arm: invalid configuration; stopping"; exit 1 ;;
    esac
    attempt=$((attempt + 1))
    if [ "$attempt" -gt "$RETRIES" ]; then
      say "  $arm: gave up after $((attempt)) attempt(s) (last: $verdict)"
      break
    fi
    # Drop the failed row so the table holds one row per arm, not one per try.
    sed -i '' -e '$d' "$OUT"
    say "  $arm: $verdict -- retrying ($attempt of $RETRIES)"
  done
done
say "autoperf: done"
echo
column -t -s "$(printf '\t')" "$OUT"
