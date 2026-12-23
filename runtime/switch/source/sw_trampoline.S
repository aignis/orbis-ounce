// SPDX-License-Identifier: GPL-3.0-or-later
#include "guest_context_asm.h"
#include "hle_call.h"
// Each invocation owns arguments, return channels and live guest state on SP.
// No mutable process/TLS mailbox is involved, including nested callbacks/yields.
.text
.macro HLE_SAVE
    sub sp,sp,#HLE_BRIDGE_SIZE
    str x0,[sp,#736]
    str x1,[sp,#744]
    str x2,[sp,#752]
    str x3,[sp,#760]
    str x4,[sp,#768]
    str x5,[sp,#776]
    str x6,[sp,#784]
    str x7,[sp,#792]
    str x16,[sp,#800]
    str x17,[sp,#808]
    str x18,[sp,#816]
    str x29,[sp,#824]
    mrs x16,nzcv
    str x16,[sp,#832]
    mrs x16,fpcr
    mrs x17,fpsr
    str x16,[sp,#720]
    str x17,[sp,#728]
    stp x19,x20,[sp,#0]
    stp x21,x22,[sp,#16]
    stp x23,x24,[sp,#32]
    stp x25,x26,[sp,#48]
    str x30,[sp,#64]
    str xzr,[sp,#72]
    stp x8,x9,[sp,#80]
    stp x10,x11,[sp,#96]
    stp x12,x13,[sp,#112]
    stp x14,x15,[sp,#128]
    stp x27,x28,[sp,#144]
    stp xzr,xzr,[sp,#160]
    stp q0,q1,[sp,#176]
    stp q2,q3,[sp,#208]
    stp q4,q5,[sp,#240]
    stp q6,q7,[sp,#272]
    stp xzr,xzr,[sp,#304]
    stp xzr,xzr,[sp,#320]
    stp q8,q9,[sp,#336]
    stp q10,q11,[sp,#368]
    stp q12,q13,[sp,#400]
    stp q14,q15,[sp,#432]
    stp q16,q17,[sp,#464]
    stp q18,q19,[sp,#496]
    stp q20,q21,[sp,#528]
    stp q22,q23,[sp,#560]
    stp q24,q25,[sp,#592]
    stp q26,q27,[sp,#624]
    stp q28,q29,[sp,#656]
    stp q30,q31,[sp,#688]
#ifdef LIFT_EXPERIMENT_FAST_GUEST_CTX
    LIFT_GET_GUEST_CONTEXT_V2 x16
#else
    bl _recomp_guest_context_v2
#endif
    ldr x3,[sp,#832]
    LIFT_MATERIALIZE_GUEST_FLAGS x16,x3
    ldr x3,[x16,#0x98]
    str x3,[sp,#840]
.endm
.macro HLE_RETURN
    // Callbacks/scheduler initialization may rebind the active CPU context.
    // Restore this activation's flag prefix into the context active on return.
#ifdef LIFT_EXPERIMENT_FAST_GUEST_CTX
    LIFT_GET_GUEST_CONTEXT_V2 x16
#else
    bl _recomp_guest_context_v2
#endif
    ldr x3,[sp,#840]
    str x3,[x16,#0x98]
    ldr x3,[sp,#832]
    LIFT_MATERIALIZE_GUEST_FLAGS x16,x3
    ldp q0,q1,[sp,#176]
    ldp q2,q3,[sp,#208]
    ldp q4,q5,[sp,#240]
    ldp q6,q7,[sp,#272]
    ldp q8,q9,[sp,#336]
    ldp q10,q11,[sp,#368]
    ldp q12,q13,[sp,#400]
    ldp q14,q15,[sp,#432]
    ldp q16,q17,[sp,#464]
    ldp q18,q19,[sp,#496]
    ldp q20,q21,[sp,#528]
    ldp q22,q23,[sp,#560]
    ldp q24,q25,[sp,#592]
    ldp q26,q27,[sp,#624]
    ldp q28,q29,[sp,#656]
    ldp q30,q31,[sp,#688]
    ldr x16,[sp,#720]
    ldr x17,[sp,#728]
    msr fpcr,x16
    msr fpsr,x17
    ldr x17,[sp,#HLE_CALL_FP_SET]
    cbz x17,1f
    ldr d0,[sp,#HLE_CALL_FP_BITS]
1:
    ldr x19,[sp,#HLE_CALL_RET]
    ldr x20,[sp,#8]
    ldp x21,x22,[sp,#16]
    ldp x23,x24,[sp,#32]
    ldp x25,x26,[sp,#48]
    ldr x30,[sp,#64]
    ldp x8,x9,[sp,#80]
    ldp x10,x11,[sp,#96]
    ldp x12,x13,[sp,#112]
    ldp x14,x15,[sp,#128]
    ldp x27,x28,[sp,#144]
    ldr x0,[sp,#736]
    ldr x1,[sp,#744]
    ldr x2,[sp,#752]
    ldr x3,[sp,#760]
    ldr x4,[sp,#768]
    ldr x5,[sp,#776]
    ldr x6,[sp,#784]
    ldr x7,[sp,#792]
    ldr x18,[sp,#816]
    ldr x29,[sp,#824]
    ldr x16,[sp,#832]
    msr nzcv,x16
    ldr x16,[sp,#800]
    ldr x17,[sp,#808]
    add sp,sp,#HLE_BRIDGE_SIZE
    add x26,x26,#8  // consume the one guest CALL return word, exactly once
    ret
.endm
#ifdef ME1_TRAMPOLINE_TOP_DIAG
.macro tramp_diag_inc address, value, status
.Ldiag_retry\@:
    ldxr \value, [\address]
    add \value, \value, #1
    stxr \status, \value, [\address]
    cbnz \status, .Ldiag_retry\@
.endm

.macro tramp_diag_leaf counter
    stp x0, x2, [sp, #-32]!
    adrp x0, g_tramp_diag_on
    ldr w0, [x0, :lo12:g_tramp_diag_on]
    cbz w0, .Ldiag_leaf_done\@
    str x3, [sp, #16]
    adrp x0, \counter
    add x0, x0, :lo12:\counter
    tramp_diag_inc x0, x2, w3
    ldr x3, [sp, #16]
.Ldiag_leaf_done\@:
    ldp x0, x2, [sp], #32
.endm

.global lift_tramp_count_fallback_1657
.type lift_tramp_count_fallback_1657, %function
.p2align 2
lift_tramp_count_fallback_1657:
    adrp x0, g_tramp_fallback_1657
    add x0, x0, :lo12:g_tramp_fallback_1657
    tramp_diag_inc x0, x1, w2
    ret
.size lift_tramp_count_fallback_1657, . - lift_tramp_count_fallback_1657
#endif

.global _recomp_call_shim
.p2align 2
_recomp_call_shim:
    sub sp, sp, #16
    mrs x16, nzcv
    str x16, [sp]
#ifdef ME1_TRAMPOLINE_TOP_DIAG
    adrp x16, g_tramp_diag_on
    ldr w16, [x16, :lo12:g_tramp_diag_on]
    cbz w16, .Ldiag_plt_done
    stp x2, x3, [sp, #-16]!
    adrp x16, lift_fast_plt_base
    ldr x16, [x16, :lo12:lift_fast_plt_base]
    sub x2, x1, x16
    mov x3, #2048
    tst x2, #15
    b.ne .Ldiag_plt_bucket
    lsr x2, x2, #4
    cmp x2, x3
    csel x3, x2, x3, lo
.Ldiag_plt_bucket:
    adrp x16, g_tramp_plt_hits
    add x16, x16, :lo12:g_tramp_plt_hits
    add x16, x16, x3, lsl #3
    tramp_diag_inc x16, x2, w3
    ldp x2, x3, [sp], #16
    ldr x16, [sp]
    msr nzcv, x16
.Ldiag_plt_done:
#endif
#ifdef ME1_F2A_CALL_SHIM
    adrp x2, lift_fast_gate
    ldr w2, [x2, :lo12:lift_fast_gate]
    cbz w2, .Lfast_slow
    adrp x2, lift_fast_plt_bounds
    add x2, x2, :lo12:lift_fast_plt_bounds
    ldp x2, x16, [x2]
    sub x3, x1, x2
    ror x3, x3, #4
    cmp x3, x16
    b.hs .Lfast_slow
#else
    adrp x2, lift_fast_hle_enabled
    ldr w2, [x2, :lo12:lift_fast_hle_enabled]
    cbz w2, .Lfast_slow
    adrp x2, lift_hle_limit
    ldr w2, [x2, :lo12:lift_hle_limit]
    cbnz w2, .Lfast_slow
    adrp x2, lift_fast_trace_left
    ldr w2, [x2, :lo12:lift_fast_trace_left]
    cbnz w2, .Lfast_slow
    adrp x2, lift_fast_diag_block
    ldr w2, [x2, :lo12:lift_fast_diag_block]
    cbnz w2, .Lfast_slow
    adrp x2, lift_fast_heap_stats_ptr
    ldr x2, [x2, :lo12:lift_fast_heap_stats_ptr]
    cbz x2, .Lfast_stats_ok
    ldr w2, [x2]
    cbnz w2, .Lfast_slow
.Lfast_stats_ok:
    adrp x2, lift_fast_plt_base
    ldr x2, [x2, :lo12:lift_fast_plt_base]
    subs x3, x1, x2
    b.lo .Lfast_slow
    tst x3, #15
    b.ne .Lfast_slow
    lsr x3, x3, #4
    adrp x2, lift_fast_tbl_count
    ldr x2, [x2, :lo12:lift_fast_tbl_count]
    cmp x3, x2
    b.hs .Lfast_slow
#endif
    adrp x2, lift_fast_tbl
    add x2, x2, :lo12:lift_fast_tbl
    ldr x16, [x2, x3, lsl #3]
    cbz x16, .Lfast_slow
#ifdef ME1_FAST_TRAMP_LEAF
    tbnz x16, #1, .Ltramp_leaf
.Lfast_table_fn:
#endif
    and x17, x16, #1
    bic x16, x16, #3
#if defined(LIFT_FAST_MEMCPY_LEAF) && LIFT_FAST_MEMCPY_LEAF
    adrp x0, lift_fast_memcpy
    add x0, x0, :lo12:lift_fast_memcpy
    cmp x16, x0
    b.ne .Lfast_frame
    cmp x22, #4096
    b.hi .Lmemcpy_miss_size

    // Keep fast_gok's strict source offset check even for zero-length copies.
    mov x0, #0xe0000000
    cmp x23, x0
    b.hs .Lmemcpy_miss_bounds
    adds x2, x23, x22
    b.cs .Lmemcpy_miss_bounds
    cmp x2, x0
    b.hi .Lmemcpy_miss_bounds

    // Writes ending before the T351 arena need no renderer invalidation.
    adds x3, x24, x22
    b.cs .Lmemcpy_miss_bounds
#ifdef ME1_TRAMPOLINE_TOP_DIAG
    cmp x24, x0
    b.hs .Lmemcpy_miss_bounds
    cmp x3, x0
    b.hi .Lmemcpy_miss_bounds
#endif
    mov x0, #0x40000000
    cmp x3, x0
    b.hi .Lmemcpy_miss_t351
    cmp x24, x23
    b.ls .Lmemcpy_leaf_copy
    cmp x24, x2
    b.lo .Lmemcpy_miss_overlap

.Lmemcpy_leaf_copy:
#ifdef ME1_TRAMPOLINE_TOP_DIAG
    tramp_diag_leaf g_tramp_hit_leaf
#endif
    add x2, x28, x23
    add x3, x28, x24
    mov x0, x22
    cmp x0, #16
    b.lo .Lmemcpy_leaf_tail
.Lmemcpy_leaf_loop:
    ldp x16, x17, [x2], #16
    stp x16, x17, [x3], #16
    sub x0, x0, #16
    cmp x0, #16
    b.hs .Lmemcpy_leaf_loop
.Lmemcpy_leaf_tail:
    tbz x0, #3, .Lmemcpy_leaf_tail4
    ldr x16, [x2], #8
    str x16, [x3], #8
.Lmemcpy_leaf_tail4:
    tbz x0, #2, .Lmemcpy_leaf_tail2
    ldr w16, [x2], #4
    str w16, [x3], #4
.Lmemcpy_leaf_tail2:
    tbz x0, #1, .Lmemcpy_leaf_tail1
    ldrh w16, [x2], #2
    strh w16, [x3], #2
.Lmemcpy_leaf_tail1:
    tbz x0, #0, .Lmemcpy_leaf_done
    ldrb w16, [x2]
    strb w16, [x3]
.Lmemcpy_leaf_done:
    mov x19, x24
    b .Lfast_return
#ifdef ME1_TRAMPOLINE_TOP_DIAG
.Lmemcpy_miss_size:
    tramp_diag_leaf g_tramp_miss_size
    b .Lfast_frame
.Lmemcpy_miss_bounds:
    tramp_diag_leaf g_tramp_miss_bounds
    b .Lfast_frame
.Lmemcpy_miss_t351:
    tramp_diag_leaf g_tramp_miss_t351
    b .Lfast_frame
.Lmemcpy_miss_overlap:
    tramp_diag_leaf g_tramp_miss_overlap
#else
.Lmemcpy_miss_size:
.Lmemcpy_miss_bounds:
.Lmemcpy_miss_t351:
.Lmemcpy_miss_overlap:
#endif
.Lfast_frame:
#endif
#ifdef ME1_FAST_TRAMP_LEAF
.Lfast_save608:
#endif
    sub sp, sp, #608
    stp x8, x9, [sp]
    stp x10, x11, [sp, #16]
    stp x12, x13, [sp, #32]
    stp x14, x15, [sp, #48]
    stp x29, x30, [sp, #64]
    stp q0, q1, [sp, #80]
    stp q2, q3, [sp, #112]
    stp q4, q5, [sp, #144]
    stp q6, q7, [sp, #176]
    stp q8, q9, [sp, #208]
    stp q10, q11, [sp, #240]
    stp q12, q13, [sp, #272]
    stp q14, q15, [sp, #304]
    stp q16, q17, [sp, #336]
    stp q18, q19, [sp, #368]
    stp q20, q21, [sp, #400]
    stp q22, q23, [sp, #432]
    stp q24, q25, [sp, #464]
    stp q26, q27, [sp, #496]
    stp q28, q29, [sp, #528]
    stp q30, q31, [sp, #560]
    mrs x2, fpcr
    mrs x3, fpsr
    str x2, [sp, #592]
    str x3, [sp, #600]
    orr x29, x1, x17, lsl #63
#ifdef LIFT_CALL_DIAGNOSTICS
    // Opt-in per-call terminal metadata; all guest FP state is already saved.
    sub sp,sp,#16
    str x16,[sp]
    and x0,x29,#0x7fffffffffffffff
    ldr x1,[x28,x26]
    mov x2,x24
    bl lift_terminal_fast_enter
    ldr x16,[sp]
    add sp,sp,#16
#endif
#if defined(LIFT_DIAG_MAIN_CPU) && LIFT_DIAG_MAIN_CPU
    mrs x9, cntpct_el0
    stp x16, x9, [sp, #-16]!
#endif
    mov x0, x28
    mov x1, x24
    mov x2, x23
    mov x3, x22
    blr x16
#if defined(LIFT_DIAG_MAIN_CPU) && LIFT_DIAG_MAIN_CPU
    ldp x16, x17, [sp], #16
#endif
    tbz x29, #63, .Lfast_success
    cmn x0, #1
    b.ne .Lfast_success
    and x1, x29, #0x7fffffffffffffff
    mov x0, xzr
    ldr x2, [sp, #592]
    ldr x3, [sp, #600]
    msr fpcr, x2
    msr fpsr, x3
    ldp q8, q9, [sp, #208]
    ldp q10, q11, [sp, #240]
    ldp q12, q13, [sp, #272]
    ldp q14, q15, [sp, #304]
    ldp q16, q17, [sp, #336]
    ldp q18, q19, [sp, #368]
    ldp q20, q21, [sp, #400]
    ldp q22, q23, [sp, #432]
    ldp q24, q25, [sp, #464]
    ldp q26, q27, [sp, #496]
    ldp q28, q29, [sp, #528]
    ldp q30, q31, [sp, #560]
    ldp q0, q1, [sp, #80]
    ldp q2, q3, [sp, #112]
    ldp q4, q5, [sp, #144]
    ldp q6, q7, [sp, #176]
    ldp x29, x30, [sp, #64]
    ldp x14, x15, [sp, #48]
    ldp x12, x13, [sp, #32]
    ldp x10, x11, [sp, #16]
    ldp x8, x9, [sp]
    add sp, sp, #608
    b .Lfast_slow
.Lfast_success:
    mov x19, x0
#if defined(LIFT_DIAG_MAIN_CPU) && LIFT_DIAG_MAIN_CPU
    and x0, x29, #0x7fffffffffffffff
    mov x1, x16
    mov x2, x17
    mrs x3, cntpct_el0
    bl lift_diag_main_cpu_fast_hle
#endif
#ifdef LIFT_CALL_DIAGNOSTICS
    bl lift_terminal_fast_leave
    bl lift_fast_count_local
#endif
    ldr x2, [sp, #592]
    ldr x3, [sp, #600]
    msr fpcr, x2
    msr fpsr, x3
    ldp q8, q9, [sp, #208]
    ldp q10, q11, [sp, #240]
    ldp q12, q13, [sp, #272]
    ldp q14, q15, [sp, #304]
    ldp q16, q17, [sp, #336]
    ldp q18, q19, [sp, #368]
    ldp q20, q21, [sp, #400]
    ldp q22, q23, [sp, #432]
    ldp q24, q25, [sp, #464]
    ldp q26, q27, [sp, #496]
    ldp q28, q29, [sp, #528]
    ldp q30, q31, [sp, #560]
    ldp q0, q1, [sp, #80]
    ldp q2, q3, [sp, #112]
    ldp q4, q5, [sp, #144]
    ldp q6, q7, [sp, #176]
    ldp x29, x30, [sp, #64]
    ldp x14, x15, [sp, #48]
    ldp x12, x13, [sp, #32]
    ldp x10, x11, [sp, #16]
    ldp x8, x9, [sp]
    add sp, sp, #608
.Lfast_return:
    add x26, x26, #8
    ldr x16, [sp]
    msr nzcv, x16
    add sp, sp, #16
    ret
.Lfast_slow:
    ldr x16, [sp]
    msr nzcv, x16
    add sp, sp, #16
    HLE_SAVE
    ldr x0,[sp,#736]
    ldr x1,[sp,#744]
    mov x2,sp
    bl host_shim_hit
    HLE_RETURN
#ifdef ME1_FAST_TRAMP_LEAF
// Only the matching imports are tagged by lift_fast_init.
.Ltramp_leaf:
#ifdef ME1_FAST_TRAMP_SYNC
    cmp x3, #4
    b.eq lift_tramp_sync_threadid
    cmp x3, #14
    b.eq lift_tramp_sync_mutex
    cmp x3, #31
    b.eq lift_tramp_sync_mutex
    cmp x3, #105
    b.eq lift_tramp_sync_mutex
    cmp x3, #108
    b.eq lift_tramp_sync_mutex
#endif
    cmp x3, #534
    b.eq .Ltramp_read_tsc
    cmp x3, #91
    b.eq .Ltramp_isfinitef
    cmp x3, #92
    b.eq .Ltramp_isnanf

    // _Towctrans: mirror the ASCII arm of lift_fast_towctrans_eval.
    and w0, w24, #0xffff
    cmp w0, #0x80
    b.hs .Lfast_table_fn
    cmp x23, #2
    b.eq .Ltramp_towupper
    cmp x23, #1
    b.ne .Lfast_table_fn
    sub w2, w0, #65
    add w3, w0, #32
    b .Ltramp_towselect
.Ltramp_towupper:
    sub w2, w0, #97
    sub w3, w0, #32
.Ltramp_towselect:
    cmp w2, #25
    csel w19, w3, w0, ls
    b .Lfast_return

.Ltramp_isfinitef:
    fmov w0, s0
    and w0, w0, #0x7f800000
    mov w2, #0x7f800000
    cmp w0, w2
    cset x19, ne
    b .Lfast_return

.Ltramp_isnanf:
    fmov w0, s0
    and w0, w0, #0x7fffffff
    mov w2, #0x7f800000
    cmp w0, w2
    cset x19, hi
    b .Lfast_return

.Ltramp_read_tsc:
    mrs x19, cntpct_el0
    b .Lfast_return

#ifdef ME1_FAST_TRAMP_SYNC
.hidden lift_tramp_sync_slot
.macro tramp_sync_slot reg, low
#ifdef __SWITCH__
    mrs \reg, tpidrro_el0
    ldr \reg, [\reg, #504]
#else
    mrs \reg, tpidr_el0
#endif
    add \reg, \reg, #:tprel_hi12:lift_tramp_sync_slot
    ldr \low, [\reg, #:tprel_lo12_nc:lift_tramp_sync_slot]
.endm

lift_tramp_sync_threadid:
    tramp_sync_slot x0, w0
    add w19, w0, #0x100
    b .Lfast_return

lift_tramp_sync_mutex:
    // Preserve x1 (PLT site), x16 (tagged C handler) and all guest arguments.
    cbz x28, .Lfast_table_fn
    cbz x24, .Lfast_table_fn
    tst x24, #7
    b.ne .Lfast_table_fn
    mov x2, #0xe0000000
    cmp x24, x2
    b.hs .Lfast_table_fn
    add x0, x28, x24
    ldar x2, [x0]
    lsr x17, x2, #48
    mov w0, #0x5359
    cmp w17, w0
    b.ne .Lfast_table_fn
    uxth w2, w2
    cbz w2, .Lfast_table_fn
    cmp w2, #8192
    b.hs .Lfast_table_fn
    adrp x0, me1_sync_state
    add x0, x0, :lo12:me1_sync_state
    add x0, x0, x2, lsl #3

    // Packed state from lift_sync_fast.h: active, no waiters, count, owner.
    tramp_sync_slot x2, w2
    orr x2, x2, #0x100000000
    orr x2, x2, #0x8000000000000000
    mov w17, #-100
    orr x17, x17, #0x8000000000000000
    cmp x3, #14
    b.eq .Ltramp_sync_unlock
    cmp x3, #105
    b.eq .Ltramp_sync_unlock

    // Acquire lock with a single LL/SC compare-exchange attempt.
    ldaxr x3, [x0]
    cmp x3, x17
    b.ne .Ltramp_sync_mismatch
    stxr w17, x2, [x0]
    b .Ltramp_sync_result
.Ltramp_sync_unlock:
    ldxr x3, [x0]
    cmp x3, x2
    b.ne .Ltramp_sync_mismatch
    stlxr w3, x17, [x0]
    mov w17, w3
.Ltramp_sync_result:
    cbnz w17, .Lfast_table_fn
    mov x19, xzr
    b .Lfast_return
.Ltramp_sync_mismatch:
    clrex
    b .Lfast_table_fn
#endif

#ifdef ME1_TRAMP_BENCH
// AAPCS wrapper with identical dispatch for all four measured bodies.
.global lift_tramp_bench_sample
.type lift_tramp_bench_sample, %function
.p2align 2
lift_tramp_bench_sample:
    stp x19, x26, [sp, #-32]!
    str x30, [sp, #16]
    mov x26, xzr
    adr x9, .Lbench_targets
    ldrsw x10, [x9, x0, lsl #2]
    add x9, x9, x10
    blr x9
    ldr x30, [sp, #16]
    ldp x19, x26, [sp], #32
    ret
.Lbench_targets:
    .word .Lbench_empty - .Lbench_targets
    .word .Lbench_leaf - .Lbench_targets
    .word .Lbench_fast608 - .Lbench_targets
    .word .Lbench_hle - .Lbench_targets
.Lbench_empty:
    ret
.Lbench_leaf:
    mrs x16, nzcv
    str x16, [sp, #-16]!
    b .Ltramp_read_tsc
.Lbench_fast608:
    mrs x16, nzcv
    str x16, [sp, #-16]!
    adr x16, .Lbench_read_tsc
    mov x17, xzr
    mov x1, xzr
    b .Lfast_save608
.Lbench_hle:
    HLE_SAVE
    bl .Lbench_read_tsc
    str x0, [sp, #HLE_CALL_RET]
    str xzr, [sp, #HLE_CALL_FP_SET]
    HLE_RETURN
.Lbench_read_tsc:
    mrs x0, cntpct_el0
    ret
.size lift_tramp_bench_sample, . - lift_tramp_bench_sample
#endif
#endif

.global _recomp_dispatch_external
.p2align 2
_recomp_dispatch_external:
    HLE_SAVE
    ldr x0,[sp,#736]
    ldr x1,[sp,#56]
    mov x2,sp
    bl me1_dispatch_external_c
    HLE_RETURN

// C -> guest with the prologue the Orbis crt expects:
//   x0=fn, x1=base, x2=guest sp, x3=FS, x4=RDI (arg block), x5=RSI (argp)
    .globl call_guest_prologue
    .p2align 2
call_guest_prologue:
    stp  x19, x20, [sp, #-176]!
    stp  x21, x22, [sp, #16]
    stp  x23, x24, [sp, #32]
    stp  x25, x26, [sp, #48]
    stp  x27, x28, [sp, #64]
    stp  x29, x30, [sp, #80]
#ifdef ME1_CTX_INLINE
    bl lift_guest_context_ensure_active
#endif
    stp d8,d9,[sp,#96]
    stp d10,d11,[sp,#112]
    stp d12,d13,[sp,#128]
    stp d14,d15,[sp,#144]
    mrs x17,fpcr
    str x17,[sp,#160]
    mrs x17,fpsr
    str x17,[sp,#168]
    mov  x9, x0
    mov  x28, x1
    mov  x26, x2
    mov  x27, x3
    mov  x24, x4
    mov  x23, x5
    mov  x29, xzr
    mov  x19, xzr
    mov  x20, xzr
    mov  x21, xzr
    mov  x22, xzr
    mov  x25, xzr
#ifdef LIFT_EXPERIMENT_FAST_GUEST_CTX
    LIFT_GET_GUEST_CONTEXT_V2 x4
#else
    stp x16, x30, [sp, #-16]!
    bl _recomp_guest_context_v2
    mov x4, x16
    ldp x16, x30, [sp], #16
#endif
    ldr x17, [x4, #0x330]
    msr nzcv, x17
    blr  x9
    mrs x17, nzcv
#ifdef LIFT_EXPERIMENT_FAST_GUEST_CTX
    LIFT_GET_GUEST_CONTEXT_V2 x4
#else
    stp x16, x30, [sp, #-16]!
    bl _recomp_guest_context_v2
    mov x4, x16
    ldp x16, x30, [sp], #16
#endif
    str x17, [x4, #0x330]
    mov  x9, x19
    ldr x17,[sp,#160]
    msr fpcr,x17
    ldr x17,[sp,#168]
    msr fpsr,x17
    ldp d14,d15,[sp,#144]
    ldp d12,d13,[sp,#128]
    ldp d10,d11,[sp,#112]
    ldp d8,d9,[sp,#96]
    ldp  x29, x30, [sp, #80]
    ldp  x27, x28, [sp, #64]
    ldp  x25, x26, [sp, #48]
    ldp  x23, x24, [sp, #32]
    ldp  x21, x22, [sp, #16]
    ldp  x19, x20, [sp], #176
    mov  x0, x9
    ret

// ---- remaining runtime helpers: stubs for now ------------------------------
    .macro RECOMP_STUB name
    .globl \name
    .p2align 2
\name:
    adr x16, 9f
    b lift_stub_common
9: .asciz "\name"
    .endm

    RECOMP_STUB _recomp_enter_guest
    RECOMP_STUB _recomp_guest_setjmp
    RECOMP_STUB _recomp_guest_do_longjmp
    RECOMP_STUB _recomp_save_jmp_record
    RECOMP_STUB _recomp_spin_pause_impl
    RECOMP_STUB _recomp_spin_pause_sleep
    RECOMP_STUB _recomp_vaeskeygenassist
    RECOMP_STUB _recomp_vaeskeygenassist_impl
#ifndef LIFT_PROFILE_ME2
    RECOMP_STUB _recomp_vpcmpe_stri
#endif
    RECOMP_STUB _recomp_vpcmpe_stri_impl
#ifndef LIFT_PROFILE_ME2
    RECOMP_STUB _recomp_vpcmpistri
#endif
    RECOMP_STUB _recomp_vpcmpistri_impl
    RECOMP_STUB _recomp_x87_fcos
    RECOMP_STUB _recomp_x87_fcos_impl
