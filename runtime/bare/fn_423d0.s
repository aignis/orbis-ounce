// extracted verbatim from code_004.s:33114 by tools/extract_fn.py
// function _fn_0x423d0 - unmodified lifted output

	.text
	.globl _fn_0x423d0
_fn_0x423d0:
    str x30, [sp, #-16]!

L_fn_0x423d0_loc_0x423d0:
    // 0x423d0: LEA RAX, [RDI+0x8]
    mov x16, x24
    add x16, x16, #8
    mov x19, x16
    // 0x423d4: RET
    ldr x16, [x28, x26]
    add x26, x26, #8
    ldr x30, [sp], #16
    ret
    ldr x30, [sp], #16
    ret

