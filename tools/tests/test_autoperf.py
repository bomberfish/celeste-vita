"""Host checks for measurement selection and device configuration restoration."""
import importlib.util
import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile
import unittest
from urllib.parse import urlparse

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location('autoperf', ROOT / 'tools/autoperf-parse.py')
perf = importlib.util.module_from_spec(spec)
spec.loader.exec_module(perf)


def window(tag, fps=30):
    return (f'GXM: profile 60 frames in 2000ms ({fps:.1f} fps) -- per frame: '
            '33333us total, finish 0us x0, swap 13000us, driver 300us, '
            'other 20030us; 24 draws, 5 scenes, 0 rejected\n'
            'GXM: work 20333us/frame | update(+wait) 10000us draw 23333us '
            f'| {tag}\n')


def mock_tool(tool, args):
    """Model file transfers and launches, with no network or actual sleeps."""
    remote = Path(os.environ['AUTOPERF_TEST_REMOTE'])
    if tool == 'sleep':
        return 0
    if tool == 'nc':
        command = sys.stdin.read().strip()
        if command.startswith('launch '):
            expected_session = os.environ.get('AUTOPERF_DEBUG_SESSION')
            if expected_session:
                assert (remote / 'debug-session.xml').read_bytes() == Path(expected_session).read_bytes()
            else:
                assert not (remote / 'debug-session.xml').exists()
            text = ''
            saved_vsync = b'<VSync>true</VSync>' in (remote / 'settings.celeste').read_bytes()
            text += 'GXM: presentation vblank wait=' + ('off' if (remote / 'no-vsync.txt').exists() or not saved_vsync else 'on') + '\n'
            for marker in ('hires-half', 'defer-texbind'):
                if (remote / (marker + '.txt')).exists():
                    text += f'GXM: {marker}.txt present; enabled\n'
            if (remote / 'shader-opt.txt').exists():
                text += 'GXM: shader-opt = ' + (remote / 'shader-opt.txt').read_text()
            if (remote / 'flag-fast.txt').exists():
                text += 'flag-fast: shared wind update enabled;\n'
            if (remote / 'cut-effects.txt').exists():
                cuts = (remote / 'cut-effects.txt').read_text().strip()
                text += f"cut-effects.txt = '{cuts}'\n"
            text += 'DONE LOADING\n' + window('not-in-level') * 3
            if (remote / 'debug-scene.txt').exists():
                if (remote / 'autoinput.txt').exists() and not (remote / 'autoinput-from-level.txt').exists():
                    raise RuntimeError('Debug benchmark must not install menu input')
                if (remote / 'autoinput-from-level.txt').exists():
                    text += 'autoinput: level-relative replay started; t=0 at first gameplay buffer\n'
                request = (remote / 'debug-scene.txt').read_text().strip()
                text += f'[debug-scene] requested {request}\n'
                text += f'[debug-scene] ready {request}\n'
                text += '[debug-scene] state room=6 deaths=0\n' + window('LEVEL', 55) * 3
            (remote / 'launcher.log').write_text(text)
        return 0
    if tool == 'curl':
        url = next(arg for arg in args if arg.startswith('ftp://'))
        name = Path(urlparse(url).path).name
        data = b''
        if '-Q' in args:
            command = args[args.index('-Q') + 1].lstrip('-')
            (remote / Path(command.split(' ', 1)[1]).name).unlink(missing_ok=True)
        elif '-T' in args:
            source = Path(args[args.index('-T') + 1])
            if name == os.environ.get('AUTOPERF_TEST_FAIL_UPLOAD'):
                # Simulate a successful transfer that stored the wrong bytes.
                (remote / name).write_bytes(b'corrupted')
            else:
                (remote / name).write_bytes(source.read_bytes())
        elif url.endswith('/'):
            data = ''.join(p.name + '\r\n' for p in sorted(remote.iterdir())).encode()
        elif (remote / name).exists():
            data = (remote / name).read_bytes()
        else:
            return 78
        if '-o' in args:
            Path(args[args.index('-o') + 1]).write_bytes(data)
        else:
            sys.stdout.buffer.write(data)
        return 0
    raise ValueError(tool)


