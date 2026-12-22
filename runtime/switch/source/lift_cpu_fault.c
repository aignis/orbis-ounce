#include "lift_cpu_fault.h"
#include <stdlib.h>
#ifdef __SWITCH__
#include <switch.h>
#endif

LiftCpuFault lift_cpu_first_fault;
unsigned lift_cpu_fault_state;

static unsigned copy_text(char *dst, unsigned cap, const char *src) {
    unsigned i = 0;
    if (!src) src = "";
    while (i + 1 < cap && src[i]) { dst[i] = src[i]; ++i; }
    dst[i] = 0;
    return src[i] != 0;
}

int lift_cpu_fault_snapshot(LiftCpuFault *out) {
    if (__atomic_load_n(&lift_cpu_fault_state, __ATOMIC_ACQUIRE) != 2) return 0;
    *out = lift_cpu_first_fault;
    return 1;
}

/* The optional sink observes the published RAM record. Recording and exit do
 * not depend on a sink or DIAG. The hosrun test sink writes this record to SD. */
__attribute__((weak)) void lift_cpu_fault_notify(const LiftCpuFault *fault) { (void)fault; }

static __attribute__((noreturn)) void fail(unsigned kind, uint64_t site, uint64_t function,
                                        const char *helper, const char *message, uint64_t host_return) {
    unsigned empty = 0;
    if (__atomic_compare_exchange_n(&lift_cpu_fault_state, &empty, 1, 0,
                                    __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
        LiftCpuFault *f = &lift_cpu_first_fault;
        f->version = 1; f->kind = kind; f->site = site;
        f->function = function; f->host_return = host_return;
        f->helper_truncated = copy_text(f->helper, sizeof f->helper, helper);
        f->message_truncated = copy_text(f->message, sizeof f->message, message);
        __atomic_store_n(&lift_cpu_fault_state, 2, __ATOMIC_RELEASE);
        lift_cpu_fault_notify(f);
    } else {
        /* A second failing thread must not terminate the process before the
         * winning thread publishes the first record. No sink is awaited. */
        while (__atomic_load_n(&lift_cpu_fault_state, __ATOMIC_ACQUIRE) == 1) {
#ifdef __aarch64__
            __asm__ volatile("yield");
#endif
        }
    }
#ifdef __SWITCH__
    svcExitProcess();
#else
    _Exit(86);
#endif
    __builtin_unreachable(); // Both platform termination APIs have a noreturn contract.
}

void lift_cpu_unsupported_fault(uint64_t site, uint64_t function, const char *message,
                                uint64_t host_return) {
    fail(LIFT_CPU_UNSUPPORTED, site, function, "_recomp_unsupported_instruction", message, host_return);
}

void lift_cpu_helper_fault(const char *helper, uint64_t host_return) {
    fail(LIFT_CPU_INCOMPLETE_HELPER, 0, 0, helper, "runtime helper is not implemented", host_return);
}
