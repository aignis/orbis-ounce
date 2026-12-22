/* SPDX-License-Identifier: MIT */
#ifndef LIFT_ABORT_CONTEXT_H
#define LIFT_ABORT_CONTEXT_H
#include <stdint.h>
/* AArch64 entry snapshot, before C code; never an arbitrary stack walk. */
typedef struct { uint64_t x[31], sp, pc, gpr_valid; } LiftAbortContext;
void lift_crash_report_abort(const LiftAbortContext *context);
#endif
