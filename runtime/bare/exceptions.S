// Exception vectors + periodic PC sampler.
//
// The previous setup only reported a fault. A *spin* (no faults, no HLE calls) needs
// sampling instead: the generic timer raises an IRQ every ~10 ms, the handler reports the
// interrupted PC (ELR_EL1) and returns. That turns "200 % CPU and no logs" into a list of
// the guest addresses where time is being spent.

    .text

    .globl exc_frame
    .p2align 3
exc_frame:
    .space 31 * 8

    .macro VECTOR_ENTRY
    .p2align 7
    b    exc_common
    .space 0x7c
    .endm

    .macro IRQ_ENTRY
    .p2align 7
    b    irq_entry
    .space 0x7c
    .endm

    .globl exc_vector
    .p2align 11
exc_vector:
    VECTOR_ENTRY              // 0: current EL, SP_EL0, synchronous
    IRQ_ENTRY                 // 1: current EL, SP_EL0, IRQ
    VECTOR_ENTRY              // 2: current EL, SP_EL0, FIQ
    VECTOR_ENTRY              // 3: current EL, SP_EL0, SError
    VECTOR_ENTRY              // 4: current EL, SP_ELx, synchronous
    IRQ_ENTRY                 // 5: current EL, SP_ELx, IRQ
    VECTOR_ENTRY              // 6: current EL, SP_ELx, FIQ
    VECTOR_ENTRY              // 7: current EL, SP_ELx, SError
    VECTOR_ENTRY              // 8-11: lower EL AArch64
    VECTOR_ENTRY
    VECTOR_ENTRY
    VECTOR_ENTRY
    VECTOR_ENTRY              // 12-15: lower EL AArch32
    VECTOR_ENTRY
    VECTOR_ENTRY
    VECTOR_ENTRY

    .globl irq_entry
    .p2align 2
// P-D36: full-context IRQ entry. Frame (800 bytes, on the interrupted thread's host stack):
//   0..247 x0..x30   248 ELR_EL1   256 SPSR_EL1   264 FPSR   272 FPCR   288..799 q0..q31
// me1_irq(frame) may call me1_yield(): the thread then sleeps inside this handler and is
// resumed later by ctx_switch, which brings back its host stack and with it this frame.
irq_entry:
    sub  sp, sp, #800
    stp  x0,  x1,  [sp, #0]
    stp  x2,  x3,  [sp, #16]
    stp  x4,  x5,  [sp, #32]
    stp  x6,  x7,  [sp, #48]
    stp  x8,  x9,  [sp, #64]
    stp  x10, x11, [sp, #80]
    stp  x12, x13, [sp, #96]
    stp  x14, x15, [sp, #112]
    stp  x16, x17, [sp, #128]
    stp  x18, x19, [sp, #144]
    stp  x20, x21, [sp, #160]
    stp  x22, x23, [sp, #176]
    stp  x24, x25, [sp, #192]
    stp  x26, x27, [sp, #208]
    stp  x28, x29, [sp, #224]
    str  x30,      [sp, #240]
    mrs  x0, elr_el1
    mrs  x1, spsr_el1
    stp  x0,  x1,  [sp, #248]
    mrs  x0, fpsr
    mrs  x1, fpcr
    stp  x0,  x1,  [sp, #264]
    stp  q0,  q1,  [sp, #288]
    stp  q2,  q3,  [sp, #320]
    stp  q4,  q5,  [sp, #352]
    stp  q6,  q7,  [sp, #384]
    stp  q8,  q9,  [sp, #416]
    stp  q10, q11, [sp, #448]
    stp  q12, q13, [sp, #480]
    stp  q14, q15, [sp, #512]
    stp  q16, q17, [sp, #544]
    stp  q18, q19, [sp, #576]
    stp  q20, q21, [sp, #608]
    stp  q22, q23, [sp, #640]
    stp  q24, q25, [sp, #672]
    stp  q26, q27, [sp, #704]
    stp  q28, q29, [sp, #736]
    stp  q30, q31, [sp, #768]
    mov  x0, sp
    bl   me1_irq
    msr  daifset, #2               // the resumed path may have unmasked IRQs: mask for eret
    ldp  q30, q31, [sp, #768]
    ldp  q28, q29, [sp, #736]
    ldp  q26, q27, [sp, #704]
    ldp  q24, q25, [sp, #672]
    ldp  q22, q23, [sp, #640]
    ldp  q20, q21, [sp, #608]
    ldp  q18, q19, [sp, #576]
    ldp  q16, q17, [sp, #544]
    ldp  q14, q15, [sp, #512]
    ldp  q12, q13, [sp, #480]
    ldp  q10, q11, [sp, #448]
    ldp  q8,  q9,  [sp, #416]
    ldp  q6,  q7,  [sp, #384]
    ldp  q4,  q5,  [sp, #352]
    ldp  q2,  q3,  [sp, #320]
    ldp  q0,  q1,  [sp, #288]
    ldp  x0,  x1,  [sp, #264]
    msr  fpsr, x0
    msr  fpcr, x1
    ldp  x0,  x1,  [sp, #248]
    msr  elr_el1, x0
    msr  spsr_el1, x1
    ldr  x30,      [sp, #240]
    ldp  x28, x29, [sp, #224]
    ldp  x26, x27, [sp, #208]
    ldp  x24, x25, [sp, #192]
    ldp  x22, x23, [sp, #176]
    ldp  x20, x21, [sp, #160]
    ldp  x18, x19, [sp, #144]
    ldp  x16, x17, [sp, #128]
    ldp  x14, x15, [sp, #112]
    ldp  x12, x13, [sp, #96]
    ldp  x10, x11, [sp, #80]
    ldp  x8,  x9,  [sp, #64]
    ldp  x6,  x7,  [sp, #48]
    ldp  x4,  x5,  [sp, #32]
    ldp  x2,  x3,  [sp, #16]
    ldp  x0,  x1,  [sp, #0]
    add  sp, sp, #800
    eret

    .globl exc_common
    .p2align 2
exc_common:
    adrp x0, exc_frame
    add  x0, x0, :lo12:exc_frame
    stp  x1,  x2,  [x0, #8]
    stp  x3,  x4,  [x0, #24]
    stp  x5,  x6,  [x0, #40]
    stp  x7,  x8,  [x0, #56]
    stp  x9,  x10, [x0, #72]
    stp  x11, x12, [x0, #88]
    stp  x13, x14, [x0, #104]
    stp  x15, x16, [x0, #120]
    stp  x17, x18, [x0, #136]
    stp  x19, x20, [x0, #152]
    stp  x21, x22, [x0, #168]
    stp  x23, x24, [x0, #184]
    stp  x25, x26, [x0, #200]
    stp  x27, x28, [x0, #216]
    stp  x29, x30, [x0, #232]
    bl   exc_report
1:
    wfe
    b    1b
