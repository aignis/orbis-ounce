// SPDX-License-Identifier: GPL-3.0-or-later
// F3 occlusion stale-query fast path for _fn_0x1637540 (RHIGetRenderQueryResult).
// Off by default; active only when g_f3_occl_stale_active != 0 (Normandy latched).
.text
.balign 16
.global __wrap__fn_0x1637540
.type __wrap__fn_0x1637540, %function
__wrap__fn_0x1637540:
    adrp    x0, g_f3_occl_stale_active
    ldr     w0, [x0, :lo12:g_f3_occl_stale_active]
    cbz     w0, .Lfallback
    cbz     w22, .Lfallback

    add     x1, x28, x24
    ldrb    w0, [x1, #0x140]
    cbnz    w0, .Lfallback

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
    tbnz    x2, #63, .Lfallback

    // bit63 == 0: check known UE3 occlusion history callers.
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
    b.ne    .Lret_false
    add     x2, x12, x13, lsl #3

.Lcheck_hist:
    add     x3, x28, x2
    ldr     x4, [x3, #0x08]
    cmp     x4, x24
    b.ne    .Lret_false
    ldr     w5, [x3, #0x1c]
    cbz     w5, .Lret_false

    str     wzr, [x28, x23]
    mov     w19, #1
    add     x26, x26, #8
    ret

.Lret_false:
    mov     w19, #0
    add     x26, x26, #8
    ret

.Lfallback:
    b       __real__fn_0x1637540
.size __wrap__fn_0x1637540, .-__wrap__fn_0x1637540
