/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef LIFT_PC_SAMPLER_H
#define LIFT_PC_SAMPLER_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct LiftPcSampleHeader {
    char magic[4];         /* "ME1P" */
    uint32_t version;      /* 1 */
    uint32_t record_size;  /* 24 */
    uint32_t flags;        /* bit 0 = auto_off */
    uint64_t anchor_addr;  /* (uint64_t)(uintptr_t)&lift_session_start */
    uint64_t sample_count; /* number of 24-byte records */
} LiftPcSampleHeader;

typedef struct LiftPcSampleRecord {
    uint64_t ts_ns; /* monotonic ns relative to tramo=1 start */
    uint64_t pc;    /* sampled EL0 PC */
    int32_t slot;   /* -1 = main, 21 = t21 */
    uint32_t flags; /* sampled PSTATE / flags */
} LiftPcSampleRecord;

#if defined(__STDC_VERSION__) && __STDC_VERSION__ >= 201112L
_Static_assert(sizeof(LiftPcSampleHeader) == 32u, "LiftPcSampleHeader must be 32 bytes");
_Static_assert(sizeof(LiftPcSampleRecord) == 24u, "LiftPcSampleRecord must be 24 bytes");
#endif

#if defined(LIFT_PC_SAMPLER) && LIFT_PC_SAMPLER

void lift_pc_sampler_start(void);
void lift_pc_sampler_mark_normandy(void);
void lift_pc_sampler_stop(void);

#else

static inline void lift_pc_sampler_start(void) {}
static inline void lift_pc_sampler_mark_normandy(void) {}
static inline void lift_pc_sampler_stop(void) {}

#endif /* LIFT_PC_SAMPLER */

void lift_pc_sampler_dump_all_threads(const char *reason);

#ifdef __cplusplus
}
#endif

#endif /* LIFT_PC_SAMPLER_H */
