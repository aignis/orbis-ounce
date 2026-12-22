/* SPDX-License-Identifier: MIT */
#ifndef LIFT_SERVICE_OWNER_H
#define LIFT_SERVICE_OWNER_H
#include <stdint.h>
#ifndef __cplusplus
#include <stdatomic.h>
#endif
#ifdef LIFT_SYNC_CHECKS
typedef struct {
#ifdef __cplusplus
 uint64_t owner; /* same ABI as the C atomic word; access only through C helpers */
#else
 _Atomic uint64_t owner;
#endif
 uint32_t depth;
} LiftServiceOwner;
#ifdef __cplusplus
extern "C" {
#endif
uint64_t lift_service_tid(void);
void lift_service_owner_enter(LiftServiceOwner*,const char*);
void lift_service_owner_leave(LiftServiceOwner*,const char*);
unsigned lift_service_owner_pause(LiftServiceOwner*);
void lift_service_owner_restore(LiftServiceOwner*,unsigned);
#ifdef __cplusplus
}
#endif
#endif
#endif
