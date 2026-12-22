/* OrbisRHI B0 trace --wrap trampolines (ME1_ORBIS_RHI_B0_TRACE).
 * Preserves Thor ABI caller-saved registers (x0..x18, x29, x30) and callee-saved
 * registers (x19..x28) while forwarding guest arguments to pure-GPR C hooks
 * compiled with -mgeneral-regs-only (0 external calls).
 */

    .text
    .align 2

.macro SAVE_CALLER_REGS
    sub sp, sp, #176
    stp x0, x1, [sp, #0]
    stp x2, x3, [sp, #16]
    stp x4, x5, [sp, #32]
    stp x6, x7, [sp, #48]
    stp x8, x9, [sp, #64]
    stp x10, x11, [sp, #80]
    stp x12, x13, [sp, #96]
    stp x14, x15, [sp, #112]
    stp x16, x17, [sp, #128]
    stp x18, x29, [sp, #144]
    str x30, [sp, #160]
.endm

.macro RESTORE_CALLER_REGS
    ldr x30, [sp, #160]
    ldp x18, x29, [sp, #144]
    ldp x16, x17, [sp, #128]
    ldp x14, x15, [sp, #112]
    ldp x12, x13, [sp, #96]
    ldp x10, x11, [sp, #80]
    ldp x8, x9, [sp, #64]
    ldp x6, x7, [sp, #48]
    ldp x4, x5, [sp, #32]
    ldp x2, x3, [sp, #16]
    ldp x0, x1, [sp, #0]
    add sp, sp, #176
.endm

    .global __wrap__fn_0x1636500
    .type __wrap__fn_0x1636500, %function
__wrap__fn_0x1636500:
    sub sp, sp, #32
    stp x24, x28, [sp, #0]
    str x30, [sp, #16]

    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov w2, w23
    mov w3, w22
    mov w4, w21
    mov w5, w8
    mov w6, w9
    bl orbis_rhi_b0_on_end_enter
    RESTORE_CALLER_REGS

    bl __real__fn_0x1636500

    SAVE_CALLER_REGS
    ldp x1, x0, [sp, #176]
    bl orbis_rhi_b0_on_end_exit
    RESTORE_CALLER_REGS

    ldr x30, [sp, #16]
    add sp, sp, #32
    ret

    .global __wrap__fn_0x13b830
    .type __wrap__fn_0x13b830, %function
__wrap__fn_0x13b830:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov w2, w23
    mov x3, x22
    mov w4, w21
    bl orbis_rhi_b0_on_gnm_draw_idx
    RESTORE_CALLER_REGS
    b __real__fn_0x13b830

    .global __wrap__fn_0x1637540
    .type __wrap__fn_0x1637540, %function
__wrap__fn_0x1637540:
    SAVE_CALLER_REGS
    bl orbis_rhi_b0_on_query_result
    RESTORE_CALLER_REGS
    b __real__fn_0x1637540
