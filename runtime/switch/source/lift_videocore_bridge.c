#include "lift_async_present.h"
#include "lift_overlap.h"
#if OVERLAP_TRACE
extern void lift_overlap_trace_submit(void);
#endif
/* SPDX-License-Identifier: MIT */
#include "lift_videocore_bridge.h"
#include "lift_render_job.h"
#include "lift_vc_profile.h"
#if defined(LIFT_VC_INVAL_TLS_COALESCE) && LIFT_VC_INVAL_TLS_COALESCE
#include "lift_videocore_invalidate.h"
#endif
static void stage_clear(void);
#include <stdlib.h>
#include <malloc.h>
#include <string.h>
#include <stdio.h>
#include "lift_sync.h"
static LiftMutex bridge_lock=LIFT_MUTEX_INITIALIZER(LIFT_LOCK_BRIDGE);
#define TRY_LOCK() lift_mutex_try_lock(&bridge_lock)
#define BLOCK_LOCK() lift_mutex_lock(&bridge_lock)
#define UNLOCK() lift_mutex_unlock(&bridge_lock)
#include <time.h>
static unsigned long long bridge_fail,bridge_wait_ns,bridge_errors;
static uint64_t bridge_now(void) {
#ifdef __SWITCH__
 return armTicksToNs(armGetSystemTick());
#else
 struct timespec t; clock_gettime(CLOCK_MONOTONIC,&t); return (uint64_t)t.tv_sec*1000000000+t.tv_nsec;
#endif
}
#if ME1_FASE0_DIAG
extern void lift_fase0_memcpy_dump(FILE *out, unsigned long long submits);

typedef struct { unsigned long long matches, total_ns, max_ns; } Fase0Age;
typedef struct { unsigned long long spans, bytes; } Fase0SpanStats;
typedef struct {
    Fase0SpanStats spans[3];
    Fase0Age gap;
    unsigned long long submits;
} Fase0ProducerSummary;
static struct {
    unsigned lock;
    Fase0SpanStats spans[3];
    Fase0Age submit_gap;
    uint64_t last_submit;
    unsigned long long submits;
} producer;

