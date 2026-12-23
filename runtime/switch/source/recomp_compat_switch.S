// Compatibility definitions for symbols emitted by newer PS4Recomp versions
// (pkg/emitter/asm_trampoline.go). Marked .weak so builds that supply a full
// trampoline/resolver (e.g. ME2 or future Switch 2 non-local unwind support)
// override these without duplicate-symbol errors.

    .text
    .weak _recomp_ret_mismatch
    .type _recomp_ret_mismatch, %function
_recomp_ret_mismatch:
    ldr  x0, [x28, x26]          // guest return address
    add  x26, x26, #8
    add  x26, x26, x16           // RSP after the RET
    mov  x16, sp
    sub  x17, x29, x16
    cbz  x17, 1f
    ldr  x17, [sp, #8]           // entry RSP of the activation at sp
    sub  x17, x17, x26
    tbnz x17, #63, 2f
1:
    ret
2:
    brk  #0x1                    // non-local guest unwind not yet wired on Switch 2

    .bss
    .balign 64
    .weak _recomp_split_lock
_recomp_split_lock:
    .space 64