class ParserTests(unittest.TestCase):
    def test_windows_wait_for_decorative_policy(self):
        before = 'DONE LOADING\n' + window('LEVEL', 60) * 5
        self.assertEqual(perf.windows(before, arm='decorlite'), [])
        text = before + 'decorative-lite: checked level backdrops;\n' + window('LEVEL', 24) * 3
        self.assertEqual([row['fps'] for row in perf.windows(text, arm='decorlite')], [24] * 3)
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            log.write_text(text)
            count = subprocess.check_output(
                [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                 str(log), '--arm', 'decorlite', '--skip', '1', '--count'], text=True)
            self.assertEqual(count.strip(), '2')

    def test_named_targets_require_both_bloom_allocations(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for count in range(3):
                evidence = 'rt-names: named render-target scopes enabled;\n'
                for name in ('TempA', 'TempB')[:count]:
                    evidence += f'GXM: named target {name}(bloom); 320x180 at 50%\n'
                log.write_text(evidence + 'DONE LOADING\n' + window('LEVEL'))
                row = subprocess.check_output(
                    [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                     str(log), '--arm', 'rtnames', '--cuts', ''], text=True)
                self.assertEqual(row.split('\t')[1], 'yes' if count == 2 else 'MISMATCH')

    def test_grading_requires_an_applied_prepass(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for applied in (False, True):
                log.write_text('grade-fast: source-resolution grading enabled;\n'
                               + ('grade-fast: source-resolution grading applied;\n' if applied else '')
                               + 'DONE LOADING\n' + window('LEVEL'))
                row = subprocess.check_output(
                    [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                     str(log), '--arm', 'gradefast', '--cuts', ''], text=True)
                self.assertEqual(row.split('\t')[1], 'yes' if applied else 'MISMATCH')

    def test_renderer_experiments_require_matching_evidence(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for arm, evidence in (
                ('shaderaggressive', 'GXM: shader-opt = aggressive'),
                ('tilestamps', 'tile-fast: mode=stamps\n'
                               'tile-fast: segment renderer enabled;'),
                ('tiled', 'GXM: rt-tiled.txt present;'),
                ('depthnone', 'GXM: depth-none.txt present;'),
                ('passtiming', 'GXM: pass-timing enabled;'),
                ('resolveorder', 'GXM: resolve-order enabled;'),
                ('probe2', 'GXM: probe-viewport.txt = 2;'),
                ('probe4', 'GXM: probe-viewport.txt = 4;'),
                ('barriercull', 'barrier-cull: off-screen decorative particle culling enabled;'),
                ('tentaclemath', 'tentacle-math: cached segment powers enabled;'),
                ('starfieldpause', 'starfield-pause: hidden backdrop animation pause enabled;'),
                ('collisionfast', 'collision-fast: hitbox pair checks enabled;\n'
                                  'collision-fast: hitbox offset checks enabled;'),
                ('cameraedges', '\n'.join('camera-edges: ' + edge +
                                         '; reference and post-install checks passed'
                                         for edge in ('Left', 'Right', 'Top', 'Bottom'))),
                ('lightningedges', 'lightning-edges: visibility scan deferral enabled;'),
                ('sineease', 'sine-ease: endpoint cache enabled;'),
                ('blackholecolors', 'blackhole-colors: colour table cache enabled;'),
                ('sceneintervals', 'scene-intervals: exact timer floor enabled;'),
                ('debrispause', 'debris-pause: stationary offscreen animation pause enabled;'),
                ('platformround', 'platform-round: horizontal pixel rounding enabled;\n'
                                  'platform-round: vertical pixel rounding enabled;'),
                ('riderlist', 'rider-list: solid actor scan enabled;\n'
                              'rider-list: jump-through actor scan enabled;'),
                ('cluttercull', 'clutter-cull: offscreen image culling enabled;\n'
                                'clutter-cull: offscreen decorative pause enabled;'),
                ('componentlocks', 'component-locks: empty queue lock changes inlined'),
                ('tileempty', 'tile-empty: empty camera clips bypass the replay cache'),
                ('cluttercontact', 'clutter-contact: enclosed contact checks skipped;'),
                ('fmodloglimit', 'fmod-log-limit: repeated missing layer errors throttled'),
                ('componentidle', 'component-idle: empty and inactive updates enabled'),
                ('cluttermath', 'clutter-math: bounded sine approximation enabled;'),
                ('clutterwave', 'clutter-wave: exact sine cache enabled;'),
                ('renderlists', 'render-lists: entity iteration enabled;\n'
                                'render-lists: component iteration enabled;'),
                ('updatelists', 'update-lists: entity iteration enabled;\n'
                                'update-lists: component iteration enabled;'),
                ('blackholemesh', 'blackhole-mesh: snapshot renderer enabled;\n'
                                 'blackhole-mesh: geometry deferral enabled;'),
                ('bossstarfield', 'boss-starfield-math: settled star headings reused exactly;'),
                ('watermesh', 'water-mesh: snapshot renderer enabled;\n'
                              'water-mesh: mesh snapshots enabled;'),
                ('crystalbudget', 'crystal-debris-budget: Reflection fall fragment budget enabled;'),
                ('spriteangles', 'sprite-fast: exact quarter-turn trig reused'),
                ('crystalfillers', 'crystal-fillers: connector render identities registered; reference and post-install checks passed\n'
                                   'crystal-fillers: connector render culling installed\n'
                                   'crystal-borders: render-only children omit empty updates; reference and post-install checks passed'),
                ('staticclouds', 'static-clouds: static parallax clouds omit empty updates; reference and post-install checks passed'),
                ('crystalneighbors', 'crystal-neighbors: distant connector pairs skip square roots'),
                ('crystalgeometry', 'crystal-fillers: fixed local connector geometry captured'),
                ('tentaclemesh', 'tentacle-mesh: snapshot renderer enabled;\n'
                                 'tentacle-mesh: mesh snapshots enabled;'),
            ):
                for actual in (evidence, ''):
                    for requested in (arm, 'none'):
                        with self.subTest(arm=arm, actual=actual, requested=requested):
                            log.write_text(actual + '\nDONE LOADING\n' + window('LEVEL'))
                            row = subprocess.check_output(
                                [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                                 str(log), '--arm', requested, '--cuts', ''], text=True)
                            matches = (requested == arm) == bool(actual)
                            self.assertEqual(row.split('\t')[1], 'yes' if matches else 'MISMATCH')

    def test_camera_requires_all_edges(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for missing in ('Left', 'Right', 'Top', 'Bottom'):
                evidence = '\n'.join('camera-edges: ' + edge +
                                     '; reference and post-install checks passed'
                                     for edge in ('Left', 'Right', 'Top', 'Bottom')
                                     if edge != missing)
                log.write_text(evidence + '\nDONE LOADING\n' + window('LEVEL'))
                row = subprocess.check_output(
                    [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                     str(log), '--arm', 'cameraedges', '--cuts', ''], text=True)
                self.assertEqual(row.split('\t')[1], 'MISMATCH')

    def test_crystal_fillers_require_all_hooks(self):
        required = (
            'crystal-fillers: connector render identities registered; reference and post-install checks passed',
            'crystal-fillers: connector render culling installed',
            'crystal-borders: render-only children omit empty updates; reference and post-install checks passed',
        )
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for missing in required:
                log.write_text('\n'.join(line for line in required if line != missing) +
                               '\nDONE LOADING\n' + window('LEVEL'))
                row = subprocess.check_output(
                    [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                     str(log), '--arm', 'crystalfillers', '--cuts', ''], text=True)
                self.assertEqual(row.split('\t')[1], 'MISMATCH')

    def test_collision_requires_both_patches(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for evidence in ('collision-fast: hitbox pair checks enabled;',
                             'collision-fast: hitbox offset checks enabled;'):
                log.write_text(evidence + '\nDONE LOADING\n' + window('LEVEL'))
                row = subprocess.check_output(
                    [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                     str(log), '--arm', 'collisionfast', '--cuts', ''], text=True)
                self.assertEqual(row.split('\t')[1], 'MISMATCH')

    def test_mesh_requires_both_patches(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for evidence in ('tentacle-mesh: snapshot renderer enabled;',
                             'tentacle-mesh: mesh snapshots enabled;'):
                log.write_text(evidence + '\nDONE LOADING\n' + window('LEVEL'))
                row = subprocess.check_output(
                    [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                     str(log), '--arm', 'tentaclemesh', '--cuts', ''], text=True)
                self.assertEqual(row.split('\t')[1], 'MISMATCH')

    def test_dropped_gpu_work_invalidates_fps(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for failure in ('sceGxmDraw failed', 'sceGxmBeginScene failed',
                            'sceGxmEndScene failed', 'refusing scene 9'):
                log.write_text('DONE LOADING\n' + window('LEVEL', 60) + 'GXM: ' + failure)
                row = subprocess.check_output(
                    [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                     str(log), '--arm', 'none', '--cuts', ''], text=True)
                self.assertEqual(row.split('\t')[1], 'RENDER')

    def test_audio_budgets_require_matching_evidence(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for arm, evidence, expected in [
                ('preload15', 'fmod: preload stopped at 15% of the pool (budget 15%)', 'yes'),
                ('preload15', 'fmod: preload stopped at 30% of the pool (budget 30%)', 'MISMATCH'),
                ('preload0', '', 'MISMATCH'),
                ('pool56', 'fmod: gave the official module a 48 MB pool', 'MISMATCH'),
                ('pool56', 'fmod: gave the official module a 56 MB pool', 'yes'),
            ]:
                with self.subTest(arm=arm, evidence=evidence):
                    log.write_text(evidence + '\nDONE LOADING\n' + window('LEVEL'))
                    row = subprocess.check_output(
                        [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                         str(log), '--arm', arm, '--cuts', ''], text=True)
                    self.assertEqual(row.split('\t')[1], expected)

    def test_debug_scene_waits_for_the_requested_room(self):
        request = '1|0|6|6'
        log = 'DONE LOADING\n' + window('LEVEL', 12)
        self.assertEqual(perf.windows(log, debug_scene=request), [])
        log += '[celeste-vita] runtime: game: [debug-scene] ready 1|0|6|6\n'
        log += window('LEVEL', 55)
        self.assertEqual([w['fps'] for w in perf.windows(log, debug_scene=request)], [55])
        self.assertEqual(perf.windows(log, debug_scene='1|0|9b|9b'), [])

    def test_debug_scene_rejects_navigation_and_failed_loading(self):
        request = '1|0|6|6'
        log = ('DONE LOADING\n'
               '[celeste-vita] runtime: game: [debug-scene] requested 1|0|6|6\n'
               '[celeste-vita] runtime: game: [debug-scene] ready 1|0|6|6\n'
               '[celeste-vita] runtime: game: [debug-scene] state room=6 deaths=0\n')
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            path = Path(tmp) / 'run.log'
            command = [sys.executable, str(ROOT / 'tools/autoperf-parse.py'), str(path),
                       '--arm', 'stationary', '--cuts', '', '--debug-scene', request]
            for extra, expected in [
                ('', 'yes'),
                ('[debug-scene] state room=7 deaths=0\n', 'MISMATCH'),
                ('[debug-scene] failed: Room does not exist\n', 'MISMATCH'),
                ('autoinput: physical input detected; discard\n', 'INPUT'),
            ]:
                path.write_text(log + window('LEVEL', 55) + extra)
                row = subprocess.check_output(command, text=True)
                self.assertEqual(row.split('\t')[1], expected)

    def test_vsync_must_remain_enabled_after_device_reset(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            log.write_text('GXM: presentation vblank wait=on\n'
                           'GXM: presentation vblank wait=off\nDONE LOADING\n' + window('LEVEL'))
            row = subprocess.check_output(
                [sys.executable, str(ROOT / 'tools/autoperf-parse.py'), str(log),
                 '--cuts', '', '--arm', 'vsync'], text=True)
            self.assertEqual(row.split('\t')[1], 'MISMATCH')

    def test_debug_motion_allows_transitions_but_requires_the_start_room(self):
        request = '1|0|6|6'
        prefix = ('DONE LOADING\n'
                  'autoinput: level-relative replay started;\n'
                  f'[debug-scene] requested {request}\n'
                  f'[debug-scene] ready {request}\n')
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            path = Path(tmp) / 'run.log'
            command = [sys.executable, str(ROOT / 'tools/autoperf-parse.py'), str(path),
                       '--arm', 'none', '--cuts', '', '--debug-scene', request,
                       '--debug-input']
            for start_room, expected in [('6', 'yes'), ('7', 'MISMATCH')]:
                path.write_text(prefix + f'[debug-scene] state room={start_room} deaths=0\n' +
                                window('LEVEL') + '[debug-scene] state room=7 deaths=0\n' +
                                window('LEVEL'))
                row = subprocess.check_output(command, text=True)
                self.assertEqual(row.split('\t')[1], expected)

    def test_vsync_setting_preserves_other_xml_bytes_and_rejects_ambiguity(self):
        helper_spec = importlib.util.spec_from_file_location('vsync_settings', ROOT / 'tools/vita-vsync-settings.py')
        helper = importlib.util.module_from_spec(helper_spec)
        helper_spec.loader.exec_module(helper)
        original = b'<?xml version="1.0"?>\r\n<Settings><!--false--><VSync> false </VSync><MusicVolume>7</MusicVolume></Settings>\r\n'
        self.assertEqual(helper.enable(original), original.replace(b'> false <', b'> true <'))
        for data in (b'<Settings/>', b'<Settings><VSync>false</VSync><VSync>true</VSync></Settings>'):
            with self.assertRaises(ValueError):
                helper.enable(data)

    def test_crash_after_valid_windows_invalidates_the_run(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for failure in ('mono FATAL runtime failure',
                            "monovita: faulting on purpose at the caller's request",
                            'monovita: codeman: sceKernelAllocMemBlockForVM(4194304) failed: 0x80024302'):
                log.write_text('DONE LOADING\n' + window('LEVEL') * 12 + failure + '\n')
                row = subprocess.check_output(
                    [sys.executable, str(ROOT / 'tools/autoperf-parse.py'), str(log),
                     '--cuts', '', '--arm', 'none'], text=True)
                self.assertEqual(row.split('\t')[1], 'CRASH')

    def test_runtime_optimization_failure_invalidates_prior_windows(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for name in ('collision-fast', 'lightning-edges', 'sine-ease',
                         'blackhole-colors', 'scene-intervals', 'debris-pause', 'platform-round', 'rider-list', 'update-lists', 'blackhole-mesh', 'clutter-contact', 'clutter-math'):
                log.write_text('DONE LOADING\n' + window('LEVEL') * 12 +
                               name + ': verification failed\n')
                row = subprocess.check_output(
                    [sys.executable, str(ROOT / 'tools/autoperf-parse.py'), str(log),
                     '--cuts', '', '--arm', 'none'], text=True)
                self.assertEqual(row.split('\t')[1], 'MISMATCH')

    def test_decorative_reduction_requires_runtime_application(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for evidence in ('', 'decorative-lite: applied StarsBG trails 8 -> 4;\n',
                             'decorative-lite: checked level backdrops;\n'):
                log.write_text('decorative-lite: enabled; trails=4 dream-stars=38 stardust=38\n'
                               + evidence
                               + 'DONE LOADING\n' + window('LEVEL'))
                for arm in ('none', 'decorlite'):
                    row = subprocess.check_output(
                        [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                         str(log), '--cuts', '', '--arm', arm], text=True)
                    self.assertEqual(row.split('\t')[1],
                                     'yes' if evidence and arm == 'decorlite' else 'MISMATCH')

    def test_targeted_inline_mode_must_match_the_arm(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for mode in ('math', 'sprites'):
                log.write_text(f'sprite-inline: mode={mode} vector=10 mtexture=0 spritebatch=0\n'
                               'DONE LOADING\n' + window('LEVEL'))
                command = [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                           str(log), '--cuts', '', '--arm']
                for arm in ('none', 'inlinemath', 'inlinesprites'):
                    row = subprocess.check_output(command + [arm], text=True)
                    self.assertEqual(row.split('\t')[1],
                                     'yes' if arm == 'inline' + mode else 'MISMATCH')

    def test_physical_input_invalidates_replay_and_menu_profiles(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            for scene, tag in (('level', 'LEVEL'), ('menu', 'not-in-level')):
                log.write_text('DONE LOADING\n' + window(tag) +
                               'autoinput: physical input detected; discard this benchmark run\n')
                row = subprocess.check_output(
                    [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                     str(log), '--cuts', '', '--arm', 'none', '--scene', scene], text=True)
                self.assertEqual(row.split('\t')[1], 'INPUT')

    def test_loading_is_never_a_menu_measurement(self):
        self.assertEqual(perf.windows(window('not-in-level', 60), 'menu'), [])

    def test_scene_tags_separate_menu_from_reduced_gameplay(self):
        log = window('not-in-level', 60) + 'DONE LOADING\n'
        log += window('not-in-level', 28) + window('LEVEL', 40)
        self.assertEqual([w['fps'] for w in perf.windows(log, 'menu')], [28])
        self.assertEqual([w['fps'] for w in perf.windows(log)], [40])

    def test_stale_hud_marker_is_not_a_valid_control(self):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            log = Path(tmp) / 'run.log'
            log.write_text('GXM: hires-half.txt present; enabled\n'
                           'DONE LOADING\n' + window('LEVEL'))
            command = [sys.executable, str(ROOT / 'tools/autoperf-parse.py'),
                       str(log), '--cuts', '']
            row = subprocess.check_output(command + ['--arm', 'none'], text=True)
            self.assertEqual(row.split('\t')[1], 'MISMATCH')
            row = subprocess.check_output(command + ['--arm', 'hireshalf'], text=True)
            self.assertEqual(row.split('\t')[1], 'yes')
            row = subprocess.check_output(command + ['--count', '--skip', '1'], text=True)
            self.assertEqual(row.strip(), '0')


class HarnessTests(unittest.TestCase):
    def test_play_config_cleans_diagnostics_and_failed_apply_restores(self):
        for fail in (False, True):
            with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
                tmp = Path(tmp)
                remote = tmp / 'remote'
                remote.mkdir()
                originals = {'graphics.cfg': b'preset=0\nbloom=0\nlighting=0\n',
                             'settings.celeste': b'<Settings><VSync>false</VSync><MusicVolume>7</MusicVolume></Settings>',
                             'fmod-trace.txt': b'', 'autoinput.txt': b'scripted input',
                             'no-vsync.txt': b'', 'unrelated.txt': b'preserve'}
                for name, data in originals.items():
                    (remote / name).write_bytes(data)
                mocks = tmp / 'bin'
                mocks.mkdir()
                for tool in ('curl', 'nc'):
                    executable = mocks / tool
                    executable.write_text('#!/bin/sh\nexec ' + shlex.join(
                        [sys.executable, str(Path(__file__).resolve()), '--mock', tool]) + ' "$@"\n')
                    executable.chmod(0o755)
                env = dict(os.environ, PATH=str(mocks) + os.pathsep + os.environ['PATH'],
                           AUTOPERF_TEST_REMOTE=str(remote))
                if fail:
                    env['AUTOPERF_TEST_FAIL_UPLOAD'] = 'profile.txt'
                result = subprocess.run(['bash', 'scripts/vita-perf-config.sh', 'fixture',
                                         'measure' if fail else 'ship'], cwd=ROOT, env=env,
                                        capture_output=True, text=True, timeout=30)
                self.assertEqual(result.returncode, 1 if fail else 0, result.stdout + result.stderr)
                actual = {p.name: p.read_bytes() for p in remote.iterdir()}
                if fail:
                    self.assertEqual(actual, originals)
                else:
                    settings = dict(line.split('=') for line in actual['graphics.cfg'].decode().splitlines())
                    for effect in ('bloom', 'lighting', 'backdrops', 'displacement'):
                        self.assertEqual(settings[effect], '1')
                    for marker in ('autoinput.txt', 'fmod-trace.txt', 'profile.txt', 'no-vsync.txt'):
                        self.assertNotIn(marker, actual)
                    self.assertEqual(actual['unrelated.txt'], originals['unrelated.txt'])
                    self.assertEqual(actual['settings.celeste'], originals['settings.celeste'].replace(b'false', b'true'))

    def run_harness(self, fail_upload=False, debug_scene=False, debug_input=False,
                    debug_session=False):
        with tempfile.TemporaryDirectory(dir=ROOT / 'work') as tmp:
            tmp = Path(tmp)
            remote = tmp / 'remote'
            remote.mkdir()
            originals = {'hires-half.txt': b'', 'graphics.cfg': b'preset=3\nbloom=0\n',
                         'settings.celeste': b'<Settings><VSync>false</VSync><MusicVolume>7</MusicVolume></Settings>',
                         'defer-texbind.txt': b'keep exact bytes\n',
                         'debug-session.xml': b'original saved-session fixture',
                         'unrelated.txt': b'leave this file alone'}
            if debug_scene:
                originals['debug-scene.txt'] = b'2|0|3|3\n'
            for name, data in originals.items():
                (remote / name).write_bytes(data)
            mocks = tmp / 'bin'
            mocks.mkdir()
            for tool in ('curl', 'nc', 'sleep'):
                executable = mocks / tool
                executable.write_text('#!/bin/sh\nexec ' + shlex.join(
                    [sys.executable, str(Path(__file__).resolve()), '--mock', tool]) + ' "$@"\n')
                executable.chmod(0o755)
            env = dict(os.environ, PATH=str(mocks) + os.pathsep + os.environ['PATH'],
                       AUTOPERF_TEST_REMOTE=str(remote), AUTOPERF_SCENE='menu',
                       AUTOPERF_WINDOWS='1', AUTOPERF_SKIP='0', AUTOPERF_RETRIES='0',
                       AUTOPERF_OUT=str(tmp / 'results.tsv'))
            if debug_scene:
                env.update(AUTOPERF_SCENE='level', AUTOPERF_DEBUG_SCENE='1|0|6|6')
            if debug_input:
                replay = tmp / 'motion.txt'
                replay.write_text('5 a 0.2\n')
                env['AUTOPERF_DEBUG_INPUT'] = str(replay)
            if debug_session:
                session = tmp / 'session.xml'
                session.write_text('<Session Level="6" />\n')
                env['AUTOPERF_DEBUG_SESSION'] = str(session)
            if fail_upload:
                env['AUTOPERF_TEST_FAIL_UPLOAD'] = 'profile.txt'
            result = subprocess.run(['bash', 'scripts/vita-autoperf.sh', 'fixture',
                                     'defertex', 'defertex,hireshalf,shaderprecision,flagfast', 'defertex,vsync'],
                                    cwd=ROOT, env=env, capture_output=True, text=True,
                                    timeout=30)
            self.assertEqual(result.returncode, 1 if fail_upload else 0,
                             result.stdout + result.stderr)
            actual = {p.name: p.read_bytes() for p in remote.iterdir()
                      if p.name != 'launcher.log'}
            self.assertEqual(actual, originals)
            if not fail_upload:
                rows = (tmp / 'results.tsv').read_text().splitlines()[1:]
                self.assertEqual(len(rows), 3)
                self.assertTrue(all(row.split('\t')[1] == 'yes' for row in rows))

    def test_arms_restore_exact_original_configuration(self):
        self.run_harness()

    def test_debug_scene_runs_without_menu_input_and_restores_marker(self):
        self.run_harness(debug_scene=True)

    def test_debug_motion_uses_a_level_relative_replay_and_restores(self):
        self.run_harness(debug_scene=True, debug_input=True)

    def test_debug_session_is_uploaded_and_original_restored(self):
        self.run_harness(debug_scene=True, debug_session=True)

    def test_failed_readback_aborts_and_restores_configuration(self):
        self.run_harness(fail_upload=True)


if __name__ == '__main__':
    if len(sys.argv) > 1 and sys.argv[1] == '--mock':
        raise SystemExit(mock_tool(sys.argv[2], sys.argv[3:]))
    unittest.main()
