// Host -> guest callback from inside a shim (P-D36): qsort comparators and similar.
#include "guest_context_asm.h"
//
// uint64_t call_guest_cb(void *fn, uint64_t base, uint64_t fs, uint64_t gsp,
//                        uint64_t rdi, uint64_t rsi, uint64_t rdx)
//   fn   host address of the lifted guest function (recomp_lookup_guest)
//   base guest base (x28), fs = guest FS (x27), gsp = guest RSP to run on
// The lifted code owns x19-x28 and v0-v31, so everything AAPCS64 says the caller may keep
// across a call (x19-x30, d8-d15) is saved here. Like a guest CALL, a return address is
// pushed on the guest stack (0: never used, the lifted RET pops it and returns via x30).
    .text
    .globl call_guest_cb
    .p2align 2
call_guest_cb:
    stp  x19, x20, [sp, #-176]!
    stp  x21, x22, [sp, #16]
    stp  x23, x24, [sp, #32]
    stp  x25, x26, [sp, #48]
    stp  x27, x28, [sp, #64]
    stp  x29, x30, [sp, #80]
#ifdef ME1_CTX_INLINE
    bl lift_guest_context_ensure_active
#endif
    stp  d8,  d9,  [sp, #96]
    stp  d10, d11, [sp, #112]
    stp  d12, d13, [sp, #128]
    stp  d14, d15, [sp, #144]
    mrs x17,fpcr
    str x17,[sp,#160]
    mrs x17,fpsr
    str x17,[sp,#168]
    mov  x29, sp
    mov  x16, x0
    mov  x28, x1
    mov  x27, x2
    mov  x26, x3
    mov  x24, x4                  // RDI
    mov  x23, x5                  // RSI
    mov  x22, x6                  // RDX
    sub  x26, x26, #8             // guest CALL: push a return address
    str  xzr, [x28, x26]
#ifdef LIFT_EXPERIMENT_FAST_GUEST_CTX
    LIFT_GET_GUEST_CONTEXT_V2 x4
#else
    stp x16, x30, [sp, #-16]!
    bl _recomp_guest_context_v2
    mov x4, x16
    ldp x16, x30, [sp], #16
#endif
    ldr x17, [x4, #0x330]
    msr nzcv, x17
    blr  x16
    mrs x17, nzcv
#ifdef LIFT_EXPERIMENT_FAST_GUEST_CTX
    LIFT_GET_GUEST_CONTEXT_V2 x4
#else
    stp x16, x30, [sp, #-16]!
    bl _recomp_guest_context_v2
    mov x4, x16
    ldp x16, x30, [sp], #16
#endif
    str x17, [x4, #0x330]
    mov  x0, x19                  // RAX
    ldr x17,[sp,#160]
    msr fpcr,x17
    ldr x17,[sp,#168]
    msr fpsr,x17
    ldp  d14, d15, [sp, #144]
    ldp  d12, d13, [sp, #128]
    ldp  d10, d11, [sp, #112]
    ldp  d8,  d9,  [sp, #96]
    ldp  x29, x30, [sp, #80]
    ldp  x27, x28, [sp, #64]
    ldp  x25, x26, [sp, #48]
    ldp  x23, x24, [sp, #32]
    ldp  x21, x22, [sp, #16]
    ldp  x19, x20, [sp], #176
    ret
