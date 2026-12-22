/*
 * L1 Native Pass DCB IT_NOP token producer trampolines (ME1_NATIVE_PASS_DCB_TOKEN).
 * Pure-GPR wrappers around OrbisRHI SetRT/SetRTM/End/DrawIndex guest functions.
 * Preserves all caller-saved GPRs and makes zero external calls from hooks.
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

/* _fn_0x163ab30: OrbisRHI resolve/target op (RDI=x24, RSI=x23). */
.global __wrap__fn_0x163ab30
.type __wrap__fn_0x163ab30, %function
__wrap__fn_0x163ab30:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x27
    mov x2, x24
    mov x3, x23
    bl me1_native_pass_token_on_ab30
    RESTORE_CALLER_REGS
    b __real__fn_0x163ab30

/* _fn_0x163b260: OrbisRHI RHISetRenderTarget(RDI=x24=rt0, RSI=x23=ds). */
.global __wrap__fn_0x163b260
.type __wrap__fn_0x163b260, %function
__wrap__fn_0x163b260:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x27
    mov x2, x24
    mov x3, x23
    bl me1_native_pass_token_on_b260
    RESTORE_CALLER_REGS
    b __real__fn_0x163b260

/* _fn_0x1636500: OrbisRHI End/draw wrapper (RDI=x24=rhi_this, ESI=w23=prim_type,
 * EDX=w22=min_vtx, R8D=w8=start_idx). */
.global __wrap__fn_0x1636500
.type __wrap__fn_0x1636500, %function
__wrap__fn_0x1636500:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov w2, w23
    mov w3, w22
    mov w4, w8
    bl me1_native_pass_token_on_6500
    RESTORE_CALLER_REGS
    b __real__fn_0x1636500

/* _fn_0x13b830: Gnmx DrawIndex (RDI=x24=dcb, ESI=w23=index_count,
 * RDX=x22=index_addr, ECX=w21=draw_modifier).
 * Returns 1 from me1_native_pass_token_on_draw_idx when PM4 DrawIndex is
 * suppressed via IT_NOP kTokenFlagExec (returns directly without jumping to
 * __real__fn_0x13b830); returns 0 to execute the normal PM4 fallback. */
.global __wrap__fn_0x13b830
.type __wrap__fn_0x13b830, %function
__wrap__fn_0x13b830:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov w2, w23
    mov x3, x22
    mov w4, w21
    mov x5, x27
    bl me1_native_pass_token_on_draw_idx
    cbnz w0, 1f
    RESTORE_CALLER_REGS
    b __real__fn_0x13b830
1:
    RESTORE_CALLER_REGS
    add x26, x26, #8
    ret
