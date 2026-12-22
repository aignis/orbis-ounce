// SPDX-License-Identifier: GPL-2.0-or-later
// Switch sequence matches linked libnx __aarch64_read_tp (ThreadVars TP at TLS+504).
.macro LIFT_HOST_TP reg=x16
#ifdef __SWITCH__
    mrs \reg, tpidrro_el0
    ldr \reg, [\reg, #504]
#else
    mrs \reg, tpidr_el0
#endif
.endm

// ABI v2: \reg output only; no calls, stack, vectors, FP or NZCV writes.
.macro LIFT_GET_GUEST_CONTEXT_V2 reg=x16
#if defined(__linux__) || defined(__SWITCH__)
    LIFT_HOST_TP \reg
    add \reg, \reg, #:tprel_hi12:lift_host_active_context_v2
    add \reg, \reg, #:tprel_lo12_nc:lift_host_active_context_v2
    ldr \reg, [\reg]
    cbnz \reg, .Lguest_ctx_done_\@
    LIFT_HOST_TP \reg
    add \reg, \reg, #:tprel_hi12:lift_host_main_context_v2
    add \reg, \reg, #:tprel_lo12_nc:lift_host_main_context_v2
#else
    adrp \reg, lift_host_active_context_v2
    ldr \reg, [\reg, :lo12:lift_host_active_context_v2]
    cbnz \reg, .Lguest_ctx_done_\@
    adrp \reg, lift_host_main_context_v2
    add \reg, \reg, :lo12:lift_host_main_context_v2
#endif
.Lguest_ctx_done_\@:
.endm

// Host prefix mirrors are materialized at canonical C=!CF boundaries.
// Scratch x5 only. Preserves NZCV; PF/AF/DF already live in this host context.
.macro LIFT_MATERIALIZE_GUEST_FLAGS ctx, flags
    str \flags, [\ctx, #0x330]
    ubfx x5, \flags, #29, #1
    eor x5, x5, #1
    strb w5, [\ctx, #0x98]
    ubfx x5, \flags, #30, #1
    strb w5, [\ctx, #0x99]
    ubfx x5, \flags, #31, #1
    strb w5, [\ctx, #0x9a]
    ubfx x5, \flags, #28, #1
    strb w5, [\ctx, #0x9b]
.endm
