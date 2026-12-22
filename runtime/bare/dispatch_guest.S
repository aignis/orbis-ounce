#include "guest_context_asm.h"
// Real indirect-branch entry points: guest RIP -> ARM64 code.
//
// The lifter replaces every x86 indirect call/jump with `b _recomp_indirect_call` /
// `b _recomp_indirect_jump`, keeping the guest target in x0.
//
// Structure mirrors Codex's tested reference (tests/arm64/indirect/reference_bridge.S):
//   SAVE   - frame with x29/x30, guest RIP, NZCV, x8-x15 and v0-v31
//   lookup - C call (may clobber x0-x18, v0-v7, upper halves, flags)
//   RESTORE_LIVE - everything the guest sees, including flags, but NOT x30
//   blr target; RELEASE; ret   -> the caller's LR survives through the target
//
// Two defects Codex's P-C5 harness found in my earlier version:
//   1. restoring x30 before `blr`: `blr` sets LR to the next instruction (the `ret`), which
//      then branched to itself - the 480k-sample hot loop with no new lookup entries;
//   2. NZCV was left to whatever the lookup or my internal compares produced, and the upper
//      halves of ymm0-15 (v16-v31) were not saved at all.
//
// Layout (608 bytes), identical to the reference so the regression harness can compare:
//   [sp+0] x29,x30   [sp+16] guest RIP   [sp+24] NZCV        [sp+32..87] x8..x15
//   [sp+96..607] v0..v31 (v<i> at 96 + 16*i; 128-bit STP/LDP reach +1008)

#ifdef LIFT_INDIRECT_CACHE
    .bss
#ifdef LIFT_INDIRECT_STATS
    .balign 8
    .global recomp_indirect_hits
    .hidden recomp_indirect_hits
recomp_indirect_hits:
    .xword 0
#endif
    .text
    .hidden lift_quota_left
    .type lift_quota_left, %tls_object
    .hidden lift_preemptive_mode
    .type lift_preemptive_mode, %tls_object
    .hidden recomp_imm_ic_tbl
    .hidden recomp_imm_ic_ready
    .macro CACHE_FAST slow
