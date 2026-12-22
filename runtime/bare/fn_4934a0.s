// extracted verbatim from code_094.s:57234 by tools/extract_fn.py
// function _fn_0x4934a0 - unmodified lifted output

	.text
	.globl _fn_0x4934a0
_fn_0x4934a0:
    str x30, [sp, #-16]!

L_fn_0x4934a0_loc_0x4934a0:
    // 0x4934a0: Prefix(0xc5) Prefix(0xfa) VMOVSS [RDI+0x60], X0
    mov x16, x24
    add x16, x16, #96
    str s0, [x28, x16]
    // 0x4934a5: RET
    ldr x16, [x28, x26]
    add x26, x26, #8
    ldr x30, [sp], #16
    ret
    ldr x30, [sp], #16
    ret

