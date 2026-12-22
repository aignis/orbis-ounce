// Cooperative thread switching for the bare-metal runtime.
//
// There is no scheduler to hand off to, so the runtime implements user-space threads the way
// PS4Recomp's host does: one context per guest thread, each with its own host stack and guest
// stack, switched explicitly at blocking HLE calls (usleep, join, mutex contention).
//
// A ThreadCtx holds everything the guest sees plus the host stack pointer:
//   0   x19,x20   16  x21,x22   32  x23,x24   48  x25,x26   64  x27,x28   80  x29,x30
//   96  host sp   104 nzcv      112..623 q0..q31 (v0-v31: guest xmm and ymm halves)
//   624 fpcr     632 fpsr      sizeof(ThreadCtx)=640
// x19-x28 are the guest GPRs (x26 = guest RSP, x28 = guest base, x27 = FS), and x8-x15 /
// v0-v31 are live guest state across a switch, so they travel with the context too.

    .text
#include "guest_context_asm.h"

    .globl ctx_switch
    .p2align 2
// void ctx_switch(ThreadCtx *from, ThreadCtx *to)
ctx_switch:
    stp  x19, x20, [x0, #0]
    stp  x21, x22, [x0, #16]
    stp  x23, x24, [x0, #32]
    stp  x25, x26, [x0, #48]
    stp  x27, x28, [x0, #64]
    stp  x29, x30, [x0, #80]
#ifdef ME1_CTX_INLINE
    bl lift_guest_context_ensure_active
#endif
    mov  x2, sp
    str  x2, [x0, #96]
    mrs  x2, nzcv
    str  x2, [x0, #104]
    stp  q0,  q1,  [x0, #112]
    stp  q2,  q3,  [x0, #144]
    stp  q4,  q5,  [x0, #176]
    stp  q6,  q7,  [x0, #208]
    stp  q8,  q9,  [x0, #240]
    stp  q10, q11, [x0, #272]
    stp  q12, q13, [x0, #304]
    stp  q14, q15, [x0, #336]
    stp  q16, q17, [x0, #368]
    stp  q18, q19, [x0, #400]
    stp  q20, q21, [x0, #432]
    stp  q22, q23, [x0, #464]
    stp  q24, q25, [x0, #496]
    stp  q26, q27, [x0, #528]
    stp  q28, q29, [x0, #560]
    stp  q30, q31, [x0, #592]

    mrs x2, fpcr
    str x2, [x0, #624]
    mrs x2, fpsr
    str x2, [x0, #632]

    ldp  q0,  q1,  [x1, #112]
    ldp  q2,  q3,  [x1, #144]
    ldp  q4,  q5,  [x1, #176]
    ldp  q6,  q7,  [x1, #208]
    ldp  q8,  q9,  [x1, #240]
    ldp  q10, q11, [x1, #272]
    ldp  q12, q13, [x1, #304]
    ldp  q14, q15, [x1, #336]
    ldp  q16, q17, [x1, #368]
    ldp  q18, q19, [x1, #400]
    ldp  q20, q21, [x1, #432]
    ldp  q22, q23, [x1, #464]
    ldp  q24, q25, [x1, #496]
    ldp  q26, q27, [x1, #528]
    ldp  q28, q29, [x1, #560]
    ldp  q30, q31, [x1, #592]
    ldr x2, [x1, #624]
    msr fpcr, x2
    ldr x2, [x1, #632]
    msr fpsr, x2

    ldp  x19, x20, [x1, #0]
    ldp  x21, x22, [x1, #16]
    ldp  x23, x24, [x1, #32]
    ldp  x25, x26, [x1, #48]
    ldp  x27, x28, [x1, #64]
    ldp  x29, x30, [x1, #80]
    ldr  x2, [x1, #96]
    mov  sp, x2
    ldr  x2, [x1, #104]
    msr  nzcv, x2
    ret

// C -> guest for a thread entry: x0=fn, x1=base, x2=guest sp, x3=FS/TLS, x4=RDI (arg)
    .globl call_guest_thread
    .p2align 2
call_guest_thread:
    stp  x19, x20, [sp, #-176]!
    stp  x21, x22, [sp, #16]
    stp  x23, x24, [sp, #32]
    stp  x25, x26, [sp, #48]
    stp  x27, x28, [sp, #64]
    stp  x29, x30, [sp, #80]
#ifdef ME1_CTX_INLINE
    bl lift_guest_context_ensure_active
#endif
    stp d8,d9,[sp,#96]
    stp d10,d11,[sp,#112]
    stp d12,d13,[sp,#128]
    stp d14,d15,[sp,#144]
    mrs x17,fpcr
    str x17,[sp,#160]
    mrs x17,fpsr
    str x17,[sp,#168]
    mov  x9, x0
    mov  x28, x1
    mov  x26, x2
    mov  x27, x3
    mov  x24, x4
    mov  x19, xzr
    mov  x20, xzr
    mov  x21, xzr
    mov  x22, xzr
    mov  x23, xzr
    mov  x25, xzr
    mov  x29, xzr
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
    blr  x9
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
    mov  x9, x19
    ldr x17,[sp,#160]
    msr fpcr,x17
    ldr x17,[sp,#168]
    msr fpsr,x17
    ldp d14,d15,[sp,#144]
    ldp d12,d13,[sp,#128]
    ldp d10,d11,[sp,#112]
    ldp d8,d9,[sp,#96]
    ldp  x29, x30, [sp, #80]
    ldp  x27, x28, [sp, #64]
    ldp  x25, x26, [sp, #48]
    ldp  x23, x24, [sp, #32]
    ldp  x21, x22, [sp, #16]
    ldp  x19, x20, [sp], #176
    mov  x0, x9
    ret