#if !defined(LIFT_SHEPARD_TRACE) && !defined(LIFT_INDIRECT_DIAGNOSTIC)
    stp x1,x2,[sp,#-32]!
    stp x3,x17,[sp,#16]
    adrp x1,lift_fast_diag_block
    ldr w2,[x1,:lo12:lift_fast_diag_block]
    cbnz w2,.Lcache_miss\@
    adrp x1,recomp_sample_enabled
    ldr w2,[x1,:lo12:recomp_sample_enabled]
    cbnz w2,.Lcache_miss\@
    adrp x1,recomp_imm_ic_ready
    ldr w2,[x1,:lo12:recomp_imm_ic_ready]
    cbz w2,.Lcache_miss\@
    // Immutable 256K open-addressed table: 0 ldar, 0 dmb ishld, 0 CACHE_STORE.
    // idx = ((x0 ^ (x0 >> 16)) * 0x9E3779B97F4A7C15ULL) >> 46
    eor x17,x0,x0,lsr #16
    movz x2,#0x7C15
    movk x2,#0x7F4A,lsl #16
    movk x2,#0x79B9,lsl #32
    movk x2,#0x9E37,lsl #48
    mul x17,x17,x2
    lsr x17,x17,#46
    adrp x1,recomp_imm_ic_tbl
    add x1,x1,:lo12:recomp_imm_ic_tbl
    mov w2,#16
.Limm_probe\@:
    add x3,x1,x17,lsl #4
    ldp x3,x16,[x3]
    cbz x3,.Lcache_miss\@
    eor x3,x3,x0
    cbz x3,.Limm_hit\@
    add x17,x17,#1
    and x17,x17,#0x3FFFF
    sub w2,w2,#1
    cbnz w2,.Limm_probe\@
    b .Lcache_miss\@
.Limm_hit\@:
    cbz x16,.Lcache_miss\@
    /* lift_quota_left is thread-local (lift_thread_state.h): same local-exec access as
     * lift_spin_yield.S; Switch reads the thread pointer from TLS+0x1f8, never TPIDR_EL0. */
#ifdef __SWITCH__
    mrs x1,tpidrro_el0
    ldr x1,[x1,#504]
#else
    mrs x1,tpidr_el0
#endif
    mov x2,x1
    add x2,x2,#:tprel_hi12:lift_preemptive_mode
    add x2,x2,#:tprel_lo12_nc:lift_preemptive_mode
    ldr w2,[x2]
    cbnz w2,.Lnative_quota_bypass\@
    add x1,x1,#:tprel_hi12:lift_quota_left
    add x1,x1,#:tprel_lo12_nc:lift_quota_left
    ldr w2,[x1]
    cbz w2,.Lcache_miss\@
    sub w2,w2,#1
    cbz w2,.Lcache_miss\@
    str w2,[x1]
.Lnative_quota_bypass\@:
#ifdef LIFT_INDIRECT_STATS
    adrp x1,recomp_indirect_hits
    add x1,x1,:lo12:recomp_indirect_hits
1:  ldxr x2,[x1]
    add x2,x2,#1
    stxr w3,x2,[x1]
    cbnz w3,1b
#endif
    ldp x3,x17,[sp,#16]
    ldp x1,x2,[sp],#32
    br x16
.Lcache_miss\@:
    ldp x3,x17,[sp,#16]
    ldp x1,x2,[sp],#32
#endif
    .endm
    .macro CACHE_STORE
    // Immutable table is populated once at boot in recomp_imm_ic_init(); no runtime cache fills.
    .endm
#else
    .text
    .macro CACHE_FAST slow
    .endm
    .macro CACHE_STORE
    .endm
#endif

    .macro SAVE
    sub  sp, sp, #608
    stp  x29, x30, [sp]
    str  x0,  [sp, #16]
    mrs  x2, nzcv
    str  x2,  [sp, #24]
    stp  x8,  x9,  [sp, #32]
    stp  x10, x11, [sp, #48]
    stp  x12, x13, [sp, #64]
    stp  x14, x15, [sp, #80]
    stp  q0,  q1,  [sp, #96]
    stp  q2,  q3,  [sp, #128]
    stp  q4,  q5,  [sp, #160]
    stp  q6,  q7,  [sp, #192]
    stp  q8,  q9,  [sp, #224]
    stp  q10, q11, [sp, #256]
    stp  q12, q13, [sp, #288]
    stp  q14, q15, [sp, #320]
    stp  q16, q17, [sp, #352]
    stp  q18, q19, [sp, #384]
    stp  q20, q21, [sp, #416]
    stp  q22, q23, [sp, #448]
    stp  q24, q25, [sp, #480]
    stp  q26, q27, [sp, #512]
    stp  q28, q29, [sp, #544]
    stp  q30, q31, [sp, #576]
#ifdef LIFT_EXPERIMENT_FAST_GUEST_CTX
    LIFT_GET_GUEST_CONTEXT_V2 x16
    ldr x3, [sp, #24]
    LIFT_MATERIALIZE_GUEST_FLAGS x16, x3
#else
    bl _recomp_guest_context_v2
    mov x4, x16
    ldr x3, [sp, #24]
    LIFT_MATERIALIZE_GUEST_FLAGS x4, x3
#endif
    .endm

    .macro RESTORE_LIVE
    ldp  q0,  q1,  [sp, #96]
    ldp  q2,  q3,  [sp, #128]
    ldp  q4,  q5,  [sp, #160]
    ldp  q6,  q7,  [sp, #192]
    ldp  q8,  q9,  [sp, #224]
    ldp  q10, q11, [sp, #256]
    ldp  q12, q13, [sp, #288]
    ldp  q14, q15, [sp, #320]
    ldp  q16, q17, [sp, #352]
    ldp  q18, q19, [sp, #384]
    ldp  q20, q21, [sp, #416]
    ldp  q22, q23, [sp, #448]
    ldp  q24, q25, [sp, #480]
    ldp  q26, q27, [sp, #512]
    ldp  q28, q29, [sp, #544]
    ldp  q30, q31, [sp, #576]
    ldp  x8,  x9,  [sp, #32]
    ldp  x10, x11, [sp, #48]
    ldp  x12, x13, [sp, #64]
    ldp  x14, x15, [sp, #80]
    ldr  x0,  [sp, #16]      // guest RIP for the fallback
    ldr  x2,  [sp, #24]
    msr  nzcv, x2            // guest flags last
    .endm

    .macro RELEASE
    ldp  x29, x30, [sp]
    add  sp, sp, #608
    .endm

    .globl _recomp_indirect_call
    .p2align 2
_recomp_indirect_call:
    CACHE_FAST 0
    SAVE
    ldr  x0, [sp, #16]
    bl   me1_diag_block
    bl   recomp_lookup_guest
    mov  x16, x0
    CACHE_STORE
    ldr  x3, [sp, #16]
    movz x17, #0x4000, lsl #16
    cmp  x3, x17
    cset x1, hs               // 1 = host address (JUMP_SLOT bridge); RESTORE_LIVE keeps x1
    RESTORE_LIVE
    cbnz x16, 1f
    cbnz x1, 9f
    RELEASE
    b    _recomp_dispatch_external
1:
    blr  x16                  // incoming LR survives the target thanks to RELEASE below
    RELEASE
    ret
9:
    RELEASE                   // x30 = caller LR again; call the host bridge and come back
    str  x30, [sp, #-16]!
    blr  x0
    ldr  x30, [sp], #16
    ret

    .globl _recomp_indirect_jump
    .p2align 2
_recomp_indirect_jump:
    CACHE_FAST 0
    SAVE
    ldr  x0, [sp, #16]
    bl   me1_diag_block
    bl   recomp_lookup_guest
    mov  x16, x0
    CACHE_STORE
    ldr  x3, [sp, #16]
    movz x17, #0x4000, lsl #16
    cmp  x3, x17
    cset x1, hs
    RESTORE_LIVE
    cbnz x16, 1f
    cbnz x1, 9f
    RELEASE
    b    _recomp_dispatch_external
1:
    RELEASE
    br   x16
9:
    RELEASE
    br   x0
