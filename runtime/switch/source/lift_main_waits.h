/* SPDX-License-Identifier: MIT */
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LIFT_MW_MUTEX = 0,
    LIFT_MW_COND,
    LIFT_MW_SEMA,
    LIFT_MW_EVF,
    LIFT_MW_HLE_LOCK,
    LIFT_MW_JOIN,
    LIFT_MW_EQUEUE,
    LIFT_MW_VO,
    LIFT_MW_SLEEP,
    LIFT_MW_YIELD,
    LIFT_MW_KIND_COUNT
} LiftMainWaitKind;

#if defined(LIFT_DIAG_OVERLAP) && LIFT_DIAG_OVERLAP

typedef struct {
    uint64_t t0;
    uint64_t c0;
    unsigned kind;
    int active;
} LiftMainWaitsScope;

typedef struct {
    int valid;
    uint64_t wall_ns;
    uint64_t cpu_ns;
    uint64_t total_wait_ns;
    uint64_t desched_ns;
    uint64_t skew_ns;
    uint64_t kind_ns[LIFT_MW_KIND_COUNT];
    uint64_t kind_count[LIFT_MW_KIND_COUNT];
} LiftMainWaitsSample;

void lift_main_waits_enter(LiftMainWaitsScope *scope, unsigned kind);
void lift_main_waits_leave(LiftMainWaitsScope *scope);
int lift_main_waits_sample(LiftMainWaitsSample *out);
void lift_main_waits_init_baseline(void);
void lift_main_waits_set_main(void);
void lift_main_waits_reset_for_test(void);
void lift_main_waits_set_test_clocks(uint64_t (*wall_ticks_fn)(void),
                                     uint64_t (*cpu_ticks_fn)(void),
                                     uint64_t freq_hz,
                                     int (*is_main_fn)(void));

#else

typedef struct {
    int unused;
} LiftMainWaitsScope;

typedef struct {
    int valid;
} LiftMainWaitsSample;

static inline void lift_main_waits_enter(LiftMainWaitsScope *scope, unsigned kind) {
    (void)scope;
    (void)kind;
}
static inline void lift_main_waits_leave(LiftMainWaitsScope *scope) {
    (void)scope;
}
static inline int lift_main_waits_sample(LiftMainWaitsSample *out) {
    if (out) out->valid = 0;
    return 0;
}
static inline void lift_main_waits_init_baseline(void) {}
static inline void lift_main_waits_set_main(void) {}

#endif

#ifdef __cplusplus
}
#endif
