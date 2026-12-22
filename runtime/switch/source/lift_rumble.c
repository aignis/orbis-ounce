#include "lift_rumble.h"
#include <stdatomic.h>
#include <stddef.h>

_Static_assert(sizeof(LiftRumbleParams) == 2, "Orbis vibration ABI size");
_Static_assert(offsetof(LiftRumbleParams, small_motor) == 1, "small second");
_Static_assert(offsetof(LiftRumbleParams, large_motor) == 0, "large first");
_Static_assert(ATOMIC_LLONG_LOCK_FREE == 2, "rumble mailbox must be lock free");

/* Low 16 bits: payload. High 48 bits: stop epoch. One atomic publication
 * prevents mixed motor pairs and preserves close->set stop ordering. */
static _Atomic unsigned long long desired;
void lift_rumble_set(LiftRumbleParams p) {
    unsigned long long old = atomic_load_explicit(&desired, memory_order_relaxed);
    unsigned payload = ((unsigned)p.large_motor << 8) | p.small_motor;
    while (!atomic_compare_exchange_weak_explicit(&desired, &old,
            (old & ~0xffffULL) | payload, memory_order_release, memory_order_relaxed)) {}
}

void lift_rumble_stop(void) {
    unsigned long long old = atomic_load_explicit(&desired, memory_order_relaxed);
    while (!atomic_compare_exchange_weak_explicit(&desired, &old,
            (old & ~0xffffULL) + 0x10000ULL, memory_order_release, memory_order_relaxed)) {}
}

uint64_t lift_rumble_snapshot(void) {
    return atomic_load_explicit(&desired, memory_order_acquire);
}
