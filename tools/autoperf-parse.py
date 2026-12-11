#!/usr/bin/env python3
"""Median gameplay frame cost from a launcher.log, as one TSV row.

WHY THE VALIDITY COLUMN EXISTS. Two results in this port were retracted because
the arm that ran was not the arm that was meant to run: a marker written to the
wrong path is silently ineffective, and the run then reproduces the control while
looking like a treatment. So the log must *say* which spec it applied, and a row
whose log does not confirm the requested arm is marked invalid rather than
averaged in. A number that might be measuring the wrong build is worse than a
missing number.

GAMEPLAY IS IDENTIFIED BY THE DRIVER'S "LEVEL" TAG, not by frame shape. Shape
was the first attempt and it is actively misleading here, in two ways that both
bit:

  * With the cut at "scenes >= 5", every arm completed in 105 seconds and
    reported a tidy, consistent 20.3 fps -- all of it the title screen, which
    never entered a level. Consistency across arms is not validity.
  * With the cut at "scenes >= 10", the arm that cut four effects reported NO
    DATA, because removing four passes makes gameplay 10 draws in 5 scenes --
    the title screen's exact shape. A shape filter discards a treatment's data
    in proportion to how well the treatment worked, which is the worst possible
    failure mode for an A/B harness.

So the driver tags each window with LEVEL when it bound a 320x180 gameplay
buffer during it, which only happens inside a level and which no cut can remove.
The shape heuristic survives only to read logs from builds predating the tag.
"""
import argparse
import re, statistics

