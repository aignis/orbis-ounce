/*
 * L2 intra-frame pass timing hooks (T4946 / T4949).
 * Pure-GPR trampolines around OrbisRHI SetRT/SetRTM/End guest functions.
 * Preserves all caller-saved GPRs and makes no external calls from the hook path.
 */
.text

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

.global __wrap__fn_0x163ab30
.type __wrap__fn_0x163ab30, %function
__wrap__fn_0x163ab30:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x27
    bl l2_pass_timing_on_ab30
    RESTORE_CALLER_REGS
    b __real__fn_0x163ab30

.global __wrap__fn_0x163b260
.type __wrap__fn_0x163b260, %function
__wrap__fn_0x163b260:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x27
    bl l2_pass_timing_on_b260
    RESTORE_CALLER_REGS
    b __real__fn_0x163b260

.global __wrap__fn_0x1636500
.type __wrap__fn_0x1636500, %function
__wrap__fn_0x1636500:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x27
    bl l2_pass_timing_on_6500
    RESTORE_CALLER_REGS
    b __real__fn_0x1636500
