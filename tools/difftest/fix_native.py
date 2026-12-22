#!/usr/bin/env python3
"""Mach-O x86 asm from lifter-difftest -> COFF (Windows): .zerofill -> .bss labels."""
import re, sys
src, dst = sys.argv[1], sys.argv[2]
out = []
for line in open(src, encoding='utf-8'):
    m = re.match(r'\.zerofill __DATA,__bss,(\w+),(\d+),(\d+)', line.strip())
    if m:
        out.append(f'.globl {m.group(1)}\n.bss\n.p2align {m.group(3)}\n{m.group(1)}: .zero {m.group(2)}\n.text\n')
        continue
    out.append(line)
open(dst, 'w', encoding='utf-8', newline='\n').writelines(out)
