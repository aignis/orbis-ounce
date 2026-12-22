.text
.align 2
.global lift_call
.type lift_call, %function
lift_call:
    stp x28, x29, [sp, #-16]!
    stp x26, x27, [sp, #-16]!
    mov x28, x0
    mov x26, x1
    blr x2
    mov x0, x19
    ldp x26, x27, [sp], #16
    ldp x28, x29, [sp], #16
    ret
.size lift_call, .-lift_call
