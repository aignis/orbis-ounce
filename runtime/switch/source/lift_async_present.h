/* T3609 experimental: host request ownership does NOT protect guest bytes. */
#ifndef LIFT_ASYNC_PRESENT_H
#define LIFT_ASYNC_PRESENT_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
/* slot: guest slot of the submitting thread, kept so a completion trace names it
 * even when the callback runs on the coordinator thread. */
typedef struct {int32_t handle,index; int64_t arg; uint64_t address,submit_tsc; int32_t slot; int32_t early_notify;} LiftAsyncPresent;
typedef void (*LiftAsyncComplete)(const LiftAsyncPresent*,int);
int lift_async_present_enabled(void);
/* reserve -> publish -> handoff -> completion; never hold VO/bridge/API locks here. */
int lift_async_present_submit(const LiftAsyncPresent*,LiftAsyncComplete);
int lift_async_present_submit_ex(const LiftAsyncPresent*,LiftAsyncComplete,LiftAsyncComplete);
/* T4098: same admission but with the publication watermark fixed when the guest
 * admitted the flip (lift_videoout.c). UINT64_MAX == submit_ex (old behaviour). */
int lift_async_present_submit_ex_gen(const LiftAsyncPresent*,uint64_t,LiftAsyncComplete,LiftAsyncComplete);
void lift_async_present_complete_flip(void);
void lift_async_present_drain(void);
void lift_async_present_drain_all(void);
void lift_async_present_close(void);
void lift_async_present_handoff(void);
void lift_async_present_result(int);
int lift_async_present_slot(void);
uint64_t lift_async_present_admitted(void);
int lift_vc_is_cp_thread(void);
#ifdef __cplusplus
}
#endif
#endif
