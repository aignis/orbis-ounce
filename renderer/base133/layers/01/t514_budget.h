// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <atomic>
#include <cstdint>
#include "t514_budget_snapshot.h"
namespace T514 {
inline constexpr uint64_t Limit = 3200ull * 1024 * 1024;
inline constexpr uint64_t HostVisibleLimit = 2300ull * 1024 * 1024;
inline bool enabled{};
inline std::atomic_flag budget_lock = ATOMIC_FLAG_INIT;
inline T514BudgetSnapshot budget{Limit, HostVisibleLimit, 0, 0, 0, 0,
 1, sizeof(T514BudgetSnapshot), 0, 0, 0, 0};
struct BudgetLock {
 BudgetLock() { while (budget_lock.test_and_set(std::memory_order_acquire)) {} }
 ~BudgetLock() { budget_lock.clear(std::memory_order_release); }
};
// Called once with the selected physical device's actual propertyFlags,
// before installing allocation callbacks. Reconfiguration never erases live bytes.
inline bool Configure(uint32_t count, const uint32_t* flags) {
 BudgetLock lock;
 if (budget.initialized || !count || count > 32 || !flags) return false;
 uint32_t host_bits=0;
 for (uint32_t i=0;i<count;++i) if (flags[i] & 0x00000002u) host_bits |= uint32_t(1)<<i;
 budget.memory_type_count=count; budget.host_visible_type_bits=host_bits;
 budget.initialized=1; return true;
}
inline T514BudgetSnapshot Capture() { BudgetLock lock; return budget; }
inline bool Reserve(uint64_t bytes, uint32_t type) {
 BudgetLock lock;
 if (!budget.initialized || type >= budget.memory_type_count) { ++budget.rejected; return false; }
 const bool host=(budget.host_visible_type_bits & (uint32_t(1)<<type))!=0;
 if (bytes > Limit-budget.total_committed ||
     (host && bytes > HostVisibleLimit-budget.host_visible_committed)) {
  ++budget.rejected; return false;
 }
 budget.total_committed+=bytes;
 if (host) budget.host_visible_committed+=bytes;
 return true;
}
inline void Release(uint64_t bytes, uint32_t type) {
 BudgetLock lock;
 if (!budget.initialized || type >= budget.memory_type_count) { ++budget.accounting_errors; return; }
 const bool host=(budget.host_visible_type_bits & (uint32_t(1)<<type))!=0;
 if (bytes > budget.total_committed || (host && bytes > budget.host_visible_committed) ||
     (!host && bytes > budget.total_committed-budget.host_visible_committed)) {
  ++budget.accounting_errors; return;
 }
 budget.total_committed-=bytes;
 if (host) budget.host_visible_committed-=bytes;
}
}
