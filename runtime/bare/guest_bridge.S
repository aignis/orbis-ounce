// Bridge C -> guest for the isolated-function tests.
//
// Guest register map observed in the lifted output (see docs/08):
//   RAX=x19  RBX=x20  RCX=x21  RDX=x22  RSI=x23  RDI=x24  RBP=x25  RSP=x26
//   x27 = FS base (TLS)   x28 = guest memory base   x0-x7 scratch
//
//   call_guest_rdi : x0 = fn, x1 = guest base, x2 = guest stack offset, x3 = arg (RDI)
//                    returns guest RAX (x19)
//   call_guest_op  : same, but seeds RSI/RDX/RCX too, for two- and three-argument tests

    .text

    .globl call_guest_rdi
    .p2align 2
call_guest_rdi:
    stp x19, x20, [sp, #-160]!
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    stp x29, x30, [sp, #80]
    mov x9, x0
    mov x28, x1
    mov x26, x2
    mov x24, x3          // guest RDI
    mov x27, x1          // TLS: keep it inside the guest image for this test
    blr x9
    mov x9, x19
    ldp x29, x30, [sp, #80]
    ldp x27, x28, [sp, #64]
    ldp x25, x26, [sp, #48]
    ldp x23, x24, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #160
    mov x0, x9
    ret

    .globl call_guest_rdi_s
    .p2align 2
call_guest_rdi_s:
    stp x19, x20, [sp, #-160]!
    stp x21, x22, [sp, #16]
    stp x23, x24, [sp, #32]
    stp x25, x26, [sp, #48]
    stp x27, x28, [sp, #64]
    stp x29, x30, [sp, #80]
    mov x9, x0
    mov x28, x1
    mov x26, x2
    mov x24, x3          // guest RDI
    mov v0.s[0], w4      // guest XMM0 low lane, as a bit pattern
    mov x27, x1
    blr x9
    mov x9, x19
    ldp x29, x30, [sp, #80]
    ldp x27, x28, [sp, #64]
    ldp x25, x26, [sp, #48]
    ldp x23, x24, [sp, #32]
    ldp x21, x22, [sp, #16]
    ldp x19, x20, [sp], #160
    mov x0, x9
    ret
