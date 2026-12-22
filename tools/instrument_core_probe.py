#!/usr/bin/env python3
"""Instrument lifted chunks for the host Core/package-list resolver investigation."""
import argparse
from pathlib import Path

parser = argparse.ArgumentParser()
parser.add_argument('source', type=Path)
parser.add_argument('output', type=Path)
args = parser.parse_args()
src = args.source.read_text(encoding='utf-8-sig')

# filename -> list of (marker comment, probe asm target)
sites = {
    'code_146.s': [('// 0x747dda: MOV RDI, [RIP+0x1f6c277]', 'core_probe_resolver_asm')],
    'code_366.s': [
        ('// 0x161ecbd: CALL [RAX+0x20]', 'scanner_vcall_asm'),
        ('// 0x161eee0: MOV RDI, R14', 'core_probe_iter_asm'),
        ('// 0x161efd1: LEA R13, [R15+RBX]', 'tarray_write_asm'),
        ('// 0x161ef58: TEST R13L, R13L', 'gate_759760_asm'),
        ('// 0x161e3f0: PUSH RBP', 'vcall_161e3f0_asm'),
    ],
    'code_376.s': [
        ('// 0x16b0c40: PUSH RBP', 'list_probe_ctor_asm'),
        ('// 0x16b3c40: PUSH RBP', 'init_entry_16b3c40_asm'),
        ('// 0x16b3e70: PUSH RBP', 'list_probe_query_16b3e70_asm'),
        ('// 0x16b54e0: PUSH RBP', 'list_probe_query_16b54e0_asm'),
    ],
    'code_148.s': [
        ('// 0x7610a0: PUSH RBP', 'fn_entry_7610a0_asm'),
        ('// 0x761914: CALL [RAX]', 'init_vcall_761914_asm'),
    ],
    'code_378.s': [('// 0x16d3470: PUSH RBP', 'fn_entry_16d3470_asm')],
    'code_394.s': [('// 0x17e3920: PUSH RBP', 'fn_entry_17e3920_asm')],
    'code_430.s': [('// 0x1ae30f0: PUSH RBP', 'fn_entry_1ae30f0_asm')],
    'code_407.s': [],
    'code_368.s': [('// 0x1637540: PUSH RBP', 'wait_1637540_asm'), ('// 0x162fad8: MOV [RIP+0x1117cc9], R14', 'cmd_push_asm')],
    'code_370.s': [('// 0x165bc10: PUSH RBP', 'cmd_exec_asm')],
    'code_431.s': [('// 0x1aede7f: MOV RCX, [RBX+0x58]', 'chain_asm')],
    'code_135.s': [('// 0x6a29b8: MOV RAX, [R15+0x60]', 'spin_yield_asm')],
    'code_369.s': [('// 0x163fdb0: PUSH RBP', 'wait_163fdb0_asm')],
}
if args.source.name == 'code_407.s':
    sites['code_407.s'] = [
        (f'// 0x{pc}: CALL [RAX+0xd8]', f'core_probe_lookup_{pc}_asm')
        for pc in ('18c6f05', '18c6fb1', '18c7060', '18c70fe',
                   '18c71c6', '18c7207', '18c724a', '18c7286')
    ]
for marker, target in sites.get(args.source.name, []):
    if src.count(marker) != 1:
        raise SystemExit(f'unexpected number of sites: {marker}')
    src = src.replace(marker, f'stp x30, xzr, [sp, #-16]!\n    bl {target}\n    ldr x30, [sp], #16\n    {marker}')
args.output.write_text(src, encoding='utf-8', newline='\n')