def windows(text, scene='level', debug_scene=None, arm=None):
    # Builds from before the LEVEL tag have to fall back to the shape heuristic.
    tagged = ('| LEVEL' in text) or ('| not-in-level' in text)
    if 'DONE LOADING' not in text:
        return []
    start = text.index('DONE LOADING')
    if debug_scene:
        ready = re.search(r'\[debug-scene\] ready ([^\r\n]+)$', text[start:], re.MULTILINE)
        if not ready or ready.group(1) != debug_scene:
            return []
        # Exclude loading and earlier rooms, including a partially logged window.
        start += ready.end()
    if scene == 'level' and arm and 'decorlite' in re.split(r'[,+]', arm):
        policy = re.search(r'decorative-lite: (?:applied [^\r\n]*|checked level backdrops;)', text)
        if not policy:
            return []
        start = max(start, policy.end())
    text = text[start:]
    out = []
    for b in re.split(r'GXM: profile ', text)[1:]:
        m = re.match(r'(\d+) frames in (\d+)ms \(([\d.]+) fps\)', b)
        d = re.search(r'(\d+) draws, (\d+) scenes', b)
        w = re.search(r'work (\d+)us/frame', b)
        u = re.search(r'update\(\+wait\) (\d+)us draw (\d+)us', b)
        if not (m and d and w and u):
            continue
        draws, scenes = int(d.group(1)), int(d.group(2))
        if tagged:
            # The driver said, for this window, whether it was in a level -- but
            # it says so on the "GXM: work" line, which is a SEPARATE log line
            # from "GXM: profile". Splitting on the profile marker puts both in
            # the same block, so the tag has to be looked for in the block, not
            # in its first line. Checking only the first line found zero LEVEL
            # windows in a log containing 96 of them, which would have made every
            # arm run its full budget three times and record no data.
            tag = '| LEVEL' if scene == 'level' else '| not-in-level'
            if tag not in b:
                continue
            out.append(dict(fps=float(m.group(3)), work=int(w.group(1)),
                            upd=int(u.group(1)), draw=int(u.group(2)),
                            draws=draws, scenes=scenes))
            continue
        # Gameplay shape: MANY RENDER PASSES. Scene count separates the game's
        # screens far more cleanly than draw count does, and getting this wrong
        # already cost a matrix run: with the threshold at 5 scenes, every arm
        # "completed" in 105 seconds and reported a tidy, consistent 20.3 fps --
        # all of it the title/mountain screen, which never entered a level.
        # Measured shapes in a run that did reach gameplay:
        #
        #     loading            1-14 draws   1-2 scenes
        #     title / mountain  23-32 draws     5 scenes
        #     in a level        31-34 draws    14 scenes   <- the only one wanted
        #
        # So the cut is on scenes, with a wide margin either side of the gap.
        if scene == 'level' and scenes >= 10:
            out.append(dict(fps=float(m.group(3)), work=int(w.group(1)),
                            upd=int(u.group(1)), draw=int(u.group(2)),
                            draws=draws, scenes=scenes))
    return out

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('path')
    parser.add_argument('--arm')
    parser.add_argument('--cuts')
    parser.add_argument('--count', action='store_true')
    parser.add_argument('--scene', choices=('level', 'menu'), default='level')
    parser.add_argument('--debug-scene', default='',
                        help='require this area|mode|checkpoint|room request')
    parser.add_argument('--debug-input', action='store_true',
                        help='require a replay timed from the first gameplay buffer')
    parser.add_argument('--skip', type=int, default=0,
                        help='discard initial settling windows in the requested scene')
    args = parser.parse_args()
    if args.skip < 0:
        parser.error('--skip must be nonnegative')
    path, arm = args.path, args.arm
    # The cut spec the harness actually wrote, which is what the log echoes back.
    # The arm label may also carry pool tokens ("bloom,cdram") that never appear
    # in cut-effects.txt, so validity has to be checked against the cut spec
    # rather than against the label.
    cuts = args.cuts
    try:
        text = open(path, 'rb').read().decode('utf-8', 'replace')
    except OSError:
        text = ''
    ws = windows(text, args.scene, args.debug_scene, arm)[args.skip:]
    if args.count:
        print(len(ws)); return

    # Did the run actually apply the arm we asked for?
    applied = re.search(r"cut-effects\.txt = '([^']*)'", text)
    want = cuts if cuts is not None else (None if arm == 'none' else arm)
    got = applied.group(1) if applied else None
    # Three distinct outcomes, because they call for three different responses
    # and collapsing them into "no" hides which one happened:
    #   yes     -- the requested arm ran and reached gameplay
    #   stalled -- the requested arm ran but never got into a level (the
    #              code-write lock stall does this); rerun it
    #   MISMATCH-- some other arm's marker was in effect; the row is not evidence
    #              about the arm it is labelled with, and must never be compared
    #   nodata  -- the log says nothing; the run did not get far enough to tell
    if got != want:
        valid = 'MISMATCH' if (got is not None or want) else ('yes' if ws else 'nodata')
        if got is None and not want:
            valid = 'yes' if ws else 'nodata'
    else:
        valid = 'yes' if ws else 'stalled'
    if arm is not None and 'DONE LOADING' in text:
        tokens = set(re.split(r'[,+]', arm))
        for token in tokens:
            if re.fullmatch(r'preload\d+', token):
                budget = re.search(r'preload stopped at \d+% of the pool \(budget (\d+)%\)', text)
                if not budget or budget.group(1) != token[7:]:
                    valid = 'MISMATCH'
        if 'pool56' in tokens and 'gave the official module a 56 MB pool' not in text:
            valid = 'MISMATCH'
        sync_states = re.findall(r'GXM: presentation vblank wait=(on|off)', text)
        if 'vsync' in tokens and sync_states[-1:] != ['on']:
            valid = 'MISMATCH'
        for token, echo in (
            ('hireshalf', 'GXM: hires-half.txt present;'),
            ('defertex', 'GXM: defer-texbind.txt present;'),
            ('tiled', 'GXM: rt-tiled.txt present;'),
            ('depthnone', 'GXM: depth-none.txt present;'),
            ('passtiming', 'GXM: pass-timing enabled;'),
            ('resolveorder', 'GXM: resolve-order enabled;'),
        ):
            if (token in tokens) != (echo in text):
                valid = 'MISMATCH'
        probe = re.search(r'GXM: probe-viewport.txt = (\d+);', text)
        want_probe = 4 if 'probe4' in tokens else 2 if 'probe2' in tokens else 1
        if (int(probe.group(1)) if probe else 1) != want_probe:
            valid = 'MISMATCH'
        shader = re.search(r'GXM: shader-opt = (\w+)', text)
        inline = re.search(r'JIT inline limit: (\d+)', text)
        want_inline = 500 if 'inline500' in tokens else 100 if 'inline100' in tokens else 20
        if (int(inline.group(1)) if inline else 20) != want_inline:
            valid = 'MISMATCH'
        sprite_inline = re.search(r'sprite-inline: mode=(\w+)', text)
        want_sprite_inline = ('sprites' if 'inlinesprites' in tokens else
                              'math' if 'inlinemath' in tokens else 'off')
        if (sprite_inline.group(1) if sprite_inline else 'off') != want_sprite_inline:
            valid = 'MISMATCH'
        # The compiled Draw (compiled-hooks.txt) always queues in place.
        sprite_mode = 'compiled' if 'compiled' in tokens else 'queue' if 'spritequeue' in tokens else None
        if sprite_mode is not None and ('sprite-fast: mode=' + sprite_mode) not in text:
            valid = 'MISMATCH'
        if sprite_mode is None and 'sprite-fast: mode=queue' in text:
            valid = 'MISMATCH'
        if ('compiled' in tokens) != ('image-render: compiled Image.Render enabled' in text):
            valid = 'MISMATCH'
        if ('decalcull' in tokens) != ('decal-cull: off-screen decals skipped' in text):
            valid = 'MISMATCH'
        # The atlas is only built once a crystal outline is drawn; the switch is what the arm sets.
        if ('silhouette' in tokens) != ('one-sprite silhouettes enabled' in text):
            valid = 'MISMATCH'
        if bool({'gxmthread', 'gxmthread12', 'gxmthreadhi', 'gxmthread12hi'} & tokens) != ('gxm-thread: GXM context driven from a worker thread' in text):
            valid = 'MISMATCH'
        if ('tilereplay' in tokens) != ('tile-fast: mode=replay' in text):
            valid = 'MISMATCH'
        if ('tilestamps' in tokens) != ('tile-fast: mode=stamps' in text):
            valid = 'MISMATCH'
        want_shader = ('aggressive' if 'shaderaggressive' in tokens else
                       'precision' if 'shaderprecision' in tokens else
                       'fast' if 'shaderfast' in tokens else 'default')
        if (shader.group(1) if shader else 'default') != want_shader:
            valid = 'MISMATCH'
        reserve = re.search(r'GXM: rt-reserve-mb = (\d+);', text)
        want_reserve = 32 if 'reserve32' in tokens else 16 if 'reserve16' in tokens else 0
        if (int(reserve.group(1)) if reserve else 0) != want_reserve:
            valid = 'MISMATCH'
        for token, echo in (
            ('managedtiming', 'managed-timing: coarse call instrumentation enabled;'),
            ('cdram', 'GXM: rt-cdram.txt present;'),
            ('nativesprites', 'native-sprites: vertex generator enabled;'),
            ('spritefast', 'sprite-fast: two scaled Draw wrappers enabled;'),
            ('tilefast', 'tile-fast: segment renderer enabled;'),
            ('decorlite', 'decorative-lite: enabled;'),
            ('particlefast', 'particle-fast: active-slot renderer enabled;'),
            ('flagfast', 'flag-fast: shared wind update enabled;'),
            ('gradefast', 'grade-fast: source-resolution grading enabled;'),
            ('rtnames', 'rt-names: named render-target scopes enabled;'),
            ('barriercull', 'barrier-cull: off-screen decorative particle culling enabled;'),
            ('tentaclemath', 'tentacle-math: cached segment powers enabled;'),
            ('tentaclemesh', 'tentacle-mesh: mesh snapshots enabled;'),
            ('bossstarfield', 'boss-starfield-math: settled star headings reused exactly;'),
            ('watermesh', 'water-mesh: mesh snapshots enabled;'),
            ('watermesh', 'water-mesh: snapshot renderer enabled;'),
            ('crystalbudget', 'crystal-debris-budget: Reflection fall fragment budget enabled;'),
            ('spriteangles', 'sprite-fast: exact quarter-turn trig reused'),
            ('crystalfillers', 'crystal-fillers: connector render identities registered; reference and post-install checks passed'),
            ('crystalfillers', 'crystal-fillers: connector render culling installed'),
            ('crystalfillers', 'crystal-borders: render-only children omit empty updates; reference and post-install checks passed'),
            ('staticclouds', 'static-clouds: static parallax clouds omit empty updates; reference and post-install checks passed'),
            ('crystalneighbors', 'crystal-neighbors: distant connector pairs skip square roots'),
            ('crystalgeometry', 'crystal-fillers: fixed local connector geometry captured'),
            ('starfieldpause', 'starfield-pause: hidden backdrop animation pause enabled;'),
            ('collisionfast', 'collision-fast: hitbox pair checks enabled;'),
            ('collisionfast', 'collision-fast: hitbox offset checks enabled;'),
            ('cameraedges', 'camera-edges: Left; reference and post-install checks passed'),
            ('cameraedges', 'camera-edges: Right; reference and post-install checks passed'),
            ('cameraedges', 'camera-edges: Top; reference and post-install checks passed'),
            ('cameraedges', 'camera-edges: Bottom; reference and post-install checks passed'),
            ('lightningedges', 'lightning-edges: visibility scan deferral enabled;'),
            ('sineease', 'sine-ease: endpoint cache enabled;'),
            ('blackholecolors', 'blackhole-colors: colour table cache enabled;'),
            ('sceneintervals', 'scene-intervals: exact timer floor enabled;'),
            ('debrispause', 'debris-pause: stationary offscreen animation pause enabled;'),
            ('platformround', 'platform-round: horizontal pixel rounding enabled;'),
            ('platformround', 'platform-round: vertical pixel rounding enabled;'),
            ('riderlist', 'rider-list: solid actor scan enabled;'),
            ('riderlist', 'rider-list: jump-through actor scan enabled;'),
            ('cluttercull', 'clutter-cull: offscreen image culling enabled;'),
            ('cluttercull', 'clutter-cull: offscreen decorative pause enabled;'),
            ('componentlocks', 'component-locks: empty queue lock changes inlined'),
            ('tileempty', 'tile-empty: empty camera clips bypass the replay cache'),
            ('cluttercontact', 'clutter-contact: enclosed contact checks skipped;'),
            ('fmodloglimit', 'fmod-log-limit: repeated missing layer errors throttled'),
            ('componentidle', 'component-idle: empty and inactive updates enabled'),
            ('cluttermath', 'clutter-math: bounded sine approximation enabled;'),
            ('clutterwave', 'clutter-wave: exact sine cache enabled;'),
            ('renderlists', 'render-lists: entity iteration enabled;'),
            ('renderlists', 'render-lists: component iteration enabled;'),
            ('updatelists', 'update-lists: entity iteration enabled;'),
            ('updatelists', 'update-lists: component iteration enabled;'),
            ('blackholemesh', 'blackhole-mesh: snapshot renderer enabled;'),
            ('blackholemesh', 'blackhole-mesh: geometry deferral enabled;'),
            ('tentaclemesh', 'tentacle-mesh: snapshot renderer enabled;'),
            ('blur5', 'blur-quality: five-sample technique enabled;'),
        ):
            expected = (token in tokens or (token == 'managedtiming' and 'manageddetail' in tokens)
                        or (token == 'spritefast' and 'spritequeue' in tokens)
                        or (token == 'tilefast' and
                            bool({'tilereplay', 'tilestamps'} & tokens)))
            if expected != (echo in text):
                valid = 'MISMATCH'
        if ('manageddetail' in tokens) != ('managed-timing: entity/backdrop detail enabled' in text):
            valid = 'MISMATCH'
        if args.scene == 'level' and 'decorlite' in tokens:
            if ('decorative-lite: applied ' not in text and
                    'decorative-lite: checked level backdrops;' not in text):
                valid = 'MISMATCH'
        if ws and args.scene == 'level' and 'gradefast' in tokens:
            if 'grade-fast: source-resolution grading applied;' not in text:
                valid = 'MISMATCH'
        if ws and args.scene == 'level' and 'rtnames' in tokens:
            if ('GXM: named target TempA(bloom); 320x180 at ' not in text or
                    'GXM: named target TempB(bloom); 320x180 at ' not in text or
                    'GXM: rt-names failed' in text):
                valid = 'MISMATCH'
        if ws and args.scene == 'level' and 'stationary' in tokens and not args.debug_scene:
            if 'autoinput: stopped at first gameplay buffer;' not in text:
                valid = 'MISMATCH'
        if want and re.search(r'cut-effects: [^\n]*(?:not found|could not compile)', text):
            valid = 'MISMATCH'
    if args.debug_scene:
        relative_input = 'autoinput: level-relative replay started;' in text
        if ws and relative_input != args.debug_input:
            valid = 'MISMATCH'
        requests = re.findall(r'\[debug-scene\] requested ([^\r\n]+)$', text, re.MULTILINE)
        if (requests or ws) and requests != [args.debug_scene]:
            valid = 'MISMATCH'
        rooms = re.findall(r'\[debug-scene\] state room=(\S+)', text)
        wanted_room = args.debug_scene.split('|')[-1]
        # A movement soak may cross room boundaries. Its first room still has
        # to match the request; stationary comparisons must stay in that room.
        if ((not args.debug_input and len(set(rooms)) > 1) or
                (wanted_room and rooms and rooms[0] != wanted_room)):
            valid = 'MISMATCH'
        if '[debug-scene] failed:' in text:
            valid = 'MISMATCH'
    if 'autoinput: physical input detected;' in text:
        valid = 'INPUT'
    if re.search(r'(?:native-sprites|sprite-fast|tile-fast|decorative-lite|particle-fast|flag-fast|grade-fast|rt-names|barrier-cull|tentacle-math|tentacle-mesh|boss-starfield-math|water-mesh|crystal-debris-budget|crystal-fillers|crystal-borders|crystal-neighbors|static-clouds|starfield-pause|collision-fast|lightning-edges|sine-ease|blackhole-colors|scene-intervals|debris-pause|platform-round|rider-list|update-lists|render-lists|clutter-wave|clutter-math|clutter-cull|clutter-contact|blackhole-mesh|blur-quality): [^\n]*failed', text):
        valid = 'MISMATCH'
    if re.search(r'FATAL|OutOfMemoryException|CRT exit reached|monovita: faulting on purpose|'
                 r'codeman: sceKernelAllocMemBlockForVM[^\n]*failed', text):
        # A soak can produce many good windows before dying. Those windows do
        # not make the entire run successful.
        valid = 'CRASH'
    if re.search(r'GXM: (?:sceGxm(?:Draw|BeginScene|EndScene) failed|refusing scene)', text):
        # Dropped GPU work can raise FPS while leaving the image incomplete.
        valid = 'RENDER'
    if not ws:
        print(f"{arm or '?'}\t{valid}\t0\t-\t-\t-\t-\t-\t-")
        return
    med = lambda k: int(statistics.median(w[k] for w in ws))
    print(f"{arm or '?'}\t{valid}\t{len(ws)}\t"
          f"{statistics.median(w['fps'] for w in ws):.1f}\t"
          f"{med('work')}\t{med('upd')}\t{med('draw')}\t{med('draws')}\t{med('scenes')}")

if __name__ == '__main__':
    main()
