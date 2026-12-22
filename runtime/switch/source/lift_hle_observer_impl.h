#pragma once
#include "lift_hle_observer.h"
/* Included once by lift_dispatch.c: no new link input for existing builders.
 * Owner values are touched only on the runtime OS thread. Publication uses
 * seq_cst atomic scalar accesses INCLUDING payload, avoiding C data races and
 * mixed snapshots on weakly ordered ARM. No double-buffer/old-valid fallback.
 * No yield, callbacks, allocation, IO or locks inside publication. */
#ifdef LIFT_HLE_OBSERVER
_Static_assert(__atomic_always_lock_free(8, 0), "observer requires lock-free u64");
typedef struct { uint64_t generation; LiftHleValue value; } LiftHlePublished;
static LiftHlePublished hle_published[LIFT_HLE_OBSERVER_SLOTS];
static LiftHleValue hle_owner[LIFT_HLE_OBSERVER_SLOTS];
#ifndef LIFT_HLE_PUBLISH_HOOK
#define LIFT_HLE_PUBLISH_HOOK(slot) ((void)(slot))
#endif
#ifndef LIFT_HLE_READ_HOOK
#define LIFT_HLE_READ_HOOK(slot) ((void)(slot))
#endif
static int hle_index(int slot) { return slot >= -1 && slot < 48 ? slot + 1 : -1; }
static void hle_publish(int slot) {
    int i = hle_index(slot);
    LiftHlePublished *p = &hle_published[i];
    uint64_t seq = __atomic_load_n(&p->generation, __ATOMIC_SEQ_CST);
    __atomic_store_n(&p->generation, seq + 1, __ATOMIC_SEQ_CST);
    LIFT_HLE_PUBLISH_HOOK(slot);
#define LIFT_HLE_STORE(n) \
    __atomic_store_n(&p->value.n, hle_owner[i].n, __ATOMIC_SEQ_CST); \
    LIFT_HLE_PUBLISH_HOOK(slot);
    LIFT_HLE_FIELDS(LIFT_HLE_STORE)
#undef LIFT_HLE_STORE
    __atomic_store_n(&p->generation, seq + 2, __ATOMIC_SEQ_CST);
}
int lift_hle_observer_read(int slot, LiftHleSnapshot *out) {
    *out = (LiftHleSnapshot){0};
    int i = hle_index(slot);
    if (i < 0) return LIFT_HLE_UNKNOWN;
    LiftHlePublished *p = &hle_published[i];
    uint64_t seq = __atomic_load_n(&p->generation, __ATOMIC_SEQ_CST);
    if (!seq) return LIFT_HLE_UNKNOWN;
    if (seq & 1) return LIFT_HLE_BUSY;
    LiftHleSnapshot copy = { .generation = seq };
#define LIFT_HLE_LOAD(n) copy.value.n = __atomic_load_n(&p->value.n, __ATOMIC_SEQ_CST);
    LIFT_HLE_FIELDS(LIFT_HLE_LOAD)
#undef LIFT_HLE_LOAD
    LIFT_HLE_READ_HOOK(slot);
    if (__atomic_load_n(&p->generation, __ATOMIC_SEQ_CST) != seq) return LIFT_HLE_BUSY;
    *out = copy;
    return LIFT_HLE_VALID;
}
static void hle_event(LiftHleValue *v, unsigned event, const LiftHleValue *source) {
    v->event = event;
    v->event_identity = source->identity; v->event_site = source->site;
    v->event_depth = source->depth; v->event_route = source->route;
}
void lift_hle_observer_enter(int slot, uint64_t identity, uint64_t site, LiftHleFrame *f) {
    *f = (LiftHleFrame){ .slot = slot };
    int i = hle_index(slot);
    if (i < 0) return;
    f->previous = hle_owner[i];
    LiftHleValue v = { .lifetime = hle_owner[i].lifetime, .identity = identity,
        .site = site, .depth = hle_owner[i].depth + 1, .route = LIFT_HLE_RESOLVING };
    hle_event(&v, LIFT_HLE_ENTER, &v);
    f->entered = v; hle_owner[i] = v; hle_publish(slot);
}
void lift_hle_observer_resolve(int slot, unsigned route) {
    int i = hle_index(slot);
    if (i < 0 || !hle_owner[i].depth) return;
    LiftHleValue *v = &hle_owner[i];
    v->route = route; hle_event(v, LIFT_HLE_RESOLVE, v); hle_publish(slot);
}
void lift_hle_observer_leave(const LiftHleFrame *f) {
    int i = hle_index(f->slot);
    if (i < 0 || f->entered.lifetime != hle_owner[i].lifetime) return;
    LiftHleValue exited = hle_owner[i];
    hle_owner[i] = f->previous;
    hle_event(&hle_owner[i], LIFT_HLE_LEAVE, &exited);
    hle_publish(f->slot);
}
static void hle_clear(int slot, unsigned event) {
    int i = hle_index(slot);
    if (i < 0) return;
    LiftHleValue previous = hle_owner[i];
    hle_owner[i] = (LiftHleValue){ .lifetime = previous.lifetime + 1 };
    hle_event(&hle_owner[i], event, &previous); hle_publish(slot);
}
void lift_hle_observer_reset(int slot) { hle_clear(slot, LIFT_HLE_RESET); }
void lift_hle_observer_retire(int slot) { hle_clear(slot, LIFT_HLE_RETIRE); }
#endif
