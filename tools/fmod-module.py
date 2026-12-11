#!/usr/bin/env python3
"""Inspect or safely swap a user-supplied Vita FMOD module.

Run only while no benchmark or other transfer is using the Vita. A swap stops
Celeste, backs up the current bytes, verifies the upload, and restores on failure.
"""
import argparse
import hashlib
import importlib.util
import json
from pathlib import Path
import re
import signal
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parent.parent
spec = importlib.util.spec_from_file_location('fagdec_rebuild', ROOT/'tools/fagdec-rebuild.py')
rebuild = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rebuild)


def validate(path, for_game=False):
    p, elf, unused = rebuild.reconstruct(path)
    mi = p.module_info()
    if mi['name'] != 'FMODStudio':
        raise ValueError('expected module FMODStudio, found ' + mi['name'])
    known = {'libfmodstudio': 0x332d83bb, 'libfmodstudioL': 0x574785fe}
    libs = [e for e in p.exports() if e['name'] in known and e['nid'] == known[e['name']]]
    if len(libs) != 1:
        raise ValueError('expected one known FMOD export library')
    if for_game and libs[0]['name'] != 'libfmodstudio':
        raise ValueError('libfmodstudioL requires logging imports; renaming the file cannot '
                         'bind it to the current launcher. Use the logging-linked native probe.')
    nids = set(libs[0]['nids'][:libs[0]['funcs']])
    required = re.findall(r'^\s+(FMOD_\w+):\s*(0x[0-9a-fA-F]+)',
                          (ROOT/'tools/fmod/fmod_studio.yml').read_text(), re.M)
    if not required:
        raise ValueError('no required FMOD NIDs found')
    missing = [name for name, nid in required if int(nid, 16) not in nids]
    if missing:
        raise ValueError('missing required exports: ' + ', '.join(missing[:8]))
    return {'module': mi['name'], 'library': libs[0]['name'], 'bytes': len(p.data),
            'sha256': hashlib.sha256(p.data).hexdigest(),
            'elf_sha256': hashlib.sha256(elf).hexdigest(),
            'required_exports': len(required), 'function_exports': libs[0]['funcs']}


def command(ip, line):
    subprocess.run(['nc', '-w', '3', ip, '1338'], input=(line+'\n').encode(),
                   stdout=subprocess.DEVNULL, check=True)


def exchange(ip, source, action):
    curl = ['curl', '-fsS', '--connect-timeout', '6', '--max-time', '120']
    url = f'ftp://{ip}:1337/ux0:/data/Celeste/fmod/libfmodstudio.suprx'
    def get(): return subprocess.check_output(curl + [url])
    def put(data):
        subprocess.run(curl + ['-T', '-', url], input=data, check=True)
        if get() != data:
            raise RuntimeError('FMOD upload readback mismatch')
    backup_dir = ROOT/'work/fmod-swaps'/time.strftime('%Y%m%d-%H%M%S')
    backup_dir.mkdir(parents=True, exist_ok=False)
    if action != 'status':
        candidate = validate(source, for_game=True)  # Fail before ANY device commands.
        new_data = Path(source).read_bytes()
        if hashlib.sha256(new_data).hexdigest() != candidate['sha256']:
            raise ValueError('candidate changed after validation')
        command(ip, 'destroy')
        time.sleep(2)
    original = get()
    backup = backup_dir/'original.suprx'
    backup.write_bytes(original)
    info = validate(backup)
    (backup_dir/'original.json').write_text(json.dumps(info, indent=2)+'\n')
    if action == 'status':
        print(json.dumps(info, indent=2))
        return
    changed = False
    def interrupted(signum, frame):
        raise KeyboardInterrupt('interrupted FMOD swap')
    prior = signal.signal(signal.SIGTERM, interrupted)
    try:
        changed = True  # Partial uploads also need restoration.
        put(new_data)
        (backup_dir/'installed.json').write_text(json.dumps(candidate, indent=2)+'\n')
    except BaseException:
        if changed:
            signal.signal(signal.SIGTERM, signal.SIG_IGN)
            put(original)
            print('Restored and verified original FMOD after failed swap', file=sys.stderr)
        raise
    finally:
        signal.signal(signal.SIGTERM, prior)
    print('Installed and verified', candidate['sha256'], 'from', source)
    print('Exact original retained at', backup)
    print('Runtime GetVersion/Debug_Initialize determine version and logging support.')


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('action', choices=('validate', 'status', 'install'))
    ap.add_argument('target', help='module path for validate; Vita IP otherwise')
    ap.add_argument('source', nargs='?', type=Path)
    args = ap.parse_args()
    try:
        if args.action == 'validate':
            print(json.dumps(validate(args.target), indent=2))
        elif args.action == 'install' and args.source is None:
            ap.error('install requires a source module')
        else:
            exchange(args.target, args.source, args.action)
    except (OSError, ValueError, RuntimeError, subprocess.CalledProcessError) as exc:
        ap.exit(1, str(exc)+'\n')


if __name__ == '__main__':
    main()
