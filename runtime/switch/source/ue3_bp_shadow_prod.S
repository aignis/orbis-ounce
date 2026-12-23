/*
 * L1 UE3 Static BasePass shadow verifier producer trampoline
 * (ME1_UE3_BASEPASS_SHADOW, T5062 Paso 1A / T5064 Paso 1B).
 *
 * 100% observer (0 draws suppressed). Pure-GPR save/restore (0 FP/NEON).
 *
 * Wraps:
 *   - _fn_0x11fa7c0 (UE3 static BasePass loop 0x11fa958):
 *       Calls enter hook, preserves host x30 across bl __real__fn_0x11fa7c0
 *       (which consumes guest return slot on x26), calls exit hook, restores
 *       host x30 and returns without touching x26.
 *   - _fn_0x1632f20 (RHISetBoundShaderState, first call in _fn_0x11fdd30,
 *       external TU code_368.o, not called from _fn_0x11fea50):
 *       Calls group hook and always tail-jumps to __real__fn_0x1632f20.
 *   - _fn_0x13781b0 (UE3 static mesh draw entry above OrbisRHI):
 *       Calls draw hook (x0=x28 membase, x1=x27 tls_off, x2=x23 guest_rsi)
 *       to capture follower scene data into the immutable ring and inject a
 *       20-byte IT_NOP "UE3B" into DCB when in_11fa7c0==1, then ALWAYS
 *       tail-jumps to __real__fn_0x13781b0.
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

.macro WRAP_BP_DRAWVISIBLE sym, list_id
.global __wrap_\sym
.type __wrap_\sym, %function
__wrap_\sym:
    SAVE_CALLER_REGS
    mov w0, #\list_id
    bl ue3_bp_shadow_on_11fa7c0_enter
    RESTORE_CALLER_REGS

    sub sp, sp, #16
    str x30, [sp, #0]
    bl __real_\sym

    SAVE_CALLER_REGS
    bl ue3_bp_shadow_on_11fa7c0_exit
    RESTORE_CALLER_REGS

    ldr x30, [sp, #0]
    add sp, sp, #16
    ret
.endm

.macro WRAP_BP_SET_SHARED_STATE sym
.global __wrap_\sym
.type __wrap_\sym, %function
__wrap_\sym:
    SAVE_CALLER_REGS
    bl ue3_bp_shadow_on_11fdd30
    RESTORE_CALLER_REGS
    b __real_\sym
.endm

/* All 5 static BasePass TStaticMeshDrawList::DrawVisible twins in _fn_0x123c440 */
WRAP_BP_DRAWVISIBLE _fn_0x11fa250, 0
WRAP_BP_DRAWVISIBLE _fn_0x11fa420, 1
WRAP_BP_DRAWVISIBLE _fn_0x11fa5f0, 2
WRAP_BP_DRAWVISIBLE _fn_0x11fa7c0, 3
WRAP_BP_DRAWVISIBLE _fn_0x11fa9a0, 4

/* Block 2 Stage 1 shadow-verify dynamic lists (ZERO suppression):
 *   list 5: Stack #3 Dynamic BasePass (_fn_0x1354450)
 *   list 6: Stack #4 Dynamic Depth PrePass (_fn_0x12056a0)
 *   list 7: Stack #1 Forward Per-Light RenderLights (_fn_0x12b0150)
 */
WRAP_BP_DRAWVISIBLE _fn_0x1354450, 5
WRAP_BP_DRAWVISIBLE _fn_0x12056a0, 6

.global __wrap__fn_0x12b0150
.type __wrap__fn_0x12b0150, %function
__wrap__fn_0x12b0150:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x23
    bl ue3_bp_shadow_on_light_enter
    RESTORE_CALLER_REGS

    sub sp, sp, #16
    str x30, [sp, #0]
    bl __real__fn_0x12b0150

    SAVE_CALLER_REGS
    bl ue3_bp_shadow_on_11fa7c0_exit
    RESTORE_CALLER_REGS

    ldr x30, [sp, #0]
    add sp, sp, #16
    ret

/* Matching SetSharedState callees for the 4 newly wrapped lists + RHISetBoundShaderState */
WRAP_BP_SET_SHARED_STATE _fn_0x1201f50
WRAP_BP_SET_SHARED_STATE _fn_0x12009a0
WRAP_BP_SET_SHARED_STATE _fn_0x11ff3f0
WRAP_BP_SET_SHARED_STATE _fn_0x11fb3b0

.global __wrap__fn_0x1632f20
.type __wrap__fn_0x1632f20, %function
__wrap__fn_0x1632f20:
    SAVE_CALLER_REGS
    mov x0, x24
    bl ue3_bp_shadow_on_11fdd30
    RESTORE_CALLER_REGS
    b __real__fn_0x1632f20

.global __wrap__fn_0x13781b0
.type __wrap__fn_0x13781b0, %function
__wrap__fn_0x13781b0:
    SAVE_CALLER_REGS
#if defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS
    mov x0, x28
    mov x1, x27
    mov x2, x23
    bl ue3_native_depth_on_13781b0
    cbnz w0, 1f
#endif
    mov x0, x28
    mov x1, x27
    mov x2, x23
    mov x3, x24
    bl ue3_bp_shadow_on_13781b0
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    cbnz w0, 1f
#endif
    RESTORE_CALLER_REGS
    b __real__fn_0x13781b0
#if (defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE) || \
    (defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS)
1:
    RESTORE_CALLER_REGS
    add x26, x26, #8
    ret
#endif
