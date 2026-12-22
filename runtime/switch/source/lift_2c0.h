/* SPDX-License-Identifier: MIT */
#ifndef LIFT_2C0_H
#define LIFT_2C0_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef enum {LIFT_2C0_GUEST,LIFT_2C0_CP,LIFT_2C0_PENDING_OPS,LIFT_2C0_AUDIO,
#if defined(LIFT_T73_SIX_CORE)
LIFT_2C0_INPUT,LIFT_2C0_AUX,LIFT_2C0_DRAW_REC,
#endif
LIFT_2C0_ROLES} Lift2c0Role;
typedef struct {
 uint64_t updates,process,chosen,before,after;
 int32_t core_now,ideal,priority;
 uint32_t valid,info_rc,before_rc,priority_rc,set_rc,after_rc;
} Lift2c0Record;
typedef struct {uint64_t generation;Lift2c0Record roles[LIFT_2C0_ROLES];} Lift2c0Snapshot;
/* Register before worker start; context must remain valid until callbacks quiesce.
 * Callback runs outside the record mutex, may read snapshots, and must return.
 * It is an optional fatal persistence path, NOT a hot-path logger. */
typedef void (*Lift2c0FatalSink)(const Lift2c0Snapshot*,void*);
void lift_2c0_set_fatal_sink(Lift2c0FatalSink sink,void *context);
void lift_2c0_snapshot(Lift2c0Snapshot *out);
/* T61: set_rc marker persisted by the unchanged 09b affinity serializer.
 * No selected service bit means the profile is unavailable, never a downgrade. */
#define LIFT_2C0_PROFILE_UNAVAILABLE UINT32_C(0xfffffffe)
/* T61/T73 profile objects only: -1 pending/error, 0 unavailable, 1 verified.
 * Not called by the default runtime or the guest executor. */
int lift_2c0_profile_available(void);
uint32_t lift_2c0_role_handle(Lift2c0Role role);
void lift_2c0_bind_role(Lift2c0Role role);
void lift_2c0_bind(const char *name,int guest);
uint32_t lift_2c0_role_handle(Lift2c0Role role);
#ifdef __cplusplus
}
#endif
#endif
