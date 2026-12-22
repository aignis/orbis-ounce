/* SPDX-License-Identifier: MIT */
#ifndef LIFT_TRACE_CAPTURE_H
#define LIFT_TRACE_CAPTURE_H
#include <stdint.h>
#include <stddef.h>
#include "lift_runtime_trace.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Single consumer owns all state and IO. UI communicates through atomic requests. */
void lift_trace_capture_init(void);
void lift_trace_capture_worker_failed(void);
int lift_trace_capture_visible(void);
void lift_trace_capture_action(void);
void lift_trace_capture_line(char*,size_t);
void lift_trace_capture_shutdown(void);
/* Portable worker step; now is monotonic nanoseconds, never a guest timestamp. */
void lift_trace_capture_step(uint64_t now);
void lift_trace_capture_request_stop(void);
#ifdef __cplusplus
}
#endif
#endif
