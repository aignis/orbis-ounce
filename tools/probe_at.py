#!/usr/bin/env python3
"""Insert a mid-function probe before a guest instruction in the converted (ELF) corpus.

    python tools/probe_at.py add 0x6bc729 1      # probe id 1 before guest insn 0x6bc729
    python tools/probe_at.py clear               # restore every probed chunk

Works on out/lift-elf/code_NNN.s (the files scripts/assemble-lift.ps1 assembles), keeps
the original as code_NNN.s.orig and deletes code_NNN.o so assemble-lift.ps1 rebuilds it.
The inserted sequence calls me1_probe_stub (runtime/bare/probe.S), which preserves
x0-x18 and NZCV and hands every register to me1_probe(id, frame) in pd3_entry.c.
"""
import glob
import os
import shutil
import sys

ELF_DIR = os.path.join(os.path.dirname(__file__), '..', 'out', 'lift-elf')


def find_chunk(addr):
    tag = f'// 0x{addr:x}:'
    for f in sorted(glob.glob(os.path.join(ELF_DIR, 'code_*.s'))):
        with open(f, encoding='utf-8', errors='replace') as fh:
            for line in fh:
                if tag in line:
                    return f
    return None


def add(addr, pid):
    f = find_chunk(addr)
    if not f:
        sys.exit(f'0x{addr:x} not found in {ELF_DIR}')
    if not os.path.exists(f + '.orig'):
        shutil.copyfile(f, f + '.orig')
    tag = f'// 0x{addr:x}:'
    out = []
    with open(f, encoding='utf-8', errors='replace') as fh:
        for line in fh:
            if tag in line:
                out += ['    stp x0, x30, [sp, #-16]!\n', f'    movz x0, #{pid}\n',
                        '    bl me1_probe_stub\n', '    ldp x0, x30, [sp], #16\n']
            out.append(line)
    with open(f, 'w', encoding='utf-8', newline='\n') as fh:
        fh.writelines(out)
    obj = f[:-2] + '.o'
    if os.path.exists(obj):
        os.remove(obj)
    print(f'probe {pid} at 0x{addr:x} in {os.path.basename(f)}')


def clear():
    for orig in glob.glob(os.path.join(ELF_DIR, 'code_*.s.orig')):
        f = orig[:-5]
        shutil.move(orig, f)
        obj = f[:-2] + '.o'
        if os.path.exists(obj):
            os.remove(obj)
        print('restored', os.path.basename(f))


if __name__ == '__main__':
    if len(sys.argv) >= 2 and sys.argv[1] == 'clear':
        clear()
    elif len(sys.argv) == 4 and sys.argv[1] == 'add':
        add(int(sys.argv[2], 16), int(sys.argv[3]))
    else:
        sys.exit(__doc__)
