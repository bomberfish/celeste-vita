#!/usr/bin/env python3
"""Enable VSync without rewriting any other bytes of Celeste's settings XML."""
from pathlib import Path
import re
import sys
import xml.etree.ElementTree as ET


def enable(data):
    root = ET.fromstring(data)
    if root.tag != 'Settings' or len(root.findall('VSync')) != 1:
        raise ValueError('Expected one VSync entry in Celeste Settings')
    pattern = rb'(<VSync>\s*)(?:true|false|[01])(\s*</VSync>)'
    result, count = re.subn(pattern, rb'\g<1>true\g<2>', data)
    if count != 1 or ET.fromstring(result).findtext('VSync').strip() != 'true':
        raise ValueError('Unsupported VSync setting; original retained')
    return result


if __name__ == '__main__':
    source, target = map(Path, sys.argv[1:])
    target.write_bytes(enable(source.read_bytes()))
