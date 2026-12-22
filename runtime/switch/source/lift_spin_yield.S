/* SPDX-License-Identifier: MIT */
/* ABI2 register-preserving quota tick for generic read-loop backedges. */
.text
.macro PROBE name, target, argreg, tag=0
.hidden lift_quota_left
.hidden lift_preemptive_mode
.hidden lift_native_spin_left
.global \name
\name:
    /* Fast ticks consume exactly the C helper's >1 case. No C/SIMD/FP access. */
    stp x16,x17,[sp,#-32]!
    mrs x16,nzcv
    str x16,[sp,#16]
#ifdef __SWITCH__
    mrs x16,tpidrro_el0
    ldr x16,[x16,#504]
#else
    mrs x16,tpidr_el0
#endif
    add x16,x16,#:tprel_hi12:lift_preemptive_mode
    ldr w17,[x16,#:tprel_lo12_nc:lift_preemptive_mode]
    cbnz w17,.Lspin_native\@
#ifdef __SWITCH__
    mrs x16,tpidrro_el0
    ldr x16,[x16,#504]
#else
    mrs x16,tpidr_el0
#endif
    add x16,x16,#:tprel_hi12:lift_quota_left
    add x16,x16,#:tprel_lo12_nc:lift_quota_left
    ldr w17,[x16]
    cmp w17,#1
    b.ls .Lspin_slow\@
    sub w17,w17,#1
    str w17,[x16]
#ifdef LIFT_SPIN_BENCH_COUNTERS
    adrp x16,lift_spin_fast_hits
    ldr x17,[x16,:lo12:lift_spin_fast_hits]
    add x17,x17,#1
    str x17,[x16,:lo12:lift_spin_fast_hits]
#endif
    ldr x16,[sp,#16]
    msr nzcv,x16
    ldp x16,x17,[sp]
    add sp,sp,#32
    ret
 .Lspin_native\@:
#ifdef __SWITCH__
    mrs x16,tpidrro_el0
    ldr x16,[x16,#504]
#else
    mrs x16,tpidr_el0
#endif
    add x16,x16,#:tprel_hi12:lift_native_spin_left
    add x16,x16,#:tprel_lo12_nc:lift_native_spin_left
    ldr w17,[x16]
    cmp w17,#1
    b.ls .Lspin_slow\@
    sub w17,w17,#1
    str w17,[x16]
    ldr x16,[sp,#16]
    msr nzcv,x16
    ldp x16,x17,[sp]
    add sp,sp,#32
    isb
    ret
.Lspin_slow\@:
    /* Restore entry state before the existing full preservation frame. The
     * helper sees the unchanged 0/1 counter, resets it once, then applies the
     * disabled/start/HLE/runnable guards and yields exactly as before. */
    ldr x16,[sp,#16]
    msr nzcv,x16
    ldp x16,x17,[sp]
    add sp,sp,#32
    sub sp, sp, #704
    stp x0,x1,[sp,#0]
    stp x2,x3,[sp,#16]
    stp x4,x5,[sp,#32]
    stp x6,x7,[sp,#48]
    stp x8,x9,[sp,#64]
    stp x10,x11,[sp,#80]
    stp x12,x13,[sp,#96]
    stp x14,x15,[sp,#112]
    stp x16,x17,[sp,#128]
    stp x18,x30,[sp,#144]
    mrs x0,nzcv
    mrs x1,fpcr
    mrs x2,fpsr
    stp x0,x1,[sp,#160]
    str x2,[sp,#176]
    stp q0,q1,[sp,#192]
    stp q2,q3,[sp,#224]
    stp q4,q5,[sp,#256]
    stp q6,q7,[sp,#288]
    stp q8,q9,[sp,#320]
    stp q10,q11,[sp,#352]
    stp q12,q13,[sp,#384]
    stp q14,q15,[sp,#416]
    stp q16,q17,[sp,#448]
    stp q18,q19,[sp,#480]
    stp q20,q21,[sp,#512]
    stp q22,q23,[sp,#544]
    stp q24,q25,[sp,#576]
    stp q26,q27,[sp,#608]
    stp q28,q29,[sp,#640]
    stp q30,q31,[sp,#672]
    mov x0,x28
    mov x1,\argreg
    mov x3,x24
    movz x2,#(\tag & 0xffff)
    movk x2,#((\tag >> 16) & 0xffff),lsl #16
    bl \target
    ldp q0,q1,[sp,#192]
    ldp q2,q3,[sp,#224]
    ldp q4,q5,[sp,#256]
    ldp q6,q7,[sp,#288]
    ldp q8,q9,[sp,#320]
    ldp q10,q11,[sp,#352]
    ldp q12,q13,[sp,#384]
    ldp q14,q15,[sp,#416]
    ldp q16,q17,[sp,#448]
    ldp q18,q19,[sp,#480]
    ldp q20,q21,[sp,#512]
    ldp q22,q23,[sp,#544]
    ldp q24,q25,[sp,#576]
    ldp q26,q27,[sp,#608]
    ldp q28,q29,[sp,#640]
    ldp q30,q31,[sp,#672]
    ldp x0,x1,[sp,#160]
    ldr x2,[sp,#176]
    msr nzcv,x0
    msr fpcr,x1
    msr fpsr,x2
    ldp x0,x1,[sp,#0]
    ldp x2,x3,[sp,#16]
    ldp x4,x5,[sp,#32]
    ldp x6,x7,[sp,#48]
    ldp x8,x9,[sp,#64]
    ldp x10,x11,[sp,#80]
    ldp x12,x13,[sp,#96]
    ldp x14,x15,[sp,#112]
    ldp x16,x17,[sp,#128]
    ldp x18,x30,[sp,#144]
    add sp,sp,#704
    ret
.endm

PROBE lift_spin_yield_asm, lift_spin_yield_c, x26, 0
