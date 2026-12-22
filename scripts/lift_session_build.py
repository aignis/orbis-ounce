#!/usr/bin/env python3
"""Generate a per-build identity and bind it to the completed artifact hashes."""
import argparse
import hashlib
import json
import os
import re
import uuid
from pathlib import Path

p = argparse.ArgumentParser()
s = p.add_subparsers(dest="mode", required=True)
a = s.add_parser("prepare")
a.add_argument("--header", type=Path, required=True)
b = s.add_parser("manifest")
b.add_argument("--header", type=Path, required=True)
b.add_argument("--nro", type=Path, required=True)
b.add_argument("--elf", type=Path, required=True)
b.add_argument("--output", type=Path, required=True)
x = p.parse_args()
if x.mode == "prepare":
    x.header.parent.mkdir(parents=True, exist_ok=True)
    text = '#define LIFT_BUILD_ID "' + uuid.uuid4().hex + '"\n'
    tmp = x.header.with_name(x.header.name + '.tmp')
    tmp.write_text(text)
    os.replace(tmp, x.header)
else:
    match = re.fullmatch(r'#define LIFT_BUILD_ID "([0-9a-f]{32})"\n', x.header.read_text())
    if not match:
        raise SystemExit('invalid build identity header')
    def artifact(path):
        h = hashlib.sha256()
        with path.open('rb') as f:
            for block in iter(lambda: f.read(4 * 1024 * 1024), b''):
                h.update(block)
        return {'path': str(path), 'bytes': path.stat().st_size, 'sha256': h.hexdigest()}
    data = {'build_id': match.group(1), 'nro': artifact(x.nro), 'elf': artifact(x.elf)}
    tmp = x.output.with_name(x.output.name + '.tmp')
    tmp.write_text(json.dumps(data, indent=2) + '\n')
    os.replace(tmp, x.output)
