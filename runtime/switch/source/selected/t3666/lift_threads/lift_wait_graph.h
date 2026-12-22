/* Opt-in host diagnostic. No hooks or state exist in default builds. */
#ifndef LIFT_WAIT_GRAPH_H
#define LIFT_WAIT_GRAPH_H
#include <stdint.h>
#if defined(LIFT_WAIT_GRAPH) && !defined(__SWITCH__)
#define LIFT_WG_ENABLED 1
typedef struct { uint64_t name,args[8],phase,since,predicate,active,rbp; } LiftWgFrame;
typedef struct { uint64_t tid,name,args[8],phase,since,predicate,active,calls,seq,rbp; } LiftWgSnapshot;
void lift_wg_enter(const char*,const uint64_t*,uint64_t,LiftWgFrame*);
void lift_wg_name(const char*);
void lift_wg_leave(const LiftWgFrame*);
void lift_wg_wait(int);
void lift_wg_predicate(uint64_t);
int lift_wg_read(int,LiftWgSnapshot*);
void lift_wg_lock(const void*,int);
uint64_t lift_wg_owner(const void*);
void lift_wg_flip(uint64_t,int,int);
void lift_wg_start(void);
#define LIFT_WG_LOCK(m,b) lift_wg_lock((m),(b))
#define LIFT_WG_WAIT(b) lift_wg_wait(b)
#else
#define LIFT_WG_LOCK(m,b) ((void)0)
#define LIFT_WG_WAIT(b) ((void)0)
#endif
#endif
