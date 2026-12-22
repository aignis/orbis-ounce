/*
 * L1 UE3 scene caller trace trampoline (ME1_UE3_SCENE_CALLER_TRACE).
 * Wraps _fn_0x1636500 (OrbisRHI DrawIndexedPrimitive).
 * Fast path: saves/restores caller-saved GPRs only and calls pure-GPR C hook
 * compiled with -mgeneral-regs-only (0 external calls).
 * Slow path (once per 200,000 calls): saves/restores all NEON/FP regs (q0..q31,
 * fpcr, fpsr) before calling ue3_caller_trace_flush_window() so snprintf and
 * lift_session_log_line cannot clobber guest SIMD/FP state.
 */
.text
.align 2

.macro SAVE_CALLER_REGS
    sub sp, sp, #176
    stp x0,  x1,  [sp, #0]
    stp x2,  x3,  [sp, #16]
    stp x4,  x5,  [sp, #32]
    stp x6,  x7,  [sp, #48]
    stp x8,  x9,  [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x29, [sp, #144]
    str x30,      [sp, #160]
.endm

.macro RESTORE_CALLER_REGS
    ldp x0,  x1,  [sp, #0]
    ldp x2,  x3,  [sp, #16]
    ldp x4,  x5,  [sp, #32]
    ldp x6,  x7,  [sp, #48]
    ldp x8,  x9,  [sp, #64]
    ldp x10, x11, [sp, #80]
    ldp x12, x13, [sp, #96]
    ldp x14, x15, [sp, #112]
    ldp x16, x17, [sp, #128]
    ldp x18, x29, [sp, #144]
    ldr x30,      [sp, #160]
    add sp, sp, #176
.endm

/* Thor guest register mapping (verified in code_368.s _fn_0x1636500):
 *   x28 = membase, x27 = tls_off, x26 = guest_rsp, x25 = guest_rbp
 */
.global __wrap__fn_0x1636500
.type __wrap__fn_0x1636500, %function
__wrap__fn_0x1636500:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x27
    mov x2, x26
    mov x3, x25
    bl ue3_caller_trace_on_6500
    cbnz w0, 1f
    RESTORE_CALLER_REGS
    b __real__fn_0x1636500
1:
    sub sp, sp, #528
    mrs x9, fpcr
    mrs x10, fpsr
    stp x9, x10, [sp, #0]
    stp q0,  q1,  [sp, #16]
    stp q2,  q3,  [sp, #48]
    stp q4,  q5,  [sp, #80]
    stp q6,  q7,  [sp, #112]
    stp q8,  q9,  [sp, #144]
    stp q10, q11, [sp, #176]
    stp q12, q13, [sp, #208]
    stp q14, q15, [sp, #240]
    stp q16, q17, [sp, #272]
    stp q18, q19, [sp, #304]
    stp q20, q21, [sp, #336]
    stp q22, q23, [sp, #368]
    stp q24, q25, [sp, #400]
    stp q26, q27, [sp, #432]
    stp q28, q29, [sp, #464]
    stp q30, q31, [sp, #496]

    bl ue3_caller_trace_flush_window

    ldp q0,  q1,  [sp, #16]
    ldp q2,  q3,  [sp, #48]
    ldp q4,  q5,  [sp, #80]
    ldp q6,  q7,  [sp, #112]
    ldp q8,  q9,  [sp, #144]
    ldp q10, q11, [sp, #176]
    ldp q12, q13, [sp, #208]
    ldp q14, q15, [sp, #240]
    ldp q16, q17, [sp, #272]
    ldp q18, q19, [sp, #304]
    ldp q20, q21, [sp, #336]
    ldp q22, q23, [sp, #368]
    ldp q24, q25, [sp, #400]
    ldp q26, q27, [sp, #432]
    ldp q28, q29, [sp, #464]
    ldp q30, q31, [sp, #496]
    ldp x9, x10, [sp, #0]
    msr fpcr, x9
    msr fpsr, x10
    add sp, sp, #528

    RESTORE_CALLER_REGS
    b __real__fn_0x1636500
