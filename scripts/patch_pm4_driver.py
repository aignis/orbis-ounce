#!/usr/bin/env python3
"""Propagate PM4 queue failures through the generated platform GNM driver."""
import sys

source = sys.stdin.read().replace('\r\n', '\n')

def change(old, new, expected=1):
    global source
    count = source.count(old)
    if count != expected:
        raise SystemExit(f'Unexpected GNM driver layout: {old!r} occurs {count}, expected {expected}')
    source = source.replace(old, new)

change('static void submit_locked(', 'static int submit_locked(')
change('static void submit(', 'static int submit(')
change('gnm_enter();submit_locked(count,da,ds,ca,cs);gnm_leave();',
       'gnm_enter();int result=submit_locked(count,da,ds,ca,cs);gnm_leave();return result;')
change("""    for (uint32_t i = 0; i < count && i < 16; i++) {
        uint64_t da = gok(dcb_addrs, 8 * (i + 1)) ? ((uint64_t *)(void *)(guest + dcb_addrs))[i] : 0;
        uint32_t ds = gok(dcb_sizes, 4 * (i + 1)) ? gp32(dcb_sizes)[i] : 0;
        uint64_t ca = ccb_addrs && gok(ccb_addrs, 8 * (i + 1)) ? ((uint64_t *)(void *)(guest + ccb_addrs))[i] : 0;
        uint32_t cs = ccb_sizes && gok(ccb_sizes, 4 * (i + 1)) ? gp32(ccb_sizes)[i] : 0;
        if (da && ds) live_append""", """    for (uint32_t i = 0; i < count && i < 16; i++) {
        uint64_t da = entries[i].da, ca = entries[i].ca;
        uint32_t ds = entries[i].ds, cs = entries[i].cs;
        if (da && ds) live_append""")
change('if (ca && cs) lift_pm4_enqueue(ca, cs / 4);',
       'if (ca && cs) { gnm_leave(); lift_sync_assert_unlocked(); lift_pm4_batch_commit_next(&batch); gnm_enter(); }')
change('if (da && ds) lift_pm4_enqueue(da, ds / 4);',
       'if (da && ds) { gnm_leave(); lift_sync_assert_unlocked(); lift_pm4_batch_commit_next(&batch); gnm_enter(); }')
change('    if (st_submits == FULLCAP_AT) {', """    LiftPm4Batch batch = {0};
    struct { uint64_t da, ca; uint32_t ds, cs; } entries[16];
    for (uint32_t i = 0; i < count && i < 16; i++) {
        uint64_t da = gok(dcb_addrs, 8 * (i + 1)) ? ((uint64_t *)(void *)(guest + dcb_addrs))[i] : 0;
        uint32_t ds = gok(dcb_sizes, 4 * (i + 1)) ? gp32(dcb_sizes)[i] : 0;
        uint64_t ca = ccb_addrs && gok(ccb_addrs, 8 * (i + 1)) ? ((uint64_t *)(void *)(guest + ccb_addrs))[i] : 0;
        uint32_t cs = ccb_sizes && gok(ccb_sizes, 4 * (i + 1)) ? gp32(ccb_sizes)[i] : 0;
        entries[i].da = da; entries[i].ds = ds; entries[i].ca = ca; entries[i].cs = cs;
        if ((ca && cs && lift_pm4_batch_prepare(&batch, ca, cs / 4) != 0) ||
            (da && ds && lift_pm4_batch_prepare(&batch, da, ds / 4) != 0)) {
            lift_pm4_batch_discard(&batch);
            return -1;
        }
    }
    if (st_submits == FULLCAP_AT) {""")
change('        st_submits++;\n        return;\n',
       '        st_submits++;\n        return 0;\n')
change('    }\n}\n\nstatic uint64_t gstr_len',
       '    }\n    return 0;\n}\n\nstatic uint64_t gstr_len')
change('if (wl) submit((uint32_t)rsi, rdx, rcx, r8, r9);',
       'if (wl) r = submit((uint32_t)rsi, rdx, rcx, r8, r9);', 2)
change('else submit((uint32_t)rdi, rsi, rdx, rcx, r8);',
       'else r = submit((uint32_t)rdi, rsi, rdx, rcx, r8);', 2)
change('        me1_gnm_flips++;', '        if (!r) me1_gnm_flips++;')
sys.stdout.write(source)