static void producer_add_age(Fase0Age *stats, uint64_t ns) {
    __atomic_fetch_add(&stats->matches, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&stats->total_ns, ns, __ATOMIC_RELAXED);
    uint64_t cur = __atomic_load_n(&stats->max_ns, __ATOMIC_RELAXED);
    while (ns > cur && !__atomic_compare_exchange_n(&stats->max_ns, &cur, ns, 1,
                                                    __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {}
}

static void producer_span(unsigned kind, uint64_t bytes) {
    if (!bytes) return;
    Fase0SpanStats *stats = &producer.spans[kind];
    __atomic_fetch_add(&stats->spans, 1, __ATOMIC_RELAXED);
    __atomic_fetch_add(&stats->bytes, bytes, __ATOMIC_RELAXED);
}

void lift_fase0_producer_ib(uint64_t address, uint64_t bytes, uint64_t submit_ns) {
    (void)address;
    (void)submit_ns;
    producer_span(2, bytes);
}

uint64_t lift_fase0_producer_queue_time(void) {
    return bridge_now();
}

static void producer_submit(const LiftVcSpan *dcb, uint32_t nd, const LiftVcSpan *ccb, uint32_t nc,
                            uint64_t now) {
    uint64_t prev = __atomic_exchange_n(&producer.last_submit, now, __ATOMIC_RELAXED);
    if (prev && now > prev)
        producer_add_age(&producer.submit_gap, now - prev);
    for (uint32_t i = 0; i < nd; ++i)
        producer_span(0, 4ull * dcb[i].dwords);
    for (uint32_t i = 0; i < nc; ++i)
        producer_span(1, 4ull * ccb[i].dwords);
    __atomic_fetch_add(&producer.submits, 1, __ATOMIC_RELAXED);
}

void lift_fase0_producer_dump(FILE *out, unsigned long long pub) {
    Fase0ProducerSummary summary;
    for (unsigned i = 0; i < 3; ++i) {
        summary.spans[i].spans = __atomic_exchange_n(&producer.spans[i].spans, 0, __ATOMIC_RELAXED);
        summary.spans[i].bytes = __atomic_exchange_n(&producer.spans[i].bytes, 0, __ATOMIC_RELAXED);
    }
    summary.gap.matches = __atomic_exchange_n(&producer.submit_gap.matches, 0, __ATOMIC_RELAXED);
    summary.gap.total_ns = __atomic_exchange_n(&producer.submit_gap.total_ns, 0, __ATOMIC_RELAXED);
    summary.gap.max_ns = __atomic_exchange_n(&producer.submit_gap.max_ns, 0, __ATOMIC_RELAXED);
    summary.submits = __atomic_load_n(&producer.submits, __ATOMIC_RELAXED);

    Fase0Age gap = summary.gap;
    fprintf(out, "FASE0_PRODUCER pub=%llu last_submit=%llu gap_samples=%llu gap_total_ns=%llu gap_max_ns=%llu\n",
            pub, summary.submits, gap.matches, gap.total_ns, gap.max_ns);
    const char *const kinds[] = {"dcb", "ccb", "pm4_ib"};
    for (unsigned i = 0; i < 3; ++i) {
        const Fase0SpanStats *stats = &summary.spans[i];
        fprintf(out, "FASE0_PRODUCER_RANGE pub=%llu last_submit=%llu kind=%s spans=%llu bytes=%llu\n",
                pub, summary.submits, kinds[i], stats->spans, stats->bytes);
    }
    lift_fase0_memcpy_dump(out, summary.submits);
}
#endif

static void bridge_acquire(void) {
 lift_overlap_dependency(OV_BRIDGE_BEGIN);
 if(TRY_LOCK()){lift_overlap_event(OV_BRIDGE_END,0);return;}
 uint64_t t=bridge_now();
 __atomic_fetch_add(&bridge_fail,1,__ATOMIC_RELAXED);
 BLOCK_LOCK();
 lift_overlap_event(OV_BRIDGE_END,0);
 __atomic_fetch_add(&bridge_wait_ns,bridge_now()-t,__ATOMIC_RELAXED);
}
#define LOCK() bridge_acquire()
#define MAX_SPANS 256u
#define MAX_FRAME_BYTES (16u*1024u*1024u)
static int started;
int lift_vc_active;
int lift_vc_bridge_start(void *window, uint32_t width, uint32_t height, void *guest, size_t guest_size) {
    LOCK();
    if (started || lift_vc_init(window,width,height,guest,guest_size)) { UNLOCK(); return -1; }
    started=1; __atomic_store_n(&lift_vc_active,1,__ATOMIC_RELEASE); UNLOCK(); return 0;
}
static int submit_locked(const LiftVcSpan *dcb, uint32_t nd, const LiftVcSpan *ccb, uint32_t nc,
                         uint64_t *diag_submit_ns) {
    if (!__atomic_load_n(&lift_vc_active,__ATOMIC_ACQUIRE)) return -1;
    if (nd > MAX_SPANS || nd != nc || (nd && (!dcb || !ccb))) return -1;
    size_t total=0;
    for (uint32_t i=0;i<nd;i++) {
        if (!dcb[i].guest_addr || !dcb[i].words || !dcb[i].dwords || dcb[i].dwords>0xfffffu ||
            ccb[i].dwords>0xfffffu || (!ccb[i].dwords && (ccb[i].guest_addr || ccb[i].words)) ||
            (ccb[i].dwords && (!ccb[i].guest_addr || !ccb[i].words))) return -1;
        size_t bytes=((size_t)dcb[i].dwords+ccb[i].dwords)*4;
        if (bytes>MAX_FRAME_BYTES-total) return -1;
        total+=bytes;
    }
#if ME1_FASE0_DIAG
    *diag_submit_ns = bridge_now();
#else
    (void)diag_submit_ns;
#endif
    /* Backend captures once and retains immutable storage until its CP FIFO ticket. */
    return lift_vc_submit_gfx(dcb,nd,ccb,nc);
}
int lift_vc_bridge_submit(const LiftVcSpan *dcb, uint32_t nd, const LiftVcSpan *ccb, uint32_t nc, uint32_t index, uint64_t arg) {
    (void)index; (void)arg;
    uint64_t submit_ns = 0;
    LOCK();
    int result = submit_locked(dcb, nd, ccb, nc, &submit_ns);
    UNLOCK();
#if ME1_FASE0_DIAG
    if (submit_ns) producer_submit(dcb, nd, ccb, nc, submit_ns);
#endif
    return result;
}
void lift_vc_bridge_request_stop(void) {
    __atomic_store_n(&lift_vc_active,0,__ATOMIC_RELEASE);
}
int lift_vc_bridge_try_stop(void) {
    extern int lift_async_present_can_close(void) __attribute__((weak));
    __atomic_store_n(&lift_vc_active,0,__ATOMIC_RELEASE);
    if (lift_async_present_can_close && !lift_async_present_can_close()) return 0;
    lift_async_present_close();
    if (!TRY_LOCK()) return 0;
    if (!started) { UNLOCK(); return 1; }
    lift_render_set_sink(NULL,NULL); stage_clear(); lift_vc_shutdown(); started=0; UNLOCK();
    return 1;
}
void lift_vc_bridge_stop(void) {
    lift_async_present_close();
    LOCK();
    if (!started) { UNLOCK(); return; }
    __atomic_store_n(&lift_vc_active,0,__ATOMIC_RELEASE);
    lift_render_set_sink(NULL,NULL); stage_clear(); lift_vc_shutdown(); started=0; UNLOCK();
}

/* The existing render-job ring has flattened DCB/CCB, so take typed snapshots from
 * the public GNM call before the original handler consumes either stream. */
typedef struct { LiftVcSpan d[MAX_SPANS], c[MAX_SPANS]; uint32_t nd,nc; size_t bytes; int bad; } Staging;
static Staging stage;
static void stage_clear(void) {
    memset(&stage,0,sizeof(stage));
}
static int in_guest(size_t size,uint64_t off,uint64_t n) { return off<=size && n<=size-off; }
/* Capture complete pairs: index i in each array always denotes the same submit. */
static int capture_pairs(const uint8_t *guest, size_t size, uint64_t da, uint64_t ds,
                         uint64_t ca, uint64_t cs, uint32_t count) {
    if (!count) return 0;
    if (!da || !ds || !in_guest(size,da,(uint64_t)count*8) ||
        !in_guest(size,ds,(uint64_t)count*4) ||
        (ca && !in_guest(size,ca,(uint64_t)count*8)) ||
        (cs && !in_guest(size,cs,(uint64_t)count*4)) ||
        count > MAX_SPANS-stage.nd || stage.nd != stage.nc) return -1;
    for (uint32_t i=0;i<count;i++) {
        uint64_t daddr, caddr=0; uint32_t dbytes, cbytes=0;
        memcpy(&daddr,guest+da+8u*i,8); memcpy(&dbytes,guest+ds+4u*i,4);
        if (ca) memcpy(&caddr,guest+ca+8u*i,8);
        if (cs) memcpy(&cbytes,guest+cs+4u*i,4);
        /* f952 requires a DCB at every index. A CCB of zero size is empty. */
        if (!daddr || !dbytes || (dbytes&3) || dbytes>0x3ffffcu ||
            !in_guest(size,daddr,dbytes) || (cbytes && (!caddr || (cbytes&3) ||
            cbytes>0x3ffffcu || !in_guest(size,caddr,cbytes))) ||
            (uint64_t)dbytes+cbytes>MAX_FRAME_BYTES-stage.bytes) return -1;
        /* Borrow only until backend admission; no command bytes allocated yet. */
        const void *dcopy=guest+daddr;
        uint32_t slot=stage.nd++;
        stage.d[slot]=(LiftVcSpan){daddr,dcopy,dbytes/4};
        stage.c[slot]=(LiftVcSpan){0,NULL,0};
        stage.nc++;
        stage.bytes+=dbytes;
        if (cbytes) {
            const void *ccopy=guest+caddr;
            stage.c[slot]=(LiftVcSpan){caddr,ccopy,cbytes/4};
            stage.bytes+=cbytes;
        }
    }
    return 0;
}
#include "lift_g3_trace.h"
#if ME1_ORBIS_RHI_B1_SHADOW
extern void me1_orbis_b1_on_submit_ticket(uint64_t dcb_guest_base, uint64_t ticket);
#endif
#if ME1_L2_PASS_TIMING
extern void me1_l2_pass_timing_on_submit(const uint64_t *dcb_addrs, uint32_t nd, uint64_t t_submit);
#endif
#if ME1_L2_EARLY_CONSUME && !ME1_L2_EARLY_CONSUME_ACTIVE
extern void me1_l2_early_consume_on_submit(const uint64_t *dcb_addrs, const uint32_t *dcb_dwords, uint32_t nd, uint64_t t_submit);
#endif
#if ME1_L2_EARLY_CONSUME_ACTIVE
extern void me1_l2_ec_act_on_submit_begin(uint64_t *dcb_addrs, const uint32_t **dcb_words, uint32_t *dcb_dwords, uint32_t nd, uint64_t *total_bytes_io);
#endif
#if ME1_NATIVE_PASS_DCB_TOKEN
extern void me1_native_pass_token_on_submit(void);
#endif
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
extern void lift_c2_set_t21_wait(uint32_t) __attribute__((weak));
#endif
static int bridge_capture_words(void *opaque,LiftVcSpan *d,uint32_t nd,LiftVcSpan *c,uint32_t nc,void **owner) {
    size_t bytes=*(const size_t *)opaque;
    unsigned char *block=malloc(bytes), *next=block;
    if (!block) return -1;
    for (uint32_t i=0;i<nd+nc;++i) {
        LiftVcSpan *span=i<nd?&d[i]:&c[i-nd];
        size_t n=(size_t)span->dwords*4;
        if (!n) continue;
        memcpy(next,span->words,n);span->words=(const uint32_t *)next;next+=n;
    }
#if ME1_G3_TRACE
    lift_g3_copy = G3(COPY_CLOSE, bytes, nd, nc, 0, 0);
#endif
    *owner=block;return 0;
}
int lift_vc_bridge_capture_submit(const char *name,const uint64_t *a,const uint8_t *guest,size_t guest_size) {
#if ME1_G3_TRACE
    lift_g3_copy = lift_g3_ticket = 0;
#endif
    if (!__atomic_load_n(&lift_vc_active,__ATOMIC_ACQUIRE)) return 0;
    if (!name || !a) { fprintf(stderr,"LIFT_VC_CAPTURE_INVALID arguments\n"); return -1; }
    int work=!strcmp(name,"sceGnmSubmitCommandBuffersForWorkload") || !strcmp(name,"sceGnmSubmitAndFlipCommandBuffersForWorkload");
    if (!work && strcmp(name,"sceGnmSubmitCommandBuffers") && strcmp(name,"sceGnmSubmitAndFlipCommandBuffers")) return 0;
#if OVERLAP_TRACE
    lift_overlap_trace_submit();
#endif
#if defined(LIFT_VC_INVAL_TLS_COALESCE) && LIFT_VC_INVAL_TLS_COALESCE
    lift_vc_invalidate_tls_flush_safe();
#endif
    enum { CAPTURE_MAX_PAIRS = 16 };
    LOCK();
    if (!__atomic_load_n(&lift_vc_active,__ATOMIC_ACQUIRE)) { UNLOCK(); return 0; }
    uint64_t count=work?a[4]:a[5], da=work?a[3]:a[4], ds=work?a[2]:a[3], ca=work?a[10]:a[2], cs=work?a[11]:a[10];
    stage_clear();
    if (!guest || count>CAPTURE_MAX_PAIRS || capture_pairs(guest,guest_size,da,ds,ca,cs,(uint32_t)count)) {
#ifdef LIFT_PROFILE_ME2
        {
            extern void me2_rlog_line(const char *s) __attribute__((weak));
            static unsigned me2_vc_inv;
            unsigned iv = __atomic_add_fetch(&me2_vc_inv, 1u, __ATOMIC_RELAXED);
            if (iv <= 20u && me2_rlog_line) {
                char vbuf[256];
                snprintf(vbuf, sizeof vbuf, "ME2_VC_BRIDGE INVALID n=%u name=%s count=%llu da=0x%llx ds=0x%llx ca=0x%llx cs=0x%llx",
                         iv, name, (unsigned long long)count, (unsigned long long)da, (unsigned long long)ds, (unsigned long long)ca, (unsigned long long)cs);
                me2_rlog_line(vbuf);
            }
        }
#endif
        stage_clear(); UNLOCK(); fprintf(stderr,"LIFT_VC_CAPTURE_INVALID count=%llu\n",(unsigned long long)count); return -1;
    }
#if ME1_FASE0_DIAG
    LiftVcSpan dcb[CAPTURE_MAX_PAIRS], ccb[CAPTURE_MAX_PAIRS];
    uint32_t nd = stage.nd, nc = stage.nc;
    memcpy(dcb, stage.d, nd * sizeof *dcb);
    memcpy(ccb, stage.c, nc * sizeof *ccb);
    uint64_t submit_ns = bridge_now();
#endif
#if ME1_L2_PASS_TIMING || (ME1_L2_EARLY_CONSUME && !ME1_L2_EARLY_CONSUME_ACTIVE)
    uint64_t l2_t_submit = 0;
    __asm__ volatile("mrs %0, cntpct_el0" : "=r"(l2_t_submit));
#endif
#if ME1_L2_EARLY_CONSUME_ACTIVE
    if (stage.nd > 0 && stage.nd <= CAPTURE_MAX_PAIRS) {
        uint64_t l2_act_addrs[CAPTURE_MAX_PAIRS];
        const uint32_t *l2_act_words[CAPTURE_MAX_PAIRS];
        uint32_t l2_act_dwords[CAPTURE_MAX_PAIRS];
        uint64_t l2_act_bytes = (uint64_t)stage.bytes;
        for (uint32_t l2_i = 0; l2_i < stage.nd; ++l2_i) {
            l2_act_addrs[l2_i] = stage.d[l2_i].guest_addr;
            l2_act_words[l2_i] = stage.d[l2_i].words;
            l2_act_dwords[l2_i] = stage.d[l2_i].dwords;
        }
        me1_l2_ec_act_on_submit_begin(l2_act_addrs, l2_act_words, l2_act_dwords, stage.nd, &l2_act_bytes);
        for (uint32_t l2_i = 0; l2_i < stage.nd; ++l2_i) {
            stage.d[l2_i].guest_addr = l2_act_addrs[l2_i];
            stage.d[l2_i].words = l2_act_words[l2_i];
            stage.d[l2_i].dwords = l2_act_dwords[l2_i];
        }
        stage.bytes = (size_t)l2_act_bytes;
    }
#endif
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
    if (lift_c2_set_t21_wait) lift_c2_set_t21_wait(5u);
#endif
    int result=lift_vc_submit_gfx_capture(stage.d,stage.nd,stage.c,stage.nc,bridge_capture_words,free,&stage.bytes);
#ifdef LIFT_PROFILE_ME2
    {
        extern void me2_rlog_line(const char *s) __attribute__((weak));
        static unsigned me2_vc_ok;
        unsigned okc = __atomic_add_fetch(&me2_vc_ok, 1u, __ATOMIC_RELAXED);
        if (okc <= 20u && me2_rlog_line) {
            uint64_t a0 = stage.nd > 0 ? stage.d[0].guest_addr : 0;
            uint32_t dw0 = stage.nd > 0 ? stage.d[0].dwords : 0;
            const uint32_t *w = (stage.nd > 0 && stage.d[0].words) ? stage.d[0].words : NULL;
            uint32_t w0 = (w && dw0 >= 1) ? w[0] : 0;
            uint32_t w1 = (w && dw0 >= 2) ? w[1] : 0;
            uint32_t w2 = (w && dw0 >= 3) ? w[2] : 0;
            uint32_t w3 = (w && dw0 >= 4) ? w[3] : 0;
            char vbuf[256];
            snprintf(vbuf, sizeof vbuf, "ME2_VC_BRIDGE n=%u name=%s count=%llu nd=%u nc=%u dcb0=0x%llx dw=%u w=[%08x,%08x,%08x,%08x] rc=%d",
                     okc, name, (unsigned long long)count, stage.nd, stage.nc, (unsigned long long)a0, dw0, w0, w1, w2, w3, result);
            me2_rlog_line(vbuf);
        }
    }
#endif
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
    if (lift_c2_set_t21_wait) lift_c2_set_t21_wait(0u);
#endif
#if ME1_NATIVE_PASS_DCB_TOKEN
    if (result == 0 && stage.nd > 0) {
        me1_native_pass_token_on_submit();
    }
#endif
#if ME1_ORBIS_RHI_B1_SHADOW
    if (result == 0 && stage.nd > 0) {
        me1_orbis_b1_on_submit_ticket(stage.d[0].guest_addr, lift_vc_presentation_generation());
    }
#endif
#if ME1_L2_PASS_TIMING
    if (result == 0 && stage.nd > 0) {
        uint64_t l2_dcbs[CAPTURE_MAX_PAIRS];
        uint32_t l2_nd = stage.nd;
        if (l2_nd > CAPTURE_MAX_PAIRS) l2_nd = CAPTURE_MAX_PAIRS;
        for (uint32_t l2_i = 0; l2_i < l2_nd; ++l2_i) {
            l2_dcbs[l2_i] = stage.d[l2_i].guest_addr;
        }
        me1_l2_pass_timing_on_submit(l2_dcbs, l2_nd, l2_t_submit);
    }
#endif
#if ME1_L2_EARLY_CONSUME && !ME1_L2_EARLY_CONSUME_ACTIVE
    if (result == 0 && stage.nd > 0) {
        uint64_t l2_ec_dcbs[CAPTURE_MAX_PAIRS];
        uint32_t l2_ec_dwords[CAPTURE_MAX_PAIRS];
        uint32_t l2_ec_nd = stage.nd;
        if (l2_ec_nd > CAPTURE_MAX_PAIRS) l2_ec_nd = CAPTURE_MAX_PAIRS;
        for (uint32_t l2_i = 0; l2_i < l2_ec_nd; ++l2_i) {
            l2_ec_dcbs[l2_i] = stage.d[l2_i].guest_addr;
            l2_ec_dwords[l2_i] = stage.d[l2_i].dwords;
        }
        me1_l2_early_consume_on_submit(l2_ec_dcbs, l2_ec_dwords, l2_ec_nd, l2_t_submit);
    }
#endif
#if ME1_G3_TRACE
    lift_g3_copy = 0;
#endif
    stage_clear(); UNLOCK();
#if ME1_FASE0_DIAG
    producer_submit(dcb, nd, ccb, nc, submit_ns);
#endif
    return result ? -1 : 1;
}
void lift_vc_bridge_submit_failed(void) { fprintf(stderr,"LIFT_VC_HLE_FAILED_AFTER_SUBMIT\n"); }
/* T4098: generation-aware present. Weak so consumers that still provide only
 * lift_vc_present (older host fixtures, alternate backends) keep linking and
 * fall back to the pre-T4098 "wait what is pending" path. */
extern int lift_vc_present_at(uint32_t,uint64_t,uint64_t) __attribute__((weak));
static void bridge_sink(const LiftRenderJob *job,void *unused) {
    (void)unused;
    LOCK();
    const int active=started && __atomic_load_n(&lift_vc_active,__ATOMIC_ACQUIRE);
    UNLOCK();
    int failed=active && job->buffer_index!=-1 &&
        (job->buffer_index<0 || (lift_vc_present_at
            ? lift_vc_present_at((uint32_t)job->buffer_index,(uint64_t)job->flip_arg,job->wait_generation)
            : lift_vc_present((uint32_t)job->buffer_index,(uint64_t)job->flip_arg)));
    lift_async_present_result(failed ? -1 : 0);
    if(failed) __atomic_fetch_add(&bridge_errors,1,__ATOMIC_RELAXED);
}
void lift_vc_bridge_profile_snapshot(LiftVcBridgeProfile *out) {
    if(!out)return;
    out->try_fail=__atomic_load_n(&bridge_fail,__ATOMIC_RELAXED);
    out->wait_ns=__atomic_load_n(&bridge_wait_ns,__ATOMIC_RELAXED);
    out->errors=__atomic_load_n(&bridge_errors,__ATOMIC_RELAXED);
}

void lift_vc_bridge_attach(const uint8_t *guest, uint64_t size) {
    lift_render_set_guest(guest,size); lift_render_set_sink(bridge_sink,NULL);
}
#ifdef __SWITCH__
void lift_gfx_log_config(void) { fprintf(stderr,"LIFT_GFX_BACKEND=videocore\n"); }
void lift_gfx_install(const uint8_t *guest,uint64_t size,uint32_t present_frames) {
    (void)present_frames;
    NWindow *nw = nwindowGetDefault();
    if (!nw) { fprintf(stderr,"LIFT_VC_WINDOW_NULL\n"); return; }
    Result dimensions_rc = nwindowSetDimensions(nw,1920,1080);
    Result crop_rc = nwindowSetCrop(nw,0,0,0,0);
    fprintf(stderr,"LIFT_VC_WINDOW dimensions_rc=0x%x crop_rc=0x%x\n",(unsigned)dimensions_rc,(unsigned)crop_rc);
    if (R_FAILED(dimensions_rc) || R_FAILED(crop_rc))
        fprintf(stderr,"LIFT_VC_WINDOW_WARNING using swapchain extent fallback\n");
    if (lift_vc_bridge_start(nw,1920,1080,(void *)guest,(size_t)size)) {
        fprintf(stderr,"LIFT_VC_INIT_FAILED\n"); return;
    }
    lift_vc_bridge_attach(guest,size);
    atexit(lift_vc_bridge_stop);
}
#endif
