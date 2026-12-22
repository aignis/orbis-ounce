// Incomplete helpers terminate; they must never resume lifted guest code.
    .text
    .globl lift_stub_common
    .p2align 2
lift_stub_common:
    mov x0, x16                 // name provided by sw_trampoline.S
    mov x1, x30                 // host PC; this ABI supplies no guest site
    b lift_cpu_helper_fault

    .globl _recomp_unsupported_instruction
    .p2align 2
_recomp_unsupported_instruction:
    // Upstream emitUnsupported: site, function, message in x0, x1, x2.
    mov x3, x30
    b lift_cpu_unsupported_fault

    .globl _recomp_spin_pause
    .p2align 2
_recomp_spin_pause:
    // PAUSE is a scheduling hint, not a fence. Preserve guest state and flags.
    yield
    ret

    .data
    .globl _g_dispatch_l1
    .p2align 3
_g_dispatch_l1:
    .xword 0
