// P-D37: native replacement for the guest's OodleLZ_Decompress (_fn_0x43e70).
// tools/patch_hle_fn.py puts "b me1_oodle_hle" as the first instruction of the lifted
// function, so we arrive exactly as a lifted callee does: the caller already pushed the guest
// return address (x26 -= 8) and did "bl", so x30 returns into the lifted caller.
//
// Lifted register map: RAX=x19 RBX=x20 RCX=x21 RDX=x22 RSI=x23 RDI=x24 RBP=x25 RSP=x26
// FS=x27 mem_base=x28, R8..R15=x8..x15. SysV callee-saved R12..R15 (x12..x15) are not
// callee-saved under AAPCS64, so they (and the rest of x8..x18) are saved here.
    .text
    .globl me1_oodle_hle
    .p2align 2
me1_oodle_hle:
    stp  x29, x30, [sp, #-112]!
    mov  x29, sp
    stp  x8,  x9,  [sp, #16]
    stp  x10, x11, [sp, #32]
    stp  x12, x13, [sp, #48]
    stp  x14, x15, [sp, #64]
    stp  x16, x17, [sp, #80]
    str  x18,      [sp, #96]
    mov  x0, x24            // compBuf  (guest address)
    mov  x1, x23            // compBufSize
    mov  x2, x22            // rawBuf   (guest address)
    mov  x3, x21            // rawLen
    mov  x4, x28            // guest memory base
    bl   me1_oodle_decompress_guest
    mov  x19, x0            // RAX = bytes decoded, 0 = OODLELZ_FAILED
    ldp  x8,  x9,  [sp, #16]
    ldp  x10, x11, [sp, #32]
    ldp  x12, x13, [sp, #48]
    ldp  x14, x15, [sp, #64]
    ldp  x16, x17, [sp, #80]
    ldr  x18,      [sp, #96]
    ldp  x29, x30, [sp], #112
    add  x26, x26, #8       // guest RET: pop the return address pushed by the caller
    ret
