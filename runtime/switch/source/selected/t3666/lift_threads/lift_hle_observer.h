#pragma once
#include <stdint.h>

/* Opt-in diagnostic, one writer (the runtime OS thread), independent readers.
 * Slots -1..47 are fibers, NOT OS threads or proof of which fiber is executing.
 * No wait/retry in the reader; output is cleared on busy/unknown. */
#define LIFT_HLE_OBSERVER_SLOTS 49
#define LIFT_HLE_FIELDS(X) \
    X(lifetime) X(identity) X(site) X(depth) X(route) \
    X(event) X(event_identity) X(event_site) X(event_depth) X(event_route)
enum { LIFT_HLE_RESOLVING, LIFT_HLE_GENERIC, LIFT_HLE_MEMCPY,
       LIFT_HLE_MEMMOVE, LIFT_HLE_MEMSET, LIFT_HLE_UNRESOLVED };
enum { LIFT_HLE_RESET = 1, LIFT_HLE_ENTER, LIFT_HLE_RESOLVE,
       LIFT_HLE_LEAVE, LIFT_HLE_RETIRE };
enum { LIFT_HLE_UNKNOWN, LIFT_HLE_VALID, LIFT_HLE_BUSY };
typedef struct {
#define LIFT_HLE_MEMBER(n) uint64_t n;
    LIFT_HLE_FIELDS(LIFT_HLE_MEMBER)
#undef LIFT_HLE_MEMBER
} LiftHleValue;
typedef struct { uint64_t generation; LiftHleValue value; } LiftHleSnapshot;
typedef struct { int slot; LiftHleValue previous, entered; } LiftHleFrame;
#ifdef LIFT_HLE_OBSERVER
void lift_hle_observer_enter(int slot, uint64_t identity, uint64_t site, LiftHleFrame *frame);
void lift_hle_observer_resolve(int slot, unsigned route);
void lift_hle_observer_leave(const LiftHleFrame *frame);
void lift_hle_observer_reset(int slot);
void lift_hle_observer_retire(int slot);
int lift_hle_observer_read(int slot, LiftHleSnapshot *out);
#endif
