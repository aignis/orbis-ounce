#include "lift_hle_route.h"
#include "lift_diag.h"
#include "lift_sync.h"
#include "lift_wait_profile.h"
#include "lift_overlap.h"
#if OVERLAP_TRACE
extern uint64_t lift_overlap_trace_begin(void);
extern void lift_overlap_trace_equeue(uint64_t start, int flip);
extern void lift_overlap_trace_vo_delivery(uint64_t admit_ticks, uint64_t delivered_ticks, int64_t del_arg);
#endif
#include "lift_main_waits.h"
static LiftMutex g_equeue_lock=LIFT_MUTEX_INITIALIZER(LIFT_LOCK_EQ);
static LiftCond equeue_changed;
static int equeue_cond_ready;
static unsigned equeue_waker_reg;
static void equeue_leave_wake(void){
 lift_mutex_lock(&g_equeue_lock);
 if(equeue_cond_ready)lift_cond_broadcast(&equeue_changed);
 lift_mutex_unlock(&g_equeue_lock);
}
/* Kernel event queues (kqueue) for the lifted runtime (NRO and AArch64 host bench), outside
 * runtime/bare.
 *
 * host_shim_hit (lift_dispatch.c) offers every HLE name to lift_videoout_dispatch() and then to
 * lift_equeue_dispatch() before hle_dispatch(), so libc_shims' flip-only equeue (P-D44) is no
 * longer reached for the names below.
 *
 * Model (shadPS4 kernel/equeue.cpp): a queue holds a list of events keyed by (ident, filter) in
 * insertion order.  Adding an existing key updates it.  Every filter except User/Read/Write/
 * Vnode gets EV_CLEAR internally, so a delivered VideoOut event is reset (data, fflags) and
 * must be triggered again; a level User event (AddUserEvent) stays triggered and is returned by
 * every wait until deleted; an edge User event (AddUserEventEdge) is cleared on delivery.
 * EV_ONESHOT events are removed on delivery.  A wait returns up to `num` triggered events.
 *
 * Guest threads remain cooperative fibers (lift_threads.c). There is no
 * host wait primitive: a wait drops its state lock and yields until an event or timeout. Vblank events are
 * produced lazily from the 59.94 Hz clock of lift_videoout.c at every wait/poll.  Flip events
 * are triggered by lift_videoout.c on every completed flip (SubmitFlip/SubmitEopFlip).
 * Deviations from shadPS4:
 *   - an infinite wait on a queue that nothing can trigger (no other runnable guest thread and
 *     no vblank event registered) returns ETIMEDOUT with a log line instead of hanging forever;
 *   - DeleteFlipEvent/DeleteVblankEvent remove the event by its ident (0x6 / 0x7); shadPS4
 *     passes the VideoOut handle as ident, which never matches.
 *
 * Adapted from shadPS4 (GPL-2.0-or-later, decision #21):
 *   C:/src/shadPS4/src/core/libraries/kernel/equeue.cpp, equeue.h  (AddEvent, RemoveEvent,
 *       WaitForEvents, TriggerEvent, GetTriggeredEvents, TriggerDisplay, errors)
 *   C:/src/shadPS4/src/core/libraries/videoout/video_out.cpp  (Add/DeleteFlipEvent,
 *       Add/DeleteVblankEvent, GetEventId/Data/Count)
 *   C:/src/shadPS4/src/core/libraries/videoout/driver.cpp  (flip / vblank trigger payloads) */
#include <stdint.h>

#if defined(__SWITCH__) && defined(LIFT_PC_SAMPLER) && LIFT_PC_SAMPLER
extern void lift_pc_sampler_set_wait_site(uint8_t site);
#endif
#include <stdio.h>
#include <string.h>
#include <time.h>

#ifdef LIFT_VIDEOOUT_TEST
extern uint8_t *guest;
#define EQ_GUEST_SIZE (64ull * 1024ull * 1024ull)
#else
#include "lift_guest_arena.h"
#define EQ_GUEST_SIZE LIFT_GUEST_SIZE
#endif

