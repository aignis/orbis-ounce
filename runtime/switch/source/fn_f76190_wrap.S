// Native wrap trampoline for _fn_0xf76190 (FBoneAtom compose / skeletal pose).
// Direct callers live in code_258.o and code_260.o (outside code_259.o), so
// standard GNU ld -Wl,--wrap=_fn_0xf76190 intercepts 100% of calls.

.text
.p2align 2
.global __wrap__fn_0xf76190
.type __wrap__fn_0xf76190, %function
__wrap__fn_0xf76190:
    // Cold resize guard: if out->Num != skel->RefSkeleton.Num, tail-jump
    // to __real__fn_0xf76190 with all registers and guest RSP (x26) untouched.
    add x16, x23, #0x268
    ldr x16, [x28, x16]         // skel = *(self + 0x268)
    add x17, x16, #0x140
    ldr w17, [x28, x17]         // numBones = *(skel + 0x140)
    add x16, x24, #0x8
    ldr w16, [x28, x16]         // outNum = *(out + 0x8)
    cmp w16, w17
    b.eq .Lfast
    b    __real__fn_0xf76190
.Lfast:

    // AAPCS64 C clobbers caller-saved x12-x15, which are guest callee-saved.
    // v0-v23, v28, v30, v31 are already clobbered by original _fn_0xf76190.
    sub sp, sp, #48
    stp x12, x13, [sp, #0]
    stp x14, x15, [sp, #16]
    str x30,      [sp, #32]

    mov x0, x28                 // membase
    mov x1, x24                 // out (TArray<FBoneAtom> *)
    mov x2, x23                 // self (USkeletalMeshComponent *)
    mov w3, w22                 // lod_index (int32_t)
    mov x4, x21                 // extra_req_bones (TArray<uint16_t> *, nullable)
    bl  fn_0xf76190_native

    ldp x12, x13, [sp, #0]
    ldp x14, x15, [sp, #16]
    ldr x30,      [sp, #32]
    add sp, sp, #48
    add x26, x26, #8            // pop guest return address slot
    ret
.size __wrap__fn_0xf76190, . - __wrap__fn_0xf76190
