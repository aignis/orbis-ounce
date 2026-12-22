/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <stdint.h>
/* All times in milliseconds, same monotonic clock as OVERLAY MARK/SAMPLER.
 * HUD: text each draw even with menu closed; revision before draw, ack after.
 * Shared capture_exit result must be drawn and acknowledged after closure. */
#ifdef __cplusplus
extern "C" {
#endif
void lift_off_bench_mark(uint64_t now_ms);
void lift_off_bench_finish(uint64_t now_ms);
void lift_off_bench_poll(uint64_t now_ms);
int lift_off_bench_active(void);
unsigned lift_off_bench_revision(void);
void lift_off_bench_text(char *out,size_t cap,uint64_t now_ms);

#ifdef __cplusplus
}
#endif
