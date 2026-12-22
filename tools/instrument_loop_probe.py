#!/usr/bin/env python3
"""Add gated loop-counter probes to the generated code_146 host copy."""
import argparse
from pathlib import Path
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path)
parser.add_argument("output", type=Path)
args = parser.parse_args()
src = args.source.read_text(encoding="utf-8-sig")
entry_marker = "    // 0x742a75: TEST EDX, EDX"
exit_marker = "L_fn_0x73ffe0_loc_0x74313f:"
if src.count(entry_marker) != 1: raise SystemExit(f"expected exactly one loop entry marker: {entry_marker}")
if src.count(exit_marker) != 1: raise SystemExit(f"expected exactly one loop exit marker: {exit_marker}")
entry = """    stp x16,x17,[sp,#-16]!
    adrp x16,me1_loop_probe_entries
    add x16,x16,:lo12:me1_loop_probe_entries
    ldr x17,[x16]
    add x17,x17,#1
    str x17,[x16]
    tst x17,#0xfff
    b.ne .Lloop_probe_entry_skip
    ldp x16,x17,[sp],#16
    mov x0,x12
    mov w1,w22
    stp x30,xzr,[sp,#-16]!
    bl loop_probe_entry_asm
    ldr x30,[sp],#16
    b .Lloop_probe_entry_done
.Lloop_probe_entry_skip:
    ldp x16,x17,[sp],#16
.Lloop_probe_entry_done:
"""
exit_probe = """    stp x16,x17,[sp,#-16]!
    adrp x16,me1_loop_probe_exits
    add x16,x16,:lo12:me1_loop_probe_exits
    ldr x17,[x16]
    add x17,x17,#1
    str x17,[x16]
    ldp x16,x17,[sp],#16
"""
src = src.replace(entry_marker, entry + entry_marker)
src = src.replace(exit_marker, exit_marker + "\n" + exit_probe)
args.output.write_text(src, encoding="utf-8", newline="\n")
