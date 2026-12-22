#!/usr/bin/env python3
"""Insert a cooperative yield into the lifted producer ring-buffer wait of _fn_0x6a2870 (code_135.s).

The guest loop at 0x6a29a0-0x6a29c2 spins on the consumer position [R15+0x60] with direct branches only
(and the wake event [R15+0x70] is NULL), so the cooperative fiber scheduler never ran the consumer (the render
thread) and every fiber froze (see PROGRESS.md, 'segundo paron'). One yield per iteration lets it run."""
import sys
from pathlib import Path

src = Path(sys.argv[1]).read_text(encoding='utf-8-sig')
marker = '// 0x6a29b8: MOV RAX, [R15+0x60]'
if src.count(marker) != 1:
    raise SystemExit(f'unexpected number of sites: {marker}')
src = src.replace(marker, f'stp x30, xzr, [sp, #-16]!\n    bl lift_spin_yield_asm\n    ldr x30, [sp], #16\n    {marker}')
Path(sys.argv[2]).write_text(src, encoding='utf-8', newline='\n')
