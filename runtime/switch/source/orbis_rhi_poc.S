/* OrbisRHI PoC P1a --wrap trampolines.
 * Preserves Thor ABI caller-saved registers (x0..x18, x29, x30) and callee-saved
 * registers (x19..x28) while forwarding guest arguments to pure-GPR C hooks
 * (compiled with -mgeneral-regs-only, 0 external calls), then tail-jumps to __real_*.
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

    .global __wrap__fn_0x1635730
    .type __wrap__fn_0x1635730, %function
__wrap__fn_0x1635730:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov w2, w23
    mov x3, x26
    bl orbis_rhi_poc_on_rhi_draw_idx
    RESTORE_CALLER_REGS
    b __real__fn_0x1635730

    .global __wrap__fn_0x1636500
    .type __wrap__fn_0x1636500, %function
__wrap__fn_0x1636500:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov w2, w23
    mov w3, w22
    mov w4, w21
    mov w5, w8
    mov w6, w9
    bl orbis_rhi_poc_on_rhi_draw_idx_up
    RESTORE_CALLER_REGS
    b __real__fn_0x1636500

    .global __wrap__fn_0x16351f0
    .type __wrap__fn_0x16351f0, %function
__wrap__fn_0x16351f0:
    SAVE_CALLER_REGS
    mov x0, x28
    mov w1, w24
    mov w2, w23
    mov w3, w22
    bl orbis_rhi_poc_on_rhi_draw_prim
    RESTORE_CALLER_REGS
    b __real__fn_0x16351f0

    .global __wrap__fn_0x1632f20
    .type __wrap__fn_0x1632f20, %function
__wrap__fn_0x1632f20:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov x2, x23
    mov x3, x22
    mov x4, x21
    mov x5, x8
    bl orbis_rhi_poc_on_rhi_set_bss
    RESTORE_CALLER_REGS
    b __real__fn_0x1632f20

    .global __wrap__fn_0x1632c10
    .type __wrap__fn_0x1632c10, %function
__wrap__fn_0x1632c10:
    SAVE_CALLER_REGS
    mov x0, x28
    mov w1, w24
    mov w2, w23
    mov w3, w22
    mov w4, w21
    bl orbis_rhi_poc_on_rhi_set_vp
    RESTORE_CALLER_REGS
    b __real__fn_0x1632c10

    .global __wrap__fn_0x13b830
    .type __wrap__fn_0x13b830, %function
__wrap__fn_0x13b830:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov w2, w23
    bl orbis_rhi_poc_on_gnm_draw_idx
    RESTORE_CALLER_REGS
    b __real__fn_0x13b830

    .global __wrap__fn_0x13b740
    .type __wrap__fn_0x13b740, %function
__wrap__fn_0x13b740:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov w2, w23
    bl orbis_rhi_poc_on_gnm_draw_idx_auto
    RESTORE_CALLER_REGS
    b __real__fn_0x13b740

    .global __wrap__fn_0x163ab30
    .type __wrap__fn_0x163ab30, %function
__wrap__fn_0x163ab30:
    SAVE_CALLER_REGS
    bl orbis_rhi_poc_on_set_rt
    RESTORE_CALLER_REGS
    b __real__fn_0x163ab30

    .global __wrap__fn_0x163b260
    .type __wrap__fn_0x163b260, %function
__wrap__fn_0x163b260:
    SAVE_CALLER_REGS
    bl orbis_rhi_poc_on_set_rtm
    RESTORE_CALLER_REGS
    b __real__fn_0x163b260

    .global __wrap__fn_0x16363e0
    .type __wrap__fn_0x16363e0, %function
__wrap__fn_0x16363e0:
    SAVE_CALLER_REGS
    bl orbis_rhi_poc_on_set_rhi_d
    RESTORE_CALLER_REGS
    b __real__fn_0x16363e0

    .global __wrap__fn_0x1630640
    .type __wrap__fn_0x1630640, %function
__wrap__fn_0x1630640:
    SAVE_CALLER_REGS
    bl orbis_rhi_poc_on_set_rhi_c
    RESTORE_CALLER_REGS
    b __real__fn_0x1630640

    .global __wrap__fn_0x13c440
    .type __wrap__fn_0x13c440, %function
__wrap__fn_0x13c440:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov w2, w23
    mov w3, w22
    mov x4, x21
    mov w5, w8
    bl orbis_rhi_poc_on_set_shreg
    RESTORE_CALLER_REGS
    b __real__fn_0x13c440

    .global __wrap__fn_0x142b90
    .type __wrap__fn_0x142b90, %function
__wrap__fn_0x142b90:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov x2, x23
    mov x3, x22
    mov x4, x21
    mov x5, x8
    bl orbis_rhi_poc_on_set_tsharp
    RESTORE_CALLER_REGS
    b __real__fn_0x142b90

    .global __wrap__fn_0x142d10
    .type __wrap__fn_0x142d10, %function
__wrap__fn_0x142d10:
    SAVE_CALLER_REGS
    mov x0, x28
    mov x1, x24
    mov x2, x23
    mov x3, x22
    mov x4, x21
    mov x5, x8
    bl orbis_rhi_poc_on_set_ssharp
    RESTORE_CALLER_REGS
    b __real__fn_0x142d10

    .global __wrap__fn_0x13b010
    .type __wrap__fn_0x13b010, %function
__wrap__fn_0x13b010:
    SAVE_CALLER_REGS
    mov x0, x24
    mov x1, x23
    mov x2, x22
    mov x3, x21
    bl orbis_rhi_poc_on_set_blend
    RESTORE_CALLER_REGS
    b __real__fn_0x13b010

    .global __wrap__fn_0x13b150
    .type __wrap__fn_0x13b150, %function
__wrap__fn_0x13b150:
    SAVE_CALLER_REGS
    mov x0, x24
    mov x1, x23
    mov x2, x22
    mov x3, x21
    bl orbis_rhi_poc_on_set_gnm_d
    RESTORE_CALLER_REGS
    b __real__fn_0x13b150
