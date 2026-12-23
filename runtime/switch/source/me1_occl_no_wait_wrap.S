// SPDX-License-Identifier: GPL-3.0-or-later
// ME1_OCCL_NO_WAIT: non-blocking occlusion query fast path for _fn_0x1637540
// (RHIGetRenderQueryResult) and wrapper for _fn_0x12281a0.
// Off by default; active only when g_me1_occl_no_wait_active != 0 (deferred_ready latched).
.text
.balign 16
.global __wrap__fn_0x1637540
.type __wrap__fn_0x1637540, %function
__wrap__fn_0x1637540:
    adrp    x0, g_me1_occl_no_wait_active
    ldr     w0, [x0, :lo12:g_me1_occl_no_wait_active]
    cbz     w0, .Lfallback
    cbz     w22, .Lfallback

    add     x1, x28, x24
    ldrb    w0, [x1, #0x140]
    cbnz    w0, .Lfallback

    // Replicate _fn_0x13f580 without calling guest code:
    // guard byte at guest + 0x26507e0; if uninitialized, fall back so real fn initializes it.
    movz    x0, #0x07e0
    movk    x0, #0x265, lsl #16
    ldrb    w0, [x28, x0]
    cbz     w0, .Lfallback_q0

    // Check if first 8 ZPass pairs (Query+0x10..0x8f) all have bit63 == 1.
    ldp     x2, x3, [x1, #0x10]
    ldp     x4, x5, [x1, #0x20]
    ldp     x6, x7, [x1, #0x30]
    and     x2, x2, x3
    and     x4, x4, x5
    and     x6, x6, x7
    and     x2, x2, x4
    ldp     x3, x4, [x1, #0x40]
    ldp     x5, x7, [x1, #0x50]
    and     x2, x2, x6
    and     x3, x3, x4
    and     x5, x5, x7
    ldp     x4, x6, [x1, #0x60]
    ldp     x7, x0, [x1, #0x70]
    and     x2, x2, x3
    and     x4, x4, x6
    and     x7, x7, x0
    and     x2, x2, x5
    ldp     x3, x5, [x1, #0x80]
    and     x2, x2, x4
    and     x3, x3, x5
    and     x2, x2, x7
    and     x2, x2, x3
    tbz     x2, #63, .Lnot_ready

    // All first 8 pairs are ready. Check _fn_0x13f580 value at guest + 0x26507d8:
    // == 1 -> 16 pairs (Query+0x10..0x10f); != 1 -> 8 pairs (Query+0x10..0x8f).
    movz    x0, #0x07d8
    movk    x0, #0x265, lsl #16
    ldr     w0, [x28, x0]
    cmp     w0, #1
    b.ne    .Lfallback_q0

    // 16-pair mode: also check pairs 8..15 (Query+0x90..0x10f) for bit63 == 1.
    ldp     x2, x3, [x1, #0x90]
    ldp     x4, x5, [x1, #0xa0]
    ldp     x6, x7, [x1, #0xb0]
    and     x2, x2, x3
    and     x4, x4, x5
    and     x6, x6, x7
    and     x2, x2, x4
    ldp     x3, x4, [x1, #0xc0]
    ldp     x5, x7, [x1, #0xd0]
    and     x2, x2, x6
    and     x3, x3, x4
    and     x5, x5, x7
    ldp     x4, x6, [x1, #0xe0]
    ldp     x7, x0, [x1, #0xf0]
    and     x2, x2, x3
    and     x4, x4, x6
    and     x7, x7, x0
    and     x2, x2, x5
    ldp     x3, x5, [x1, #0x100]
    and     x2, x2, x4
    and     x3, x3, x5
    and     x2, x2, x7
    and     x2, x2, x3
    tbnz    x2, #63, .Lfallback_q0

.Lnot_ready:

    // Query+0x140 == 0 and at least one ZPass bit63 == 0 (not ready): do not wait.
    adrp    x6, g_me1_occl_no_wait_stats
    add     x6, x6, :lo12:g_me1_occl_no_wait_stats
1:  ldxr    x8, [x6]
    add     x8, x8, #1
    stxr    w9, x8, [x6]
    cbnz    w9, 1b

    // Check known UE3 occlusion history callers: 0xe7aa72 and 0x123166a.
    ldr     x0, [x28, x26]
    movz    x1, #0xaa72
    movk    x1, #0xe7, lsl #16
    cmp     x0, x1
    b.ne    .Lcheck_caller2
    add     x2, x15, x20, lsl #3
    b       .Lcheck_hist

.Lcheck_caller2:
    movz    x1, #0x166a
    movk    x1, #0x123, lsl #16
    cmp     x0, x1
    b.ne    .Lno_hist
    add     x2, x12, x13, lsl #3

.Lcheck_hist:
    add     x3, x28, x2
    ldr     x4, [x3, #0x08]
    cmp     x4, x24
    b.ne    .Lno_hist
    ldr     w5, [x3, #0x1c]
    cbz     w5, .Lret_vis

    // was_occluded != 0: *out_pixels = 0, increment occl (stats[2]), return 1.
    cbz     x23, 2f
    str     wzr, [x28, x23]
2:  add     x7, x6, #16
3:  ldxr    x8, [x7]
    add     x8, x8, #1
    stxr    w9, x8, [x7]
    cbnz    w9, 3b
    mov     w19, #1
    add     x26, x26, #8
    ret

.Lret_vis:
    // was_occluded == 0: increment vis (stats[1]), return 0 (visible).
    add     x7, x6, #8
4:  ldxr    x8, [x7]
    add     x8, x8, #1
    stxr    w9, x8, [x7]
    cbnz    w9, 4b
    mov     w19, #0
    add     x26, x26, #8
    ret

.Lno_hist:
    // Unknown caller or no matching history: increment no_hist (stats[3]), return 0 (visible).
    add     x7, x6, #24
5:  ldxr    x8, [x7]
    add     x8, x8, #1
    stxr    w9, x8, [x7]
    cbnz    w9, 5b
    mov     w19, #0
    add     x26, x26, #8
    ret

.Lfallback_q0:
    // Preserve x8-x11 before .Lfallback: use only x4-x6.
    adrp    x6, g_me1_occl_no_wait_stats
    add     x6, x6, :lo12:g_me1_occl_no_wait_stats
    add     x6, x6, #32
6:  ldxr    x4, [x6]
    add     x4, x4, #1
    stxr    w5, x4, [x6]
    cbnz    w5, 6b

.Lfallback:
    b       __real__fn_0x1637540
.size __wrap__fn_0x1637540, .-__wrap__fn_0x1637540

.balign 16
.global __wrap__fn_0x12281a0
.type __wrap__fn_0x12281a0, %function
__wrap__fn_0x12281a0:
    b       __real__fn_0x12281a0
.size __wrap__fn_0x12281a0, .-__wrap__fn_0x12281a0
