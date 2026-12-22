    .text
    .globl lift_fixed720_stub
    .p2align 2
lift_fixed720_stub:
    sub  sp, sp, #256
    stp  x1, x2, [sp, #8]
    stp  x3, x4, [sp, #24]
    stp  x5, x6, [sp, #40]
    stp  x7, x8, [sp, #56]
    stp  x9, x10, [sp, #72]
    stp  x11, x12, [sp, #88]
    stp  x13, x14, [sp, #104]
    stp  x15, x16, [sp, #120]
    stp  x17, x18, [sp, #136]
    stp  x19, x20, [sp, #152]
    stp  x21, x22, [sp, #168]
    stp  x23, x24, [sp, #184]
    stp  x25, x26, [sp, #200]
    stp  x27, x28, [sp, #216]
    mrs  x9, nzcv
    str  x9, [sp, #232]
    str  x30, [sp, #248]         // return address into the probe site
    ldr  x9, [sp, #256]          // caller's saved x0 (stp x0, x30 at the probe site)
    str  x9, [sp, #0]
    ldr  x9, [sp, #264]          // caller's x30
    str  x9, [sp, #240]
    mov  x1, sp
    sub sp, sp, #544
    mrs x9, fpcr
    mrs x10, fpsr
    str x9, [sp, #512]
    str x10, [sp, #520]
    stp q0, q1, [sp, #0]
    stp q2, q3, [sp, #32]
    stp q4, q5, [sp, #64]
    stp q6, q7, [sp, #96]
    stp q8, q9, [sp, #128]
    stp q10, q11, [sp, #160]
    stp q12, q13, [sp, #192]
    stp q14, q15, [sp, #224]
    stp q16, q17, [sp, #256]
    stp q18, q19, [sp, #288]
    stp q20, q21, [sp, #320]
    stp q22, q23, [sp, #352]
    stp q24, q25, [sp, #384]
    stp q26, q27, [sp, #416]
    stp q28, q29, [sp, #448]
    stp q30, q31, [sp, #480]

    bl   lift_fixed720_probe
    ldp q0, q1, [sp, #0]
    ldp q2, q3, [sp, #32]
    ldp q4, q5, [sp, #64]
    ldp q6, q7, [sp, #96]
    ldp q8, q9, [sp, #128]
    ldp q10, q11, [sp, #160]
    ldp q12, q13, [sp, #192]
    ldp q14, q15, [sp, #224]
    ldp q16, q17, [sp, #256]
    ldp q18, q19, [sp, #288]
    ldp q20, q21, [sp, #320]
    ldp q22, q23, [sp, #352]
    ldp q24, q25, [sp, #384]
    ldp q26, q27, [sp, #416]
    ldp q28, q29, [sp, #448]
    ldp q30, q31, [sp, #480]
    ldr x9, [sp, #512]
    ldr x10, [sp, #520]
    msr fpcr, x9
    msr fpsr, x10
    add sp, sp, #544
    ldr  x9, [sp, #232]
    msr  nzcv, x9
    ldp  x1, x2, [sp, #8]
    ldp  x3, x4, [sp, #24]
    ldp  x5, x6, [sp, #40]
    ldp  x7, x8, [sp, #56]
    ldp  x9, x10, [sp, #72]
    ldp  x11, x12, [sp, #88]
    ldp  x13, x14, [sp, #104]
    ldp  x15, x16, [sp, #120]
    ldp  x17, x18, [sp, #136]
    ldr  x30, [sp, #248]
    add  sp, sp, #256
    ret
