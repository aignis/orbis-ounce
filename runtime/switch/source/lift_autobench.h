/* SPDX-License-Identifier: MIT */
#ifndef LIFT_AUTOBENCH_H
#define LIFT_AUTOBENCH_H
#include <stdint.h>
#include <stddef.h>
#define LIFT_BENCH_MAX_STEPS 32
/* Native HID masks, same input path as the normal pad sampler. */
typedef struct { uint64_t at_ms, duration_ms, buttons; } LiftBenchPress;
typedef struct { unsigned enabled,count; uint64_t timeout_ms,settle_ms; LiftBenchPress press[LIFT_BENCH_MAX_STEPS]; } LiftBenchPlan;
enum { LIFT_BENCH_OFF, LIFT_BENCH_LOADING, LIFT_BENCH_MEASURING, LIFT_BENCH_DONE, LIFT_BENCH_TIMEOUT, LIFT_BENCH_ABORT };
typedef struct { LiftBenchPlan plan; unsigned state; uint64_t start_ms,last_ms,ready_since_ms,mark_ms; unsigned ready_tracking,marked; } LiftBench;
int lift_bench_parse(LiftBenchPlan *,const char *);
void lift_bench_begin(LiftBench *,const LiftBenchPlan *,uint64_t);
/* Returns 1 exactly on the mark transition. Readiness must be a real load witness,
 * not elapsed time/FPS. Missing readiness always times out. No threads/locks. */
int lift_bench_step(LiftBench *,uint64_t,int ready,int abort,uint64_t *buttons);
void lift_autobench_init(uint64_t now_ns);
int lift_autobench_poll(uint64_t now_ns,uint64_t *buttons);
int lift_autobench_active(void);
#endif
