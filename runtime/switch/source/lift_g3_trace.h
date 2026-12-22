#pragma once

#if ME1_G3_TRACE
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
uint64_t lift_g3_event(const char *event, uint64_t a, uint64_t b, uint64_t c,
                       uint64_t d, uint64_t e);
#ifdef __cplusplus
}
extern "C" thread_local uint64_t lift_g3_copy, lift_g3_ticket, lift_g3_cp_ticket;
#else
extern _Thread_local uint64_t lift_g3_copy, lift_g3_ticket, lift_g3_cp_ticket;
#endif
#define G3(event, a, b, c, d, e) lift_g3_event(#event, (a), (b), (c), (d), (e))
#else
#define G3(event, a, b, c, d, e) ((void)0)
#endif
