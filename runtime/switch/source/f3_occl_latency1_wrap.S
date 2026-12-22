// SPDX-License-Identifier: GPL-3.0-or-later
// F3 1-frame occlusion query latency wrappers for _fn_0x1637540 and _fn_0x12281a0.
// Off by default; active only when g_f3_occl_latency1_active != 0 (Normandy latched).
.text
.balign 16
.global __wrap__fn_0x1637540
.type __wrap__fn_0x1637540, %function
__wrap__fn_0x1637540:
    adrp    x0, g_f3_occl_stats
    add     x0, x0, :lo12:g_f3_occl_stats
    ldr     w1, [x0, #84]
    add     w1, w1, #1
    str     w1, [x0, #84]
    ldr     x1, [x28, x26]
    movz    x2, #0xaa72
    movk    x2, #0xe7, lsl #16
    cmp     x1, x2
    b.ne    2f
    ldr     w1, [x0, #88]
    add     w1, w1, #1
    str     w1, [x0, #88]
    b       1f
2:
    movz    x2, #0x9141
    movk    x2, #0x146, lsl #16
    cmp     x1, x2
    b.eq    3f
    movz    x2, #0xab7e
    movk    x2, #0x146, lsl #16
    cmp     x1, x2
    b.ne    1f
3:
    ldr     w1, [x0, #120]
    add     w1, w1, #1
    str     w1, [x0, #120]
1:
#ifdef ME1_F3_OCCL_DIAG_NO_EARLY_FLIP
    b       .Lcall_real_1637540
#else
    adrp    x0, g_f3_occl_latency1_active
    ldr     w0, [x0, :lo12:g_f3_occl_latency1_active]
    cbz     w0, .Lexit_flag
    cbz     w22, .Lexit_bwait0

    // Save Thor caller-saved regs (x8..x18, x29, x30) before probing q_cur.
    sub     sp, sp, #112
    stp     x8,  x9,  [sp, #0]
    stp     x10, x11, [sp, #16]
    stp     x12, x13, [sp, #32]
    stp     x14, x15, [sp, #48]
    stp     x16, x17, [sp, #64]
    stp     x18, x29, [sp, #80]
    str     x30,      [sp, #96]

    // Probe q_cur readiness: w6 = 0 (pending), 1 (cached), 2 (bit63==1).
    mov     w6, #0
    add     x1, x28, x24
    ldrb    w0, [x1, #0x140]
    cbz     w0, .Lprobe_zpass
    mov     w6, #1
    b       .Lprobe_caller

.Lprobe_zpass:
    // Check if all 8 ZPass pairs (Query+0x10..0x8f) have bit63 == 1.
    ldp     x2, x3, [x1, #0x10]
    ldp     x4, x5, [x1, #0x20]
    and     x2, x2, x3
    and     x4, x4, x5
    ldp     x6, x7, [x1, #0x30]
    ldp     x9, x10, [x1, #0x40]
    and     x2, x2, x4
    and     x6, x6, x7
    and     x9, x9, x10
    and     x2, x2, x6
    ldp     x3, x4, [x1, #0x50]
    ldp     x5, x6, [x1, #0x60]
    and     x2, x2, x9
    and     x3, x3, x4
    and     x5, x5, x6
    ldp     x7, x9, [x1, #0x70]
    ldp     x10, x11, [x1, #0x80]
    and     x2, x2, x3
    and     x5, x5, x7
    and     x9, x9, x10
    and     x2, x2, x5
    and     x2, x2, x9
    and     x2, x2, x11
    lsr     x2, x2, #63
    lsl     w6, w2, #1

.Lprobe_caller:
    // Validate known UE3 occlusion history callers even when q_cur is ready.
    ldr     x0, [x28, x26]
    movz    x1, #0xaa72
    movk    x1, #0xe7, lsl #16
    cmp     x0, x1
    b.ne    .Lcheck_caller2
    add     x2, x15, x20, lsl #3
    mov     x5, #0          // pool_rdi_caller = 0 for caller1 (0xe7aa72)
    b       .Lcheck_hist

.Lcheck_caller2:
    movz    x1, #0x166a
    movk    x1, #0x123, lsl #16
    cmp     x0, x1
    b.ne    .Lcheck_caller3
    add     x2, x12, x13, lsl #3
    add     x5, x20, #0x98  // pool_rdi_caller = x20 + 0x98 (code_302.s:74316,75145) for caller2 (0x123166a)
    b       .Lcheck_hist

.Lcheck_caller3:
    movz    x1, #0x9141
    movk    x1, #0x146, lsl #16
    cmp     x0, x1
    b.eq    .Lcaller_1468400
    movz    x1, #0xab7e
    movk    x1, #0x146, lsl #16
    cmp     x0, x1
    b.ne    .Lexit_caller
.Lcaller_1468400:
    // _fn_0x1468400 (code_339.s:2700,7944): 32-byte entry at x21+x19, q_cur at +0x10.
    add     x2, x21, x19
    add     x2, x2, #8
    mov     x5, #1          // sentinel: no WasOccluded at hist+0x1c

.Lcheck_hist:
    add     x3, x28, x2
    ldr     x4, [x3, #0x08]
    cmp     x4, x24
    b.ne    .Lexit_hist

    mov     x0, x28         // membase
    mov     x1, x26         // guest_rsp
    // x2 already holds hist
    mov     x3, x24         // q_cur
    mov     x4, x23         // out_pixels_addr
    // x5 already holds pool_rdi_caller, w6 holds cur_ready_kind
    bl      f3_occl_latency1_on_query

    cmn     w0, #1
    b.eq    .Ldelegate_real

    mov     w19, w0
    ldp     x8,  x9,  [sp, #0]
    ldp     x10, x11, [sp, #16]
    ldp     x12, x13, [sp, #32]
    ldp     x14, x15, [sp, #48]
    ldp     x16, x17, [sp, #64]
    ldp     x18, x29, [sp, #80]
    ldr     x30,      [sp, #96]
    add     sp, sp, #112
    add     x26, x26, #8
    ret

.Ldelegate_real:
    ldp     x8,  x9,  [sp, #0]
    ldp     x10, x11, [sp, #16]
    ldp     x12, x13, [sp, #32]
    ldp     x14, x15, [sp, #48]
    ldp     x16, x17, [sp, #64]
    ldp     x18, x29, [sp, #80]
    ldr     x30,      [sp, #96]
    add     sp, sp, #112
    b       .Lcall_real_1637540

.Lexit_flag:
    adrp    x0, g_f3_occl_stats
    add     x0, x0, :lo12:g_f3_occl_stats
    ldr     w1, [x0, #40]
    add     w1, w1, #1
    str     w1, [x0, #40]
    b       .Lcall_real_1637540

.Lexit_bwait0:
    adrp    x0, g_f3_occl_stats
    add     x0, x0, :lo12:g_f3_occl_stats
    ldr     w1, [x0, #44]
    add     w1, w1, #1
    str     w1, [x0, #44]
    b       .Lcall_real_1637540

.Lexit_ready_fast:
    adrp    x0, g_f3_occl_stats
    add     x0, x0, :lo12:g_f3_occl_stats
    ldr     w1, [x0, #48]
    add     w1, w1, #1
    str     w1, [x0, #48]
    b       .Lcall_real_1637540

.Lexit_caller:
    adrp    x0, g_f3_occl_stats
    add     x0, x0, :lo12:g_f3_occl_stats
    ldr     w1, [x0, #52]
    add     w1, w1, #1
    str     w1, [x0, #52]
    cbnz    w6, .Ldelegate_real
    b       .Lret_false

.Lexit_hist:
    adrp    x0, g_f3_occl_stats
    add     x0, x0, :lo12:g_f3_occl_stats
    ldr     w1, [x0, #56]
    add     w1, w1, #1
    str     w1, [x0, #56]
    cbnz    w6, .Ldelegate_real
.Lret_false:
    ldp     x8,  x9,  [sp, #0]
    ldp     x10, x11, [sp, #16]
    ldp     x12, x13, [sp, #32]
    ldp     x14, x15, [sp, #48]
    ldp     x16, x17, [sp, #64]
    ldp     x18, x29, [sp, #80]
    ldr     x30,      [sp, #96]
    add     sp, sp, #112
    mov     w19, #0
    add     x26, x26, #8
    ret
#endif

.Lcall_real_1637540:
    sub     sp, sp, #32
    stp     x23, x24, [sp, #0]
    str     x30,      [sp, #16]
    bl      __real__fn_0x1637540
    ldr     x9,       [sp, #0]
    ldr     x30,      [sp, #16]
    adrp    x10, g_f3_occl_stats
    add     x10, x10, :lo12:g_f3_occl_stats
    cbnz    w19, 10f
    ldr     w11, [x10, #100]
    add     w11, w11, #1
    str     w11, [x10, #100]
    add     sp, sp, #32
    ret
10:
    cbz     x9, 11f
    ldr     w11, [x28, x9]
    cbz     w11, 11f
    ldr     w11, [x10, #108]
    add     w11, w11, #1
    str     w11, [x10, #108]
    b       12f
11:
    ldr     w11, [x10, #104]
    add     w11, w11, #1
    str     w11, [x10, #104]
12:
#ifdef ME1_F3_OCCL_LATENCY1
    ldr     x11, [sp, #8]
    add     sp, sp, #32
    sub     sp, sp, #688
    stp     x0,  x1,  [sp, #0]
    stp     x2,  x3,  [sp, #16]
    stp     x4,  x5,  [sp, #32]
    stp     x6,  x7,  [sp, #48]
    stp     x8,  x9,  [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x16, x17, [sp, #128]
    stp     x18, x29, [sp, #144]
    mrs     x10, nzcv
    stp     x30, x10, [sp, #160]
    stp     q0,  q1,  [sp, #176]
    stp     q2,  q3,  [sp, #208]
    stp     q4,  q5,  [sp, #240]
    stp     q6,  q7,  [sp, #272]
    stp     q8,  q9,  [sp, #304]
    stp     q10, q11, [sp, #336]
    stp     q12, q13, [sp, #368]
    stp     q14, q15, [sp, #400]
    stp     q16, q17, [sp, #432]
    stp     q18, q19, [sp, #464]
    stp     q20, q21, [sp, #496]
    stp     q22, q23, [sp, #528]
    stp     q24, q25, [sp, #560]
    stp     q26, q27, [sp, #592]
    stp     q28, q29, [sp, #624]
    stp     q30, q31, [sp, #656]
    mov     x0, x28
    mov     x1, x11
    mov     x2, x9
    bl      f3_occl_lat1_on_real_ret1
    ldp     q0,  q1,  [sp, #176]
    ldp     q2,  q3,  [sp, #208]
    ldp     q4,  q5,  [sp, #240]
    ldp     q6,  q7,  [sp, #272]
    ldp     q8,  q9,  [sp, #304]
    ldp     q10, q11, [sp, #336]
    ldp     q12, q13, [sp, #368]
    ldp     q14, q15, [sp, #400]
    ldp     q16, q17, [sp, #432]
    ldp     q18, q19, [sp, #464]
    ldp     q20, q21, [sp, #496]
    ldp     q22, q23, [sp, #528]
    ldp     q24, q25, [sp, #560]
    ldp     q26, q27, [sp, #592]
    ldp     q28, q29, [sp, #624]
    ldp     q30, q31, [sp, #656]
    ldp     x30, x10, [sp, #160]
    msr     nzcv, x10
    ldp     x0,  x1,  [sp, #0]
    ldp     x2,  x3,  [sp, #16]
    ldp     x4,  x5,  [sp, #32]
    ldp     x6,  x7,  [sp, #48]
    ldp     x8,  x9,  [sp, #64]
    ldp     x10, x11, [sp, #80]
    ldp     x12, x13, [sp, #96]
    ldp     x14, x15, [sp, #112]
    ldp     x16, x17, [sp, #128]
    ldp     x18, x29, [sp, #144]
    add     sp, sp, #688
#else
    add     sp, sp, #32
#endif
    ret
.size __wrap__fn_0x1637540, .-__wrap__fn_0x1637540

.balign 16
.global __wrap__fn_0x12281a0
.type __wrap__fn_0x12281a0, %function
__wrap__fn_0x12281a0:
#ifdef ME1_F3_OCCL_DIAG_NO_EARLY_FLIP
    b       __real__fn_0x12281a0
#else
    adrp    x0, g_f3_occl_latency1_active
    ldr     w0, [x0, :lo12:g_f3_occl_latency1_active]
    cbz     w0, .Lfallback_release

    ldr     x2, [x28, x23]
    cbz     x2, .Lfallback_release

    sub     sp, sp, #112
    stp     x8,  x9,  [sp, #0]
    stp     x10, x11, [sp, #16]
    stp     x12, x13, [sp, #32]
    stp     x14, x15, [sp, #48]
    stp     x16, x17, [sp, #64]
    stp     x18, x29, [sp, #80]
    str     x30,      [sp, #96]

    mov     x0, x28         // membase
    mov     x1, x23         // q_ptr_addr
    // x2 already holds q
    mov     x3, x24         // pool_rdi (guest RDI / this)
    bl      f3_occl_latency1_should_retain

    ldp     x8,  x9,  [sp, #0]
    ldp     x10, x11, [sp, #16]
    ldp     x12, x13, [sp, #32]
    ldp     x14, x15, [sp, #48]
    ldp     x16, x17, [sp, #64]
    ldp     x18, x29, [sp, #80]
    ldr     x30,      [sp, #96]
    add     sp, sp, #112
    cbz     w0, .Lfallback_release

    add     x26, x26, #8
    ret

.Lfallback_release:
    b       __real__fn_0x12281a0
#endif
.size __wrap__fn_0x12281a0, .-__wrap__fn_0x12281a0

// void f3_occl_real_release_query(uint64_t membase, uint64_t guest_rsp, uint64_t query_val, uint64_t pool_rdi)
.balign 16
.global f3_occl_real_release_query
.type f3_occl_real_release_query, %function
f3_occl_real_release_query:
    sub     sp, sp, #96
    stp     x19, x20, [sp, #0]
    stp     x21, x22, [sp, #16]
    stp     x23, x24, [sp, #32]
    stp     x25, x26, [sp, #48]
    stp     x27, x28, [sp, #64]
    stp     x29, x30, [sp, #80]

    mov     x28, x0         // membase
    sub     x26, x1, #16    // temporary guest frame below guest_rsp
    add     x23, x26, #8    // &tmp_query_slot
    mov     x24, x3         // guest RDI (this / query pool)
    str     x2,  [x28, x23] // tmp_query_slot = query_val
    str     xzr, [x28, x26] // dummy guest return addr
    bl      __real__fn_0x12281a0

    ldp     x19, x20, [sp, #0]
    ldp     x21, x22, [sp, #16]
    ldp     x23, x24, [sp, #32]
    ldp     x25, x26, [sp, #48]
    ldp     x27, x28, [sp, #64]
    ldp     x29, x30, [sp, #80]
    add     sp, sp, #96
    ret
.size f3_occl_real_release_query, .-f3_occl_real_release_query

.balign 16
.global __wrap__fn_0x1231250
.type __wrap__fn_0x1231250, %function
__wrap__fn_0x1231250:
    sub     sp, sp, #32
    stp     x9, x10, [sp, #0]
    str     x11, [sp, #16]

    adrp    x9, g_f3_occl_stats
    add     x9, x9, :lo12:g_f3_occl_stats
    ldr     w10, [x9, #72]
    add     w10, w10, #1
    str     w10, [x9, #72]

    ldr     x10, [x28, x26]
    movz    x11, #0x7d2d
    movk    x11, #0x123, lsl #16
    cmp     x10, x11
    b.ne    1f
    ldr     w10, [x9, #76]
    add     w10, w10, #1
    str     w10, [x9, #76]
    b       2f
1:
    movz    x11, #0x4da4
    movk    x11, #0x149, lsl #16
    cmp     x10, x11
    b.ne    2f
    ldr     w10, [x9, #80]
    add     w10, w10, #1
    str     w10, [x9, #80]
2:
    adrp    x9, g_f3_occl_latency1_active
    ldr     w9, [x9, :lo12:g_f3_occl_latency1_active]
    cbz     w9, 3f

    ldp     x9, x10, [sp, #0]
    ldr     x11, [sp, #16]
    add     sp, sp, #32

    // Preserve all guest caller-saved/recomp GPRs and all 128-bit FP/SIMD regs.
    sub     sp, sp, #688
    stp     x0,  x1,  [sp, #0]
    stp     x2,  x3,  [sp, #16]
    stp     x4,  x5,  [sp, #32]
    stp     x6,  x7,  [sp, #48]
    stp     x8,  x9,  [sp, #64]
    stp     x10, x11, [sp, #80]
    stp     x12, x13, [sp, #96]
    stp     x14, x15, [sp, #112]
    stp     x16, x17, [sp, #128]
    stp     x18, x29, [sp, #144]
    str     x30,      [sp, #160]
    stp     q0,  q1,  [sp, #176]
    stp     q2,  q3,  [sp, #208]
    stp     q4,  q5,  [sp, #240]
    stp     q6,  q7,  [sp, #272]
    stp     q8,  q9,  [sp, #304]
    stp     q10, q11, [sp, #336]
    stp     q12, q13, [sp, #368]
    stp     q14, q15, [sp, #400]
    stp     q16, q17, [sp, #432]
    stp     q18, q19, [sp, #464]
    stp     q20, q21, [sp, #496]
    stp     q22, q23, [sp, #528]
    stp     q24, q25, [sp, #560]
    stp     q26, q27, [sp, #592]
    stp     q28, q29, [sp, #624]
    stp     q30, q31, [sp, #656]

    mov     x0, x28         // membase; s0 already holds CurrentTime (XMM0)
    bl      f3_occl_lat1_on_fn1231250

    ldp     q0,  q1,  [sp, #176]
    ldp     q2,  q3,  [sp, #208]
    ldp     q4,  q5,  [sp, #240]
    ldp     q6,  q7,  [sp, #272]
    ldp     q8,  q9,  [sp, #304]
    ldp     q10, q11, [sp, #336]
    ldp     q12, q13, [sp, #368]
    ldp     q14, q15, [sp, #400]
    ldp     q16, q17, [sp, #432]
    ldp     q18, q19, [sp, #464]
    ldp     q20, q21, [sp, #496]
    ldp     q22, q23, [sp, #528]
    ldp     q24, q25, [sp, #560]
    ldp     q26, q27, [sp, #592]
    ldp     q28, q29, [sp, #624]
    ldp     q30, q31, [sp, #656]
    ldp     x0,  x1,  [sp, #0]
    ldp     x2,  x3,  [sp, #16]
    ldp     x4,  x5,  [sp, #32]
    ldp     x6,  x7,  [sp, #48]
    ldp     x8,  x9,  [sp, #64]
    ldp     x10, x11, [sp, #80]
    ldp     x12, x13, [sp, #96]
    ldp     x14, x15, [sp, #112]
    ldp     x16, x17, [sp, #128]
    ldp     x18, x29, [sp, #144]
    ldr     x30,      [sp, #160]
    add     sp, sp, #688
    sub     sp, sp, #16
    str     x30, [sp, #0]
    bl      __real__fn_0x1231250
    ldr     x30, [sp, #0]
    add     sp, sp, #16
    tst     w19, #0xff
    b.eq    4f
    adrp    x9, g_f3_occl_stats
    add     x9, x9, :lo12:g_f3_occl_stats
    ldr     w10, [x9, #96]
    add     w10, w10, #1
    str     w10, [x9, #96]
4:
    ret

3:
    ldp     x9, x10, [sp, #0]
    ldr     x11, [sp, #16]
    add     sp, sp, #32
    b       __real__fn_0x1231250
.size __wrap__fn_0x1231250, .-__wrap__fn_0x1231250

.balign 16
.global __wrap__fn_0x13f580
.type __wrap__fn_0x13f580, %function
__wrap__fn_0x13f580:
    sub     sp, sp, #32
    stp     x9, x10, [sp, #0]
    str     x11, [sp, #16]

    ldr     x10, [x28, x26]
    movz    x11, #0x5167
    movk    x11, #0x149, lsl #16
    cmp     x10, x11
    b.ne    1f
    adrp    x9, g_f3_occl_stats
    add     x9, x9, :lo12:g_f3_occl_stats
    ldr     w10, [x9, #92]
    add     w10, w10, #1
    str     w10, [x9, #92]
1:
    ldp     x9, x10, [sp, #0]
    ldr     x11, [sp, #16]
    add     sp, sp, #32
    b       __real__fn_0x13f580
.size __wrap__fn_0x13f580, .-__wrap__fn_0x13f580
