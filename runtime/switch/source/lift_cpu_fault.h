#pragma once
#include <stdint.h>

enum { LIFT_CPU_UNSUPPORTED = 1, LIFT_CPU_INCOMPLETE_HELPER = 2 };
typedef struct {
    uint32_t version, kind;
    uint64_t site, function, host_return;
    uint32_t message_truncated, helper_truncated;
    char helper[96], message[256];
} LiftCpuFault;

/* Published once (state 2, release). Independent of DIAG, stdio and allocation. */
extern LiftCpuFault lift_cpu_first_fault;
extern unsigned lift_cpu_fault_state;
int lift_cpu_fault_snapshot(LiftCpuFault *out);
void lift_cpu_fault_notify(const LiftCpuFault *fault);
__attribute__((noreturn)) void lift_cpu_unsupported_fault(
    uint64_t site, uint64_t function, const char *message, uint64_t host_return);
__attribute__((noreturn)) void lift_cpu_helper_fault(const char *helper, uint64_t host_return);
