#include "profiler.h"
// SPDX-License-Identifier: GPL-2.0-or-later
#include "guest_context.h"
#if __STDC_HOSTED__
#define CONTEXT_TLS _Thread_local
#else
/* Freestanding single-CPU boot has no OS TLS; fibers still own their storage. */
#define CONTEXT_TLS
#endif
/* The main context also covers guest entry before scheduler initialization.
 * Each OS thread owns its pointer; cooperative fibers own their context storage. */
CONTEXT_TLS LiftGuestContext lift_host_main_context_v2 = {
    .fpu_cw=0x37f, .mxcsr=0x1f80, .arm_nzcv=0x20000000u
};
CONTEXT_TLS LiftGuestContext *lift_host_active_context_v2;
LiftGuestContext *lift_guest_context_current(void) {
    return lift_host_active_context_v2 ? lift_host_active_context_v2 : &lift_host_main_context_v2;
}
void lift_guest_context_activate(LiftGuestContext *context) {
    pf_activate(context,(uintptr_t)&lift_host_active_context_v2);
#ifdef ME1_CTX_INLINE
    if (!context) context = &lift_host_main_context_v2;
#endif
    lift_host_active_context_v2=context;
}
void lift_guest_context_reset(LiftGuestContext *context) { pf_reset(context);
    for(size_t i=0;i<sizeof(*context);i++)((unsigned char*)context)[i]=0;
    context->fpu_cw=0x37f;context->mxcsr=0x1f80;context->arm_nzcv=0x20000000u;
}
