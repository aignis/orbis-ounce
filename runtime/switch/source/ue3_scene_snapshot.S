/*
 * L1 UE3 scene read-only snapshot trampoline (ME1_UE3_SCENE_SNAPSHOT, T5021/T5022).
 * Wraps _fn_0x13781b0 (UE3 mesh draw entry point above OrbisRHI).
 * Fast path: saves/restores caller-saved GPRs only and calls pure-GPR C hook
 * compiled with -mgeneral-regs-only (0 external calls).
 * Slow path (twice per session: snap 0 and snap 1): saves/restores all NEON/FP
 * regs (q0..q31, fpcr, fpsr) before calling ue3_scene_snapshot_flush(snap_id)
 * so fopen/fwrite/fclose/snprintf/lift_session_log_line cannot clobber guest
 * SIMD/FP state.
 * Never modifies guest x26 (rsp) or callee-saved regs; always tail-jumps to
 * __real__fn_0x13781b0.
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

/* Thor guest register mapping at _fn_0x13781b0 entry:
 *   x28 = membase, x27 = tls_off, x26 = guest_rsp, x25 = guest_rbp,
 *   x24 = guest_rdi, x23 = guest_rsi
 */
.global __wrap__fn_0x13781b0
.type __wrap__fn_0x13781b0, %function
__wrap__fn_0x13781b0:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x27
    mov x2, x26
    mov x3, x25
    mov x4, x24
    mov x5, x23
    bl ue3_scene_snapshot_on_13781b0
    cbnz w0, 1f
    RESTORE_CALLER_REGS
    b __real__fn_0x13781b0
1:
    /* w0 holds (snap_id + 1); pass snap_id in w0 after saving NEON/FP */
    sub sp, sp, #544
    mrs x9, fpcr
    mrs x10, fpsr
    stp x9, x10, [sp, #0]
    str w0,      [sp, #16]
    stp q0,  q1,  [sp, #32]
    stp q2,  q3,  [sp, #64]
    stp q4,  q5,  [sp, #96]
    stp q6,  q7,  [sp, #128]
    stp q8,  q9,  [sp, #160]
    stp q10, q11, [sp, #192]
    stp q12, q13, [sp, #224]
    stp q14, q15, [sp, #256]
    stp q16, q17, [sp, #288]
    stp q18, q19, [sp, #320]
    stp q20, q21, [sp, #352]
    stp q22, q23, [sp, #384]
    stp q24, q25, [sp, #416]
    stp q26, q27, [sp, #448]
    stp q28, q29, [sp, #480]
    stp q30, q31, [sp, #512]

    ldr w0, [sp, #16]
    sub w0, w0, #1
    bl ue3_scene_snapshot_flush

    ldp q0,  q1,  [sp, #32]
    ldp q2,  q3,  [sp, #64]
    ldp q4,  q5,  [sp, #96]
    ldp q6,  q7,  [sp, #128]
    ldp q8,  q9,  [sp, #160]
    ldp q10, q11, [sp, #192]
    ldp q12, q13, [sp, #224]
    ldp q14, q15, [sp, #256]
    ldp q16, q17, [sp, #288]
    ldp q18, q19, [sp, #320]
    ldp q20, q21, [sp, #352]
    ldp q22, q23, [sp, #384]
    ldp q24, q25, [sp, #416]
    ldp q26, q27, [sp, #448]
    ldp q28, q29, [sp, #480]
    ldp q30, q31, [sp, #512]
    ldp x9, x10, [sp, #0]
    msr fpcr, x9
    msr fpsr, x10
    add sp, sp, #544

    RESTORE_CALLER_REGS
    b __real__fn_0x13781b0

/* Thor guest register mapping at _fn_0x123ead0 entry (T5039/T5040):
 *   x28 = membase, x24 = guest_rdi, x23 = guest_rsi (esi=1 or 2),
 *   x22 = guest_rdx (FViewInfo*), x21 = guest_rcx (ecx)
 * Pure-GPR fast path only; dump happens in ue3_scene_snapshot_flush().
 */
.global __wrap__fn_0x123ead0
.type __wrap__fn_0x123ead0, %function
__wrap__fn_0x123ead0:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov x2, x23
    mov x3, x22
    mov x4, x21
    bl ue3_scene_snapshot_on_123ead0
    RESTORE_CALLER_REGS
    b __real__fn_0x123ead0