extern void me1_yield(void);
extern int me1_has_runnable_other(void);            /* lift_threads.c */
extern int lift_videoout_port_ok(int32_t handle);   /* lift_videoout.c */
extern uint64_t lift_videoout_vblank_count(void);
extern uint64_t lift_videoout_tsc(void);

#define RDI (a[5])
#define RSI (a[4])
#define RDX (a[3])
#define RCX (a[2])
#define R8  (a[10])

#define K_OK 0u
#define K_ENOENT       0x80020002u
#define K_EBADF        0x80020009u
#define K_ENOMEM       0x8002000Cu
#define K_EFAULT       0x8002000Eu
#define K_EINVAL       0x80020016u
#define K_ETIMEDOUT    0x8002003Cu
#define K_ENAMETOOLONG 0x8002003Fu
#define VO_E_INVALID_ADDRESS     0x80290002u
#define VO_E_INVALID_HANDLE      0x8029000Bu
#define VO_E_INVALID_EVENT_QUEUE 0x8029000Cu
#define VO_E_INVALID_EVENT       0x8029000Du

#define F_USER     (-11)
#define F_VIDEOOUT (-13)
#define FL_ONESHOT 0x10u
#define FL_CLEAR   0x20u
#define FL_ERROR   0x4000u
#define FL_EOF     0x8000u
#define VO_EV_FLIP   0x6u                 /* OrbisVideoOutInternalEventId */
#define VO_EV_VBLANK 0x7u

#define EQ_MAX 16
#define EV_MAX 32
#define EQ_BASE 0xEA00ull                  /* distinct from bare's 0xE000 handles */

typedef struct {
    uint64_t ident, data, udata, vblank_seen;
#if OVERLAP_TRACE || ME1_G3_TRACE
    uint64_t admit_ticks;
#endif
    int16_t filter;
    uint16_t flags;
    uint32_t fflags;
    int32_t vo_handle;
    uint8_t triggered;
} Ev;

static struct {
    uint8_t used;
    uint64_t generation;
    int n;
    char name[33];
    Ev ev[EV_MAX];
} q[EQ_MAX];
static uint64_t q_generation;

unsigned lift_equeue_deliveries, lift_equeue_deadlocks;

static int gok(uint64_t p, uint64_t n) { return p && p < EQ_GUEST_SIZE && n <= EQ_GUEST_SIZE - p; }
static void put32(uint64_t p, uint32_t v) { memcpy(guest + p, &v, 4); }
static void put64(uint64_t p, uint64_t v) { memcpy(guest + p, &v, 8); }
static uint64_t get64(uint64_t p) { uint64_t v; memcpy(&v, guest + p, 8); return v; }
static uint32_t get32(uint64_t p) { uint32_t v; memcpy(&v, guest + p, 4); return v; }

