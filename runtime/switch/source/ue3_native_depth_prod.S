/*
 * L1 UE3 Native Depth Pre-Pass producer trampoline (ME1_UE3_NATIVE_DEPTH_PASS, T5046).
 *
 * Wraps:
 *   - _fn_0x123ead0 (UE3 FSceneRenderer::RenderPrePass / depth pre-pass entry):
 *       x28 = membase, x27 = tls_off, x23 = guest_rsi (esi=1 or 2),
 *       x22 = guest_rdx (FViewInfo*).
 *     Calls pure-GPR enter hook, preserves host x30 across bl __real__fn_0x123ead0
 *     (which consumes guest return address on x26 and does add x26, x26, #8),
 *     then calls pure-GPR exit hook to publish the batch + inject 16-byte IT_NOP
 *     "UE3D" into the DCB, restores host x30 and returns without touching x26.
 *
 *   - _fn_0x13781b0 (UE3 static mesh draw entry above OrbisRHI):
 *       x28 = membase, x27 = tls_off, x23 = guest_rsi (FMeshElement*).
 *     Calls pure-GPR hook. If it returns 1 (draw captured into active batch),
 *     restores caller-saved GPRs, pops guest return slot (add x26, x26, #8),
 *     and returns cleanly without calling __real__fn_0x13781b0.
 *     If it returns 0 (guard failed or outside pre-pass), tail-jumps to
 *     __real__fn_0x13781b0 (0 lost geometry).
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

.global __wrap__fn_0x123ead0
.type __wrap__fn_0x123ead0, %function
__wrap__fn_0x123ead0:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x27
    mov x2, x23
    mov x3, x22
    mov x4, x24
    bl ue3_native_depth_on_123ead0_enter
    RESTORE_CALLER_REGS

    sub sp, sp, #16
    str x30, [sp, #0]
    bl __real__fn_0x123ead0

    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x27
    bl ue3_native_depth_on_123ead0_exit
    RESTORE_CALLER_REGS

    ldr x30, [sp, #0]
    add sp, sp, #16
    ret

#if !(defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW) && \
    !(defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE)
.global __wrap__fn_0x13781b0
.type __wrap__fn_0x13781b0, %function
__wrap__fn_0x13781b0:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x27
    mov x2, x23
    bl ue3_native_depth_on_13781b0
    cbnz w0, 1f
    RESTORE_CALLER_REGS
    b __real__fn_0x13781b0
1:
    RESTORE_CALLER_REGS
    add x26, x26, #8
    ret
#endif
