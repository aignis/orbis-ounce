/*
 * Stage 2 UE3 Native Occlusion Batcher producer trampoline (UE3_NATIVE_OCCL Option A).
 *
 * Wraps _fn_0x12285f0 (FOcclusionQueryBatcher::Flush()):
 *   x28 = membase, x27 = tls_off, x26 = guest_rsp, x24 = guest_rdi (this).
 *
 * Calls pure-GPR ue3_native_occl_on_12285f0(membase, tls_off, batcher, &out_dcb).
 * If it returns 0: restores caller regs and tail-jumps to __real__fn_0x12285f0.
 * If it returns 1: executes the exact ABI cleanup from code_302.s:42430..42744
 *   (Release() loop on BatchOcclusionQueries, Empty(4) if ArrayMax != 4,
 *    CurrentBatchOcclusionQuery = 0, setDbCountControl(dcb, 0, 0)),
 *   without touching FMemMark (since nothing was allocated from FMemStack).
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

.global __wrap__fn_0x12285f0
.type __wrap__fn_0x12285f0, %function
__wrap__fn_0x12285f0:
    SAVE_CALLER_REGS
    sub sp, sp, #16          // [sp, #0] = out_dcb
    str xzr, [sp, #0]
    mov x0, x28              // membase
    mov x1, x27              // tls_off
    mov x2, x24              // batcher (rdi)
    mov x3, sp               // &out_dcb
    bl ue3_native_occl_on_12285f0
    ldr x9, [sp, #0]         // x9 = out_dcb
    add sp, sp, #16
    cbnz w0, 1f
    RESTORE_CALLER_REGS
    b __real__fn_0x12285f0

1:
    // Save guest callee-saved registers & out_dcb across cleanup calls.
    sub sp, sp, #80
    stp x19, x20, [sp, #0]
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x9,  [sp, #48]  // [sp, #56] = saved_dcb

    mov x20, x24             // x20 = batcher
    // Release loop: BatchOcclusionQueries[0..ArrayNum-1] (matches code_302.s:42450-42540)
    add x16, x20, #8
    ldrsw x21, [x28, x16]    // w21 = ArrayNum
    cmp w21, #0
    b.le 3f
    mov x22, #0              // index i = 0
2:
    ldr x16, [x28, x20]      // x16 = BatchOcclusionQueries.Data
    add x16, x16, x22, lsl #3
    ldr x24, [x28, x16]      // x24 = Query*
    cbz x24, 4f
    ldr x19, [x28, x24]      // vtable = *(Query)
    sub x16, x19, #24
    ldr x19, [x28, x16]      // ref_off = *(vtable - 0x18)
    add x16, x24, x19
    add x16, x16, #8
    add x16, x28, x16
    mov w0, #-1
    ldaddal w0, w17, [x16]
    cmp w17, #1
    b.ne 4f
    add x24, x24, x19        // this = Query + ref_off
    ldr x19, [x28, x24]      // vtable2 = *(this)
    add x16, x19, #16
    ldr x0, [x28, x16]       // target = *(vtable2 + 0x10)
    sub x26, x26, #8
    str xzr, [x28, x26]      // dummy guest return addr
    stp x21, x22, [sp, #64]  // spill guest caller-saved RCX (ArrayNum) / RDX (i)
    bl _recomp_indirect_call
    ldp x21, x22, [sp, #64]
4:
    add x22, x22, #1
    cmp x22, x21
    b.lt 2b

3:
    // BatchOcclusionQueries.ArrayNum = 0; if ArrayMax != 4, Empty(4)
    add x16, x20, #8
    str wzr, [x28, x16]
    add x16, x20, #12
    ldr w17, [x28, x16]
    cmp w17, #4
    b.eq 5f
    mov w17, #4
    str w17, [x28, x16]
    mov x24, x20
    mov w23, #0
    mov w22, #4
    sub x26, x26, #8
    str xzr, [x28, x26]
    bl _fn_0x1228e60
5:
    // Primitives.ArrayNum = 0; if ArrayMax != 4, Empty(4)
    add x16, x20, #24
    str wzr, [x28, x16]
    add x16, x20, #28
    ldr w17, [x28, x16]
    cmp w17, #4
    b.eq 6f
    mov w17, #4
    str w17, [x28, x16]
    add x24, x20, #16
    mov w23, #0
    mov w22, #4
    sub x26, x26, #8
    str xzr, [x28, x26]
    bl _fn_0x1228fd0
6:
    // CurrentBatchOcclusionQuery = nullptr
    add x16, x20, #32
    str xzr, [x28, x16]

    // setDbCountControl(dcb, 0, 0)
    ldr x24, [sp, #56]       // saved_dcb
    cbz x24, 7f
    mov w23, #0
    mov w22, #0
    sub x26, x26, #8
    str xzr, [x28, x26]
    bl _fn_0x13c820
7:
    ldp x25, x9,  [sp, #48]
    ldp x23, x24, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp, #0]
    add sp, sp, #80

    RESTORE_CALLER_REGS
    add x26, x26, #8         // pop guest return slot
    ret
