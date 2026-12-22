#!/usr/bin/env python3
"""Inject the optional fast path into the generated copy, never the bare source."""
import sys
s=sys.stdin.read()
needle='_recomp_call_shim:\n'
assert s.count(needle)==1
body='''    sub sp, sp, #16
    mrs x16, nzcv
    str x16, [sp]
    adrp x2, lift_fast_hle_enabled
    ldr w2, [x2, :lo12:lift_fast_hle_enabled]
    cbz w2, .Lfast_slow
    adrp x2, lift_hle_limit
    ldr w2, [x2, :lo12:lift_hle_limit]
    cbnz w2, .Lfast_slow
    adrp x2, lift_fast_trace_left
    ldr w2, [x2, :lo12:lift_fast_trace_left]
    cbnz w2, .Lfast_slow
    adrp x2, lift_fast_diag_block
    ldr w2, [x2, :lo12:lift_fast_diag_block]
    cbnz w2, .Lfast_slow
    adrp x2, lift_fast_heap_stats_ptr
    ldr x2, [x2, :lo12:lift_fast_heap_stats_ptr]
    cbz x2, .Lfast_stats_ok
    ldr w2, [x2]
    cbnz w2, .Lfast_slow
.Lfast_stats_ok:
    adrp x2, lift_fast_plt_base
    ldr x2, [x2, :lo12:lift_fast_plt_base]
    subs x3, x1, x2
    b.lo .Lfast_slow
    tst x3, #15
    b.ne .Lfast_slow
    lsr x3, x3, #4
    adrp x2, lift_fast_tbl_count
    ldr x2, [x2, :lo12:lift_fast_tbl_count]
    cmp x3, x2
    b.hs .Lfast_slow
    adrp x2, lift_fast_tbl
    add x2, x2, :lo12:lift_fast_tbl
    ldr x16, [x2, x3, lsl #3]
    cbz x16, .Lfast_slow
    and x17, x16, #1
    bic x16, x16, #3
    sub sp, sp, #608
    stp x8, x9, [sp]
    stp x10, x11, [sp, #16]
    stp x12, x13, [sp, #32]
    stp x14, x15, [sp, #48]
    stp x29, x30, [sp, #64]
    stp q0, q1, [sp, #80]
    stp q2, q3, [sp, #112]
    stp q4, q5, [sp, #144]
    stp q6, q7, [sp, #176]
    stp q8, q9, [sp, #208]
    stp q10, q11, [sp, #240]
    stp q12, q13, [sp, #272]
    stp q14, q15, [sp, #304]
    stp q16, q17, [sp, #336]
    stp q18, q19, [sp, #368]
    stp q20, q21, [sp, #400]
    stp q22, q23, [sp, #432]
    stp q24, q25, [sp, #464]
    stp q26, q27, [sp, #496]
    stp q28, q29, [sp, #528]
    stp q30, q31, [sp, #560]
    mrs x2, fpcr
    mrs x3, fpsr
    str x2, [sp, #592]
    str x3, [sp, #600]
    orr x29, x1, x17, lsl #63
    mov x0, x28
    mov x1, x24
    mov x2, x23
    mov x3, x22
    blr x16
    tbz x29, #63, .Lfast_success
    cmn x0, #1
    b.ne .Lfast_success
    and x1, x29, #0x7fffffffffffffff
    mov x0, xzr
    ldr x2, [sp, #592]
    ldr x3, [sp, #600]
    msr fpcr, x2
    msr fpsr, x3
    ldp q8, q9, [sp, #208]
    ldp q10, q11, [sp, #240]
    ldp q12, q13, [sp, #272]
    ldp q14, q15, [sp, #304]
    ldp q16, q17, [sp, #336]
    ldp q18, q19, [sp, #368]
    ldp q20, q21, [sp, #400]
    ldp q22, q23, [sp, #432]
    ldp q24, q25, [sp, #464]
    ldp q26, q27, [sp, #496]
    ldp q28, q29, [sp, #528]
    ldp q30, q31, [sp, #560]
    ldp q0, q1, [sp, #80]
    ldp q2, q3, [sp, #112]
    ldp q4, q5, [sp, #144]
    ldp q6, q7, [sp, #176]
    ldp x29, x30, [sp, #64]
    ldp x14, x15, [sp, #48]
    ldp x12, x13, [sp, #32]
    ldp x10, x11, [sp, #16]
    ldp x8, x9, [sp]
    add sp, sp, #608
    b .Lfast_slow
.Lfast_success:
    mov x19, x0
    adrp x2, lift_fast_hle_calls
    add x2, x2, :lo12:lift_fast_hle_calls
.Lfast_count:
    ldxr w3, [x2]
    add w3, w3, #1
    stxr w4, w3, [x2]
    cbnz w4, .Lfast_count
    ldr x2, [sp, #592]
    ldr x3, [sp, #600]
    msr fpcr, x2
    msr fpsr, x3
    ldp q8, q9, [sp, #208]
    ldp q10, q11, [sp, #240]
    ldp q12, q13, [sp, #272]
    ldp q14, q15, [sp, #304]
    ldp q16, q17, [sp, #336]
    ldp q18, q19, [sp, #368]
    ldp q20, q21, [sp, #400]
    ldp q22, q23, [sp, #432]
    ldp q24, q25, [sp, #464]
    ldp q26, q27, [sp, #496]
    ldp q28, q29, [sp, #528]
    ldp q30, q31, [sp, #560]
    ldp q0, q1, [sp, #80]
    ldp q2, q3, [sp, #112]
    ldp q4, q5, [sp, #144]
    ldp q6, q7, [sp, #176]
    ldp x29, x30, [sp, #64]
    ldp x14, x15, [sp, #48]
    ldp x12, x13, [sp, #32]
    ldp x10, x11, [sp, #16]
    ldp x8, x9, [sp]
    add sp, sp, #608
    add x26, x26, #8
    ldr x16, [sp]
    msr nzcv, x16
    add sp, sp, #16
    ret
.Lfast_slow:
    ldr x16, [sp]
    msr nzcv, x16
    add sp, sp, #16
'''
sys.stdout.write(s.replace(needle,needle+body))
