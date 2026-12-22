/* SPDX-License-Identifier: MIT */
#include "lift_videocore_abi.h"
#include <stdio.h>
#define WEAK __attribute__((weak))
#define NOTE() do { static int once; if (!once++) fprintf(stderr,"LIFT_VC_STUB %s\n",__func__); } while (0)
WEAK int lift_vc_init(void *w, uint32_t x, uint32_t y, void *base, size_t n) { (void)w;(void)x;(void)y;(void)base;(void)n; NOTE(); return -1; }
WEAK int lift_vc_register_buffers(uint32_t start, uint32_t count, const uint64_t *a, const LiftVcBufferAttr *attr) { (void)start;(void)count;(void)a;(void)attr; NOTE(); return -1; }
WEAK int lift_vc_submit_gfx(const LiftVcSpan *d, uint32_t dc, const LiftVcSpan *c, uint32_t cc) { (void)d;(void)dc;(void)c;(void)cc; NOTE(); return -1; }
WEAK int lift_vc_present(uint32_t i, uint64_t a) { (void)i;(void)a; NOTE(); return -1; }
WEAK int lift_vc_present_at(uint32_t i, uint64_t a, uint64_t g) { (void)i;(void)a;(void)g; NOTE(); return -1; }
WEAK uint64_t lift_vc_presentation_generation(void) { return UINT64_MAX; }
WEAK void lift_vc_invalidate_memory(uint64_t a, size_t n) { (void)a;(void)n; NOTE(); }
WEAK int lift_vc_drain_cp(void) { NOTE(); return 0; }
WEAK void lift_vc_shutdown(void) { NOTE(); }
