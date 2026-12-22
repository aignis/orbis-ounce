#!/usr/bin/env python3
"""Add host-only probes at the two guest handshake entry points."""
import argparse
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument('source', type=Path)
parser.add_argument('output', type=Path)
args = parser.parse_args()
src = args.source.read_text(encoding='utf-8-sig')

sites = {
    '.globl _fn_0x25570\n_fn_0x25570:\n':
        '.globl _fn_0x25570\n_fn_0x25570:\n    bl sync_flag_probe_25570_asm\n',
    '.globl _fn_0x25630\n_fn_0x25630:\n':
        '.globl _fn_0x25630\n_fn_0x25630:\n    bl sync_flag_probe_25630_asm\n',
}
for marker, replacement in sites.items():
    if src.count(marker) != 1:
        raise SystemExit(f'unexpected number of sites: {marker!r}')
    src = src.replace(marker, replacement)
args.output.write_text(src, encoding='utf-8', newline='\n')
