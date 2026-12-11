#!/usr/bin/env python3
"""Fetch pinned build dependencies. End users receive these compiled in the VPK."""
from pathlib import Path
import hashlib
import io
import shutil
import tarfile
import urllib.request

ROOT = Path(__file__).resolve().parents[1]
DEPS = ROOT / 'ext/assetprep'
LAME_SHA = 'ddfe36cab873794038ae2c1210557ad34857a4b6bdc515785d1da9e175b1da1e'
XML_COMMIT = '321ea883b7190d4e85cae5512a12e5eaa8f8731f'
XML = {
    'tinyxml2.cpp': 'd5a7fd2ad255d716c4d2a64d5686f90c7e27a8285c49c59a5d105cb400bdf703',
    'tinyxml2.h': '02f2389feb67fbb3efe42aaa6942034bc7d54695f357c5aac3cbd2f78a06ca4a',
    'LICENSE.txt': '9332252e9b9e46db8285d4a3f0bf25f139bf1dca6781b956d57f2302efca6432',
}


def fetch(url, digest):
    data = urllib.request.urlopen(url, timeout=45).read()
    if hashlib.sha256(data).hexdigest() != digest:
        raise RuntimeError('Dependency checksum mismatch: ' + url)
    return data


def main():
    DEPS.mkdir(parents=True, exist_ok=True)
    if not (DEPS / 'lame-3.100/.verified-source').exists():
        cache = ROOT / 'work/assetprep/lame-3.100.tar.gz'
        data = cache.read_bytes() if cache.exists() else b''
        if hashlib.sha256(data).hexdigest() != LAME_SHA:
            data = fetch('https://downloads.sourceforge.net/project/lame/lame/3.100/lame-3.100.tar.gz', LAME_SHA)
        with tarfile.open(fileobj=io.BytesIO(data)) as archive:
            for item in archive:
                target = (DEPS / item.name).resolve()
                if DEPS.resolve() not in target.parents:
                    raise RuntimeError('Dependency path escapes its folder')
                if item.isdir():
                    target.mkdir(parents=True, exist_ok=True)
                elif item.isfile():
                    target.parent.mkdir(parents=True, exist_ok=True)
                    with archive.extractfile(item) as src, target.open('wb') as dst:
                        shutil.copyfileobj(src, dst)
                    target.chmod(item.mode & 0o777)
                else:
                    raise RuntimeError('Unexpected dependency archive entry')
        (DEPS / 'lame-3.100/.verified-source').write_text(LAME_SHA + '\n')
    for name, digest in XML.items():
        target = DEPS / 'tinyxml2' / name
        if target.exists() and hashlib.sha256(target.read_bytes()).hexdigest() == digest:
            continue
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(fetch('https://raw.githubusercontent.com/leethomason/tinyxml2/' + XML_COMMIT + '/' + name, digest))
    print('Asset preparation dependencies: LAME 3.100, tinyxml2 10.0.0')


if __name__ == '__main__':
    main()
