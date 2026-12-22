#include "guest_context_abi.h"
#include "guest_context_asm.h"
// SPDX-License-Identifier: GPL-2.0-or-later
// ABI v2: x16 output only; no calls, stack, vectors, FP or NZCV writes.
// Switch sequence matches linked libnx __aarch64_read_tp (ThreadVars TP at TLS+504).
.text
.global _recomp_guest_context_v2
.p2align 2
_recomp_guest_context_v2:
    LIFT_GET_GUEST_CONTEXT_V2 x16
    ret

#ifdef ME1_CTX_INLINE
// Entry bridges call this after saving LR, before loading guest registers.
.global lift_guest_context_ensure_active
.hidden lift_guest_context_ensure_active
.type lift_guest_context_ensure_active, %function
lift_guest_context_ensure_active:
#if defined(__linux__) || defined(__SWITCH__)
    LIFT_HOST_TP x16
    add x17, x16, #:tprel_hi12:lift_host_active_context_v2
    add x17, x17, #:tprel_lo12_nc:lift_host_active_context_v2
    ldr x16, [x17]
    cbnz x16, 1f
    LIFT_HOST_TP x16
    add x16, x16, #:tprel_hi12:lift_host_main_context_v2
    add x16, x16, #:tprel_lo12_nc:lift_host_main_context_v2
#else
    adrp x17, lift_host_active_context_v2
    add x17, x17, :lo12:lift_host_active_context_v2
    ldr x16, [x17]
    cbnz x16, 1f
    adrp x16, lift_host_main_context_v2
    add x16, x16, :lo12:lift_host_main_context_v2
#endif
    str x16, [x17]
1:
    ret
.size lift_guest_context_ensure_active, .-lift_guest_context_ensure_active
#endif
