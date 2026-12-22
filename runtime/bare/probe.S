// Mid-function probes (P-D35). tools/probe_at.py inserts, before a guest instruction:
//     stp  x0, x30, [sp, #-16]!
//     movz x0, #<id>
//     bl   me1_probe_stub
//     ldp  x0, x30, [sp], #16
// The stub preserves every register the lifted code may hold live (x0-x18, NZCV) and
// calls me1_probe(id, frame): frame[i] = x<i> for i in 0..28 (frame[0] is the guest's
// x0, saved by the inserted stp), frame[29] = NZCV, frame[30] = x30 at the probe site.
    .text
    .globl me1_probe_stub
    .p2align 2
me1_probe_stub:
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
    bl   me1_probe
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
