#ifndef LIFT_TRACE_STATS_H
#define LIFT_TRACE_STATS_H

#include <stddef.h>
#include <string.h>

#define LIFT_TRACE_STATS_CAP 64

typedef struct {
    const char *name;
    unsigned count;
} LiftTraceNameCount;

typedef struct {
    unsigned name_n;
    LiftTraceNameCount names[LIFT_TRACE_STATS_CAP];
} LiftTraceStats;

typedef void (*LiftTraceStatsLockFn)(void *context);

static inline void lift_trace_stats_add(LiftTraceStats *stats, const char *name,
                                        LiftTraceStatsLockFn lock,
                                        LiftTraceStatsLockFn unlock, void *context) {
    if (!stats || !name) return;
    if (lock) lock(context);
    for (unsigned i = 0; i < stats->name_n; i++) {
        if (strcmp(stats->names[i].name, name) == 0) {
            stats->names[i].count++;
            if (unlock) unlock(context);
            return;
        }
    }
    if (stats->name_n < LIFT_TRACE_STATS_CAP) {
        LiftTraceNameCount *entry = &stats->names[stats->name_n++];
        entry->name = name;
        entry->count = 1;
    }
    if (unlock) unlock(context);
}

static inline size_t lift_trace_stats_snapshot(const LiftTraceStats *stats,
                                               LiftTraceNameCount *out, size_t cap,
                                               LiftTraceStatsLockFn lock,
                                               LiftTraceStatsLockFn unlock, void *context) {
    if (!stats || !out) return 0;
    if (lock) lock(context);
    size_t n = stats->name_n < cap ? stats->name_n : cap;
    memcpy(out, stats->names, n * sizeof(*out));
    if (unlock) unlock(context);
    return n;
}

#endif
