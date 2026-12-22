// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
// v1: bytes include reservations in flight; HOST_VISIBLE is a subset of total.
// Returns 0 on success, -1 for unsupported version/size or null output.
typedef struct T514BudgetSnapshot {
 uint64_t total_limit, host_visible_limit, total_committed, host_visible_committed;
 uint64_t rejected, accounting_errors;
 uint32_t version, size, initialized, memory_type_count;
 uint32_t host_visible_type_bits, reserved;
} T514BudgetSnapshot;
int t514_budget_snapshot(uint32_t version, uint32_t size, T514BudgetSnapshot* output);
#ifdef __cplusplus
}
#endif
