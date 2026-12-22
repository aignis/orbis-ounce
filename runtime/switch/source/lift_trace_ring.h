#ifndef LIFT_TRACE_RING_H
#define LIFT_TRACE_RING_H

#include <stddef.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    uint64_t seq;
    char text[384];
} LiftTraceRecord;

typedef void (*LiftTraceRingLockFn)(void *context);
typedef void (*LiftTraceRingVisitFn)(const LiftTraceRecord *record, void *context);
typedef void (*LiftTraceRingWriteFn)(uint64_t seq, const char *text, size_t len, void *context);

typedef struct {
    LiftTraceRecord *records;
    unsigned capacity;
    unsigned next_seq;
    LiftTraceRingLockFn lock;
    LiftTraceRingLockFn unlock;
    void *context;
} LiftTraceRing;

static inline void lift_trace_ring_push(LiftTraceRing *ring, const char *text, size_t len,
                                        LiftTraceRingWriteFn write_full, void *write_context) {
    if (!ring || !ring->records || !ring->capacity || !text || !len) return;
    if (len >= sizeof(ring->records[0].text)) len = sizeof(ring->records[0].text) - 1;
#ifdef LIFT_TRACE_RING_UNSAFE_TEST
    unsigned seq = __atomic_fetch_add(&ring->next_seq, 1, __ATOMIC_RELAXED);
    if (ring->lock) ring->lock(ring->context);
#else
    if (ring->lock) ring->lock(ring->context);
    unsigned seq = ring->next_seq++;
#endif
    LiftTraceRecord *record = &ring->records[seq % ring->capacity];
    record->seq = seq;
    memcpy(record->text, text, len);
    record->text[len] = 0;
    if (write_full) write_full(seq, record->text, len, write_context);
    if (ring->unlock) ring->unlock(ring->context);
}

static inline unsigned lift_trace_ring_visit(LiftTraceRing *ring, LiftTraceRingVisitFn visit,
                                             void *visit_context) {
    if (!ring || !ring->records || !ring->capacity || !visit) return 0;
    if (ring->lock) ring->lock(ring->context);
#ifdef LIFT_TRACE_RING_UNSAFE_TEST
    unsigned end = __atomic_load_n(&ring->next_seq, __ATOMIC_RELAXED);
#else
    unsigned end = ring->next_seq;
#endif
    unsigned first = end > ring->capacity ? end - ring->capacity : 0;
    unsigned expected = end - first;
    for (unsigned seq = first; seq < end; seq++) {
        LiftTraceRecord *record = &ring->records[seq % ring->capacity];
        if (record->seq == seq) visit(record, visit_context);
    }
    if (ring->unlock) ring->unlock(ring->context);
    return expected;
}

#endif