static uint64_t now_ns(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static int qidx(uint64_t h) {
    if (h < EQ_BASE || h >= EQ_BASE + EQ_MAX) return -1;
    int i = (int)(h - EQ_BASE);
    return q[i].used ? i : -1;
}
static Ev *find(int qi, uint64_t ident, int16_t filter) {
    for (int k = 0; k < q[qi].n; k++)
        if (q[qi].ev[k].ident == ident && q[qi].ev[k].filter == filter) return &q[qi].ev[k];
    return NULL;
}
static void remove_at(int qi, int k) {
    memmove(&q[qi].ev[k], &q[qi].ev[k + 1], (size_t)(q[qi].n - k - 1) * sizeof(Ev));
    q[qi].n--;
}

/* EqueueInternal::AddEvent: duplicate key -> update; Add flag dropped, EV_CLEAR for non-user. */
static uint64_t add_event(int qi, uint64_t ident, int16_t filter, uint16_t flags, uint64_t udata, int32_t vo_handle) {
    flags &= (uint16_t)~1u;
    if (filter != F_USER) flags |= FL_CLEAR;
    Ev *e = find(qi, ident, filter);
    if (e) { e->udata = udata; e->flags = flags; e->fflags = 0; e->data = 0; e->vo_handle = vo_handle; return K_OK; }
    if (q[qi].n >= EV_MAX) return K_ENOMEM;
    e = &q[qi].ev[q[qi].n++];
    memset(e, 0, sizeof *e);
    e->ident = ident; e->filter = filter; e->flags = flags; e->udata = udata; e->vo_handle = vo_handle;
    if (ident == VO_EV_VBLANK && filter == F_VIDEOOUT) e->vblank_seen = lift_videoout_vblank_count();
    return K_OK;
}

static uint64_t tsc(void) { return lift_videoout_tsc(); }

/* EqueueEvent::TriggerDisplay: data = time[11:0] | count[15:12] | hint[63:16], count saturating at 15. */
static void trigger_display(Ev *e, uint64_t hint) {
    e->triggered = 1;
    if ((hint & 0xffu) == e->ident && e->ident != 0xfe) {
        uint64_t count = (e->data >> 12) & 0xfu;
        if (count != 0xf) count++;
        e->data = (tsc() & 0xfffu) | (count << 12) | (hint & 0xffffffffffff0000ull);
    }
}

#include "lift_g3_trace.h"

/* Completed flip on VideoOut `handle` (driver.cpp Flip): Flip | flip_arg << 16. */
static void trigger_flip_locked(int32_t handle, uint64_t flip_arg
#if OVERLAP_TRACE || ME1_G3_TRACE
                                , uint64_t admit_ticks
#endif
) {
    G3(FLIP, admit_ticks, flip_arg, handle, 0, 0);
    for (int i = 0; i < EQ_MAX; i++) {
        if (!q[i].used) continue;
        for (int k = 0; k < q[i].n; k++) {
            Ev *e = &q[i].ev[k];
            if (e->filter == F_VIDEOOUT && e->ident == VO_EV_FLIP && e->vo_handle == handle) {
#if OVERLAP_TRACE || ME1_G3_TRACE
                e->admit_ticks = admit_ticks;
#endif
                trigger_display(e, VO_EV_FLIP | (flip_arg << 16));
            }
        }
    }
}

/* One trigger per elapsed vblank (driver.cpp vblank thread): Vblank | count << 16. */
static void poll_vblank(int qi) {
    uint64_t now = lift_videoout_vblank_count();
    for (int k = 0; k < q[qi].n; k++) {
        Ev *e = &q[qi].ev[k];
        if (e->filter != F_VIDEOOUT || e->ident != VO_EV_VBLANK) continue;
        if (!lift_videoout_port_ok(e->vo_handle)) continue;
        if (now < e->vblank_seen) e->vblank_seen = now;     /* port reopened: clock restarted */
        uint64_t n = now - e->vblank_seen;
        if (n > 16) n = 16;
        for (uint64_t c = now - n + 1; c <= now && n; c++) trigger_display(e, VO_EV_VBLANK | (c << 16));
        e->vblank_seen = now;
    }
}
static int has_vblank_source(int qi) {
    for (int k = 0; k < q[qi].n; k++)
        if (q[qi].ev[k].filter == F_VIDEOOUT && q[qi].ev[k].ident == VO_EV_VBLANK &&
            lift_videoout_port_ok(q[qi].ev[k].vo_handle)) return 1;
    return 0;
}

/* GetTriggeredEvents: copy up to num triggered events (SceKernelEvent, 32 bytes) in order. */
static int collect(int qi, uint64_t out, int num
#if OVERLAP_TRACE
                   , int *delivered_flip
#endif
) {
    int count = 0;
    for (int k = 0; k < q[qi].n && count < num;) {
        Ev *e = &q[qi].ev[k];
        if (!e->triggered) { k++; continue; }
        uint64_t p = out + 32ull * (unsigned)count++;
        put64(p + 0, e->ident);
        uint32_t ff = (uint32_t)(uint16_t)e->filter | (uint32_t)e->flags << 16;
        put32(p + 8, ff);
        put32(p + 12, e->fflags);
        put64(p + 16, e->data);
        put64(p + 24, e->udata);
#if ME1_G3_TRACE
        if (e->filter == F_VIDEOOUT && e->ident == VO_EV_FLIP)
            G3(WW_DELIVER, qi, e->admit_ticks, e->data >> 16, e->vo_handle, p);
#endif
#if OVERLAP_TRACE
        if (e->filter == F_VIDEOOUT && e->ident == VO_EV_FLIP) {
            *delivered_flip = 1;
            lift_overlap_trace_vo_delivery(e->admit_ticks, tsc(), (int64_t)e->data >> 16);
        }
#endif
        if (e->flags & FL_CLEAR) {
            e->triggered = 0; e->fflags = 0; e->data = 0; e->flags &= (uint16_t)~(FL_ERROR | FL_EOF);
        }
        if (e->flags & FL_ONESHOT) remove_at(qi, k); else k++;
    }
    lift_equeue_deliveries += (unsigned)count;
    return count;
}

/* sceKernelWaitEqueue(eq, SceKernelEvent *ev, int num, int *out, SceKernelUseconds *timo) */
static uint64_t wait_equeue(const uint64_t *a, int video) {
    int qi = qidx(RDI);
    uint64_t ev = RSI, outp = RCX, timo = R8;
    uint64_t generation = qi >= 0 ? q[qi].generation : 0;
    int num = (int32_t)RDX;
    if (qi < 0) return K_EBADF;
    if (!ev) return K_EFAULT;
    if (num < 1) { if (gok(outp, 4)) put32(outp, 0); return K_EINVAL; }
    if (!gok(ev, 32ull * (unsigned)num)) return K_EFAULT;
    int has_timo = timo != 0;
    uint32_t us = has_timo && gok(timo, 4) ? get32(timo) : 0;
    uint64_t deadline = (has_timo && us) ? now_ns() + (uint64_t)us * 1000u : 0;
    int count;
    int waited = 0;
    LiftMainWaitsScope mw = {0};
#if OVERLAP_TRACE
    const uint64_t trace_start = lift_overlap_trace_begin();
    int delivered_flip = 0;
#endif
    for (;;) {
        poll_vblank(qi);
        count = collect(qi, ev, num
#if OVERLAP_TRACE
                        , &delivered_flip
#endif
        );
        if (count || (has_timo && us == 0)) break;                 /* event, or poll */
        if (deadline && now_ns() >= deadline) break;               /* timeout */
        {
            extern int lift_leaving(void) __attribute__((weak));
            if (lift_leaving && lift_leaving()) break;
        }
        if (!lift_wait_concurrent() && !deadline && !me1_has_runnable_other() && !has_vblank_source(qi)) {
            if (lift_equeue_deadlocks++ < 16)
                fprintf(stderr, "LIFT_EQUEUE_DEADLOCK eq=0x%llx name=%s events=%d: infinite wait, nothing can trigger\n",
                       (unsigned long long)RDI, q[qi].name, q[qi].n);
            break;
        }
        if (!waited) {
            waited = 1;
#if ME1_G3_TRACE
            for (int k = 0; k < q[qi].n; ++k) {
                const Ev *e = &q[qi].ev[k];
                if (e->filter == F_VIDEOOUT && e->ident == VO_EV_FLIP)
                    G3(WW_WAIT, qi, e->vo_handle, ev, generation, e->ident);
            }
#endif
            if (video) lift_overlap_dependency(OV_VO_BEGIN);
            lift_main_waits_enter(&mw, LIFT_MW_EQUEUE);
        }
        if (lift_wait_concurrent()) {
            uint64_t now=now_ns(),ns=deadline?(deadline>now?deadline-now:0):UINT64_MAX;
            /* Vblank remains clock-produced; wake to sample it even without a producer thread. */
            if(has_vblank_source(qi) && ns>16683334ull)ns=16683334ull;
            LiftCond *cond=lift_cond_ensure(&equeue_changed,&equeue_cond_ready);
#if defined(__SWITCH__) && defined(LIFT_PC_SAMPLER) && LIFT_PC_SAMPLER
            lift_pc_sampler_set_wait_site(1u);
#endif
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            { extern void lift_c2_set_t21_wait(uint32_t) __attribute__((weak)); if (lift_c2_set_t21_wait) lift_c2_set_t21_wait(3u); }
#endif
            int rc=lift_cond_wait_ns(cond,&g_equeue_lock,ns);
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            { extern void lift_c2_set_t21_wait(uint32_t) __attribute__((weak)); if (lift_c2_set_t21_wait) lift_c2_set_t21_wait(0u); }
#endif
#if defined(__SWITCH__) && defined(LIFT_PC_SAMPLER) && LIFT_PC_SAMPLER
            lift_pc_sampler_set_wait_site(0u);
#endif
            if(rc && rc!=ETIMEDOUT) {
                if (waited) { lift_main_waits_leave(&mw); if (video) lift_overlap_event(OV_VO_END, 0); }
#if OVERLAP_TRACE
                lift_overlap_trace_equeue(trace_start, 0);
#endif
                return K_EINVAL;
            }
        } else {
            lift_mutex_unlock(&g_equeue_lock);
            lift_sync_assert_unlocked();
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            { extern void lift_c2_set_t21_wait(uint32_t) __attribute__((weak)); if (lift_c2_set_t21_wait) lift_c2_set_t21_wait(3u); }
#endif
            me1_yield();
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            { extern void lift_c2_set_t21_wait(uint32_t) __attribute__((weak)); if (lift_c2_set_t21_wait) lift_c2_set_t21_wait(0u); }
#endif
            lift_mutex_lock(&g_equeue_lock);
        }
        if (qidx(RDI)!=qi || q[qi].generation!=generation) {
            if (waited) { lift_main_waits_leave(&mw); if (video) lift_overlap_event(OV_VO_END, 0); }
#if OVERLAP_TRACE
            lift_overlap_trace_equeue(trace_start, 0);
#endif
            if (gok(outp,4)) put32(outp,0);
            return K_EBADF;
        }
    }
    if (waited) {
        lift_main_waits_leave(&mw);
        if (video) lift_overlap_event(OV_VO_END, 0);
    }
#if OVERLAP_TRACE
    lift_overlap_trace_equeue(trace_start, delivered_flip);
#endif
    if (gok(outp, 4)) put32(outp, (uint32_t)count);
    G3(WW_RETURN, qi, ev, generation, count, waited);
    return count ? K_OK : K_ETIMEDOUT;
}

static uint64_t create_equeue(const uint64_t *a) {
    uint64_t eqp = RDI, name = RSI;
    if (!gok(eqp, 8) || !gok(name, 1)) return K_EINVAL;
    size_t len = strnlen((const char *)guest + name, (size_t)(EQ_GUEST_SIZE - name < 64 ? EQ_GUEST_SIZE - name : 64));
    if (len > 32) return K_ENAMETOOLONG;
    for (int i = 0; i < EQ_MAX; i++) {
        if (q[i].used) continue;
        memset(&q[i], 0, sizeof q[i]);
        q[i].used = 1;
        q[i].generation=++q_generation;
        memcpy(q[i].name, guest + name, len);
        put64(eqp, EQ_BASE + (uint64_t)i);
        LIFT_DIAG_PRINTF("[eq2] create h=0x%llx name=%s\n", (unsigned long long)(EQ_BASE + (uint64_t)i), q[i].name);
        return K_OK;
    }
    return K_ENOMEM;
}

static int seq(const char *n, const char *s) { return strcmp(n, s) == 0; }

/* Returns 1 if `name` was handled (*ret = RAX). a[] as in hle_dispatch. */
static int equeue_dispatch_locked(const char *name, const uint64_t *a, uint64_t *ret,unsigned operation) {
    if (name[0] != 's' || name[1] != 'c' || name[2] != 'e') return 0;
    uint64_t r;
    int qi;
    if (!strncmp(name, "sceKernel", 9)) {
        const char *n = name + 9;
        if ((operation==LIFT_OP_sceKernelCreateEqueue)) r = create_equeue(a);
        else if ((operation==LIFT_OP_sceKernelDeleteEqueue)) { qi = qidx(RDI); if (qi < 0) r = K_EBADF; else { q[qi].used = 0; r = K_OK; } }
        else if ((operation==LIFT_OP_sceKernelWaitEqueue)) {
            qi=qidx(RDI); int video=0;
            if(qi>=0) for(int j=0;j<q[qi].n;j++) if(q[qi].ev[j].filter==F_VIDEOOUT) {video=1;break;}
            uint64_t wt=video?lift_wait_enter(LIFT_WAIT_EQUEUE_FLIP):0; r=wait_equeue(a, video); lift_wait_leave(LIFT_WAIT_EQUEUE_FLIP,wt);
        }
        else if ((operation==LIFT_OP_sceKernelAddUserEvent) || (operation==LIFT_OP_sceKernelAddUserEventEdge)) {
            qi = qidx(RDI);
            r = qi < 0 ? K_EBADF : add_event(qi, (uint64_t)(int64_t)(int32_t)RSI, F_USER,
                                             (operation==LIFT_OP_sceKernelAddUserEventEdge) ? FL_CLEAR : 0, 0, 0);
        }
        else if ((operation==LIFT_OP_sceKernelTriggerUserEvent)) {
            qi = qidx(RDI);
            Ev *e = qi < 0 ? NULL : find(qi, (uint64_t)(int64_t)(int32_t)RSI, F_USER);
            if (qi < 0) r = K_EBADF;
            else if (!e) r = K_ENOENT;
            else { e->triggered = 1; e->udata = RDX; r = K_OK; }
        }
        else if ((operation==LIFT_OP_sceKernelDeleteUserEvent)) {
            qi = qidx(RDI);
            Ev *e = qi < 0 ? NULL : find(qi, (uint64_t)(int64_t)(int32_t)RSI, F_USER);
            if (qi < 0) r = K_EBADF;
            else if (!e) r = K_ENOENT;
            else { remove_at(qi, (int)(e - q[qi].ev)); r = K_OK; }
        }
        /* accessors on a SceKernelEvent in guest memory */
        else if ((operation==LIFT_OP_sceKernelGetEventId)) r = gok(RDI, 32) ? get64(RDI) : 0;
        else if ((operation==LIFT_OP_sceKernelGetEventFilter)) r = gok(RDI, 32) ? (uint64_t)(int64_t)(int16_t)get32(RDI + 8) : 0;
        else if ((operation==LIFT_OP_sceKernelGetEventData)) r = gok(RDI, 32) ? get64(RDI + 16) : 0;
        else if ((operation==LIFT_OP_sceKernelGetEventUserData)) r = gok(RDI, 32) ? get64(RDI + 24) : 0;
        else if ((operation==LIFT_OP_sceKernelGetEventFflags)) r = gok(RDI, 32) ? get32(RDI + 12) : 0;
        else return 0;
    } else if (!strncmp(name, "sceVideoOut", 11)) {
        const char *n = name + 11;
        int flip = (operation==LIFT_OP_sceVideoOutAddFlipEvent) || (operation==LIFT_OP_sceVideoOutDeleteFlipEvent);
        if ((operation==LIFT_OP_sceVideoOutAddFlipEvent) || (operation==LIFT_OP_sceVideoOutAddVblankEvent)) {
            /* (eq, handle, udata) */
            qi = qidx(RDI);
            if (!lift_videoout_port_ok((int32_t)RSI)) r = VO_E_INVALID_HANDLE;
            else if (qi < 0) r = VO_E_INVALID_EVENT_QUEUE;
            else {
                r = add_event(qi, flip ? VO_EV_FLIP : VO_EV_VBLANK, F_VIDEOOUT, 0, RDX, (int32_t)RSI);
                LIFT_DIAG_PRINTF("[eq2] %s eq=0x%llx handle=%d udata=0x%llx\n", n, (unsigned long long)RDI,
                       (int32_t)RSI, (unsigned long long)RDX);
            }
        }
        else if ((operation==LIFT_OP_sceVideoOutDeleteFlipEvent) || (operation==LIFT_OP_sceVideoOutDeleteVblankEvent)) {
            qi = qidx(RDI);
            if (!lift_videoout_port_ok((int32_t)RSI)) r = VO_E_INVALID_HANDLE;
            else if (qi < 0) r = VO_E_INVALID_EVENT_QUEUE;
            else {
                Ev *e = find(qi, flip ? VO_EV_FLIP : VO_EV_VBLANK, F_VIDEOOUT);
                if (e) remove_at(qi, (int)(e - q[qi].ev));
                r = K_OK;
            }
        }
        else if ((operation==LIFT_OP_sceVideoOutGetEventId) || (operation==LIFT_OP_sceVideoOutGetEventCount) || (operation==LIFT_OP_sceVideoOutGetEventData)) {
            uint64_t p = RDI;
            if (!gok(p, 32) || ((operation==LIFT_OP_sceVideoOutGetEventData) && !gok(RSI, 8))) r = VO_E_INVALID_ADDRESS;
            else if ((int16_t)get32(p + 8) != F_VIDEOOUT) r = (uint64_t)(int64_t)-22;
            else {
                uint64_t ident = get64(p), data = get64(p + 16);
                if ((operation==LIFT_OP_sceVideoOutGetEventCount)) r = (data >> 12) & 0xfu;
                else if ((operation==LIFT_OP_sceVideoOutGetEventData)) {
                    uint64_t d = data >> 16;
                    if (ident == VO_EV_FLIP && (int64_t)data < 0) d |= 0xffff000000000000ull;
                    put64(RSI, d);
                    r = K_OK;
                } else {
                    switch (ident) {
                    case 0x6: r = 0; break;                  /* Flip */
                    case 0x7: case 0x63: r = 1; break;       /* Vblank, SysVblank */
                    case 0x59: r = 2; break;                 /* PreVblankStart */
                    case 0x51: r = 8; break;                 /* SetMode */
                    case 0x54: r = 12; break;                /* Position */
                    default: r = VO_E_INVALID_EVENT; break;
                    }
                }
            }
        }
        else return 0;
    } else return 0;
    *ret = r;
    return 1;
}

#if OVERLAP_TRACE || ME1_G3_TRACE
void lift_equeue_trace_trigger_flip(int32_t handle, uint64_t arg, uint64_t admit_ticks) {
#else
void lift_equeue_trigger_flip(int32_t handle, uint64_t arg) {
#endif
 lift_mutex_lock(&g_equeue_lock);
 trigger_flip_locked(handle, arg
#if OVERLAP_TRACE || ME1_G3_TRACE
                     , admit_ticks
#endif
 );
 if(equeue_cond_ready)lift_cond_broadcast(&equeue_changed);
 lift_mutex_unlock(&g_equeue_lock);
}
#if OVERLAP_TRACE || ME1_G3_TRACE
/* Preserve the runtime ABI for flip producers outside the measured path. */
void lift_equeue_trigger_flip(int32_t handle, uint64_t arg) {
 lift_equeue_trace_trigger_flip(handle, arg, 0);
}
#endif
unsigned lift_equeue_resolve(const char *name) {
 if(!name)return 0;
 if(!strcmp(name,"sceKernelAddUserEvent"))return LIFT_OP_sceKernelAddUserEvent;
 if(!strcmp(name,"sceKernelAddUserEventEdge"))return LIFT_OP_sceKernelAddUserEventEdge;
 if(!strcmp(name,"sceKernelCreateEqueue"))return LIFT_OP_sceKernelCreateEqueue;
 if(!strcmp(name,"sceKernelDeleteEqueue"))return LIFT_OP_sceKernelDeleteEqueue;
 if(!strcmp(name,"sceKernelDeleteUserEvent"))return LIFT_OP_sceKernelDeleteUserEvent;
 if(!strcmp(name,"sceKernelGetEventData"))return LIFT_OP_sceKernelGetEventData;
 if(!strcmp(name,"sceKernelGetEventFflags"))return LIFT_OP_sceKernelGetEventFflags;
 if(!strcmp(name,"sceKernelGetEventFilter"))return LIFT_OP_sceKernelGetEventFilter;
 if(!strcmp(name,"sceKernelGetEventId"))return LIFT_OP_sceKernelGetEventId;
 if(!strcmp(name,"sceKernelGetEventUserData"))return LIFT_OP_sceKernelGetEventUserData;
 if(!strcmp(name,"sceKernelTriggerUserEvent"))return LIFT_OP_sceKernelTriggerUserEvent;
 if(!strcmp(name,"sceKernelWaitEqueue"))return LIFT_OP_sceKernelWaitEqueue;
 if(!strcmp(name,"sceVideoOutAddFlipEvent"))return LIFT_OP_sceVideoOutAddFlipEvent;
 if(!strcmp(name,"sceVideoOutAddVblankEvent"))return LIFT_OP_sceVideoOutAddVblankEvent;
 if(!strcmp(name,"sceVideoOutDeleteFlipEvent"))return LIFT_OP_sceVideoOutDeleteFlipEvent;
 if(!strcmp(name,"sceVideoOutDeleteVblankEvent"))return LIFT_OP_sceVideoOutDeleteVblankEvent;
 if(!strcmp(name,"sceVideoOutGetEventCount"))return LIFT_OP_sceVideoOutGetEventCount;
 if(!strcmp(name,"sceVideoOutGetEventData"))return LIFT_OP_sceVideoOutGetEventData;
 if(!strcmp(name,"sceVideoOutGetEventId"))return LIFT_OP_sceVideoOutGetEventId;
 return 0;
}
int lift_equeue_dispatch(const char *name,const uint64_t *a,uint64_t *ret) {return lift_equeue_dispatch_op(lift_equeue_resolve(name),name,a,ret);}
int lift_equeue_dispatch_op(unsigned operation,const char *name,const uint64_t *a,uint64_t *ret) {
 if(!operation)return 0;
 if(!__atomic_load_n(&equeue_waker_reg,__ATOMIC_RELAXED) && !__atomic_exchange_n(&equeue_waker_reg,1u,__ATOMIC_RELAXED)){
  extern void lift_leave_add_waker(void (*)(void)) __attribute__((weak));
  if(lift_leave_add_waker)lift_leave_add_waker(equeue_leave_wake);
 }
 if(!lift_mutex_try_lock(&g_equeue_lock)){
  LiftMainWaitsScope eq_mw={0};lift_main_waits_enter(&eq_mw,LIFT_MW_EQUEUE);
  lift_mutex_lock(&g_equeue_lock);
  lift_main_waits_leave(&eq_mw);
 }
 int result=equeue_dispatch_locked(name,a,ret,operation);
 if(result && equeue_cond_ready && (operation==LIFT_OP_sceKernelAddUserEvent || operation==LIFT_OP_sceKernelAddUserEventEdge || operation==LIFT_OP_sceKernelDeleteEqueue || operation==LIFT_OP_sceKernelDeleteUserEvent || operation==LIFT_OP_sceKernelTriggerUserEvent || operation==LIFT_OP_sceVideoOutAddFlipEvent || operation==LIFT_OP_sceVideoOutAddVblankEvent || operation==LIFT_OP_sceVideoOutDeleteFlipEvent || operation==LIFT_OP_sceVideoOutDeleteVblankEvent))lift_cond_broadcast(&equeue_changed);
 lift_mutex_unlock(&g_equeue_lock); return result;
}
