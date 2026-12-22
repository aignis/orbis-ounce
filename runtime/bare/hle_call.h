/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef LIFT_HLE_CALL_H
#define LIFT_HLE_CALL_H
#define HLE_CALL_RET 304
#define HLE_CALL_FP_SET 312
#define HLE_CALL_FP_BITS 320
#define HLE_CALL_SIZE 336
#define HLE_BRIDGE_SIZE 864
#ifndef __ASSEMBLER__
#include <stddef.h>
#include <stdint.h>
typedef struct { uint64_t value, fp_set, fp_bits; } LiftHleResult;
typedef struct __attribute__((aligned(16))) {
    uint64_t args[38];
    LiftHleResult result;
    uint64_t reserved;
} LiftHleCall;
_Static_assert(offsetof(LiftHleCall,result.value)==HLE_CALL_RET,"HLE integer result ABI");
_Static_assert(offsetof(LiftHleCall,result.fp_set)==HLE_CALL_FP_SET,"HLE FP selector ABI");
_Static_assert(offsetof(LiftHleCall,result.fp_bits)==HLE_CALL_FP_BITS,"HLE FP bits ABI");
_Static_assert(sizeof(LiftHleCall)==HLE_CALL_SIZE,"HLE frame ABI");
/* Scalar results use the C return; the bridge publishes it in result.value.
 * FP bits/selectors are explicit output fields. Each caller owns its result. */
uint64_t hle_dispatch(const char *, const uint64_t *);
uint64_t hle_dispatch_frame(const char *, const uint64_t *, LiftHleResult *);
unsigned me1_math_resolve(const char *);
int me1_math_dispatch_op(unsigned, const uint64_t *, uint64_t *, uint64_t, LiftHleResult *);
int me1_math_dispatch_frame(const char *, const uint64_t *, uint64_t *, uint64_t, LiftHleResult *);
#endif
#endif
