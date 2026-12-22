#ifdef ME1_OVERLAP_TRACE
extern "C" void lift_overlap_trace_guest_write(unsigned kind);
#endif

// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// Attribution: adapted from shadPS4 PR #5582 (occlusion query pool ring, no #5585 predication).

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <mutex>
#include <unordered_map>

#include "t8_occlusion_query.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

namespace T8::OcclusionQuery {
namespace {

constexpr u32 Slots = 4096;
constexpr u64 OcclusionCounterValidMask = 0x8000000000000000ULL;
constexpr u64 OcclusionCounterStep = 0x2FFFFFFULL;

enum class SlotState : u8 {
    NeedsReset,
    Ready,
    Active,
    ClosedPendingAddr,
    Pending,
};

struct Slot {
    SlotState state = SlotState::NeedsReset;
    u64 tick = 0;
    u64* guest_addr = nullptr;
    std::chrono::steady_clock::time_point pending_since{};
};

struct QueryRing {
    VkQueryPool pool = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    std::array<Slot, Slots> slots{};
    u32 next_alloc = 0;
    s32 active_slot = -1;
    s32 closed_slot = -1;
    bool pending_begin = false;
    u64 synthetic_counter = OcclusionCounterStep;
};

std::mutex g_mutex;
std::unordered_map<const Vulkan::Scheduler*, QueryRing> g_rings;
std::atomic<u64> g_occl_issued{0};
std::atomic<u64> g_occl_real{0};
std::atomic<u64> g_occl_synth{0};
std::atomic<u64> g_occl_zero{0};
std::atomic<u64> g_occl_end_prevalid{0};
std::atomic<u64> g_occl_timeout{0};

void WriteSyntheticVisible(QueryRing& ring, u64* guest_addr) {
    if (!guest_addr) {
        return;
    }
    *guest_addr = ring.synthetic_counter | OcclusionCounterValidMask;
    ring.synthetic_counter += OcclusionCounterStep;
    g_occl_synth.fetch_add(1, std::memory_order_relaxed);
}

void PollCompletedLocked(QueryRing& ring, Vulkan::Scheduler& scheduler) {
    if (!ring.pool) {
        return;
    }
    auto* sem = scheduler.GetMasterSemaphore();
    const auto now = std::chrono::steady_clock::now();
    for (u32 i = 0; i < Slots; ++i) {
        auto& slot = ring.slots[i];
        if (slot.state != SlotState::Pending || !slot.tick) {
            continue;
        }
        if (sem->IsFree(slot.tick)) {
            u64 samples = 0;
            // Non-blocking poll: unavailable queries retain their slot until a later poll.
            const VkResult result = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetQueryPoolResults(
                ring.device, ring.pool, i, 1, sizeof(samples), &samples, sizeof(u64),
                VK_QUERY_RESULT_64_BIT);
            if (result == VK_SUCCESS) {
                if (slot.guest_addr) {
                    *slot.guest_addr = samples | OcclusionCounterValidMask;
#ifdef ME1_OVERLAP_TRACE
                    lift_overlap_trace_guest_write(6);
#endif
                    g_occl_real.fetch_add(1, std::memory_order_relaxed);
                    if (samples == 0) {
                        g_occl_zero.fetch_add(1, std::memory_order_relaxed);
                    }
                }
                slot.guest_addr = nullptr;
                slot.tick = 0;
                slot.pending_since = {};
                slot.state = SlotState::NeedsReset;
                continue;
            }
        }
        if (slot.pending_since.time_since_epoch().count() != 0 &&
            now - slot.pending_since > std::chrono::milliseconds(200)) {
            WriteSyntheticVisible(ring, slot.guest_addr);
#ifdef ME1_OVERLAP_TRACE
            if (slot.guest_addr) lift_overlap_trace_guest_write(6);
#endif
            g_occl_timeout.fetch_add(1, std::memory_order_relaxed);
            slot.guest_addr = nullptr;
            slot.tick = 0;
            slot.pending_since = {};
            slot.state = SlotState::NeedsReset;
        }
    }
}

void ResetNeedsResetLocked(QueryRing& ring, VkCommandBuffer cmd) {
    if (!ring.pool) {
        return;
    }
    u32 i = 0;
    while (i < Slots) {
        if (ring.slots[i].state != SlotState::NeedsReset) {
            ++i;
            continue;
        }
        const u32 start = i;
        while (i < Slots && ring.slots[i].state == SlotState::NeedsReset) {
            ring.slots[i].state = SlotState::Ready;
            ++i;
        }
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdResetQueryPool(cmd, ring.pool, start, i - start);
    }
}

void CloseActiveLocked(QueryRing& ring, Vulkan::Scheduler& scheduler, bool keep_for_addr,
                       bool in_render_pass) {
    if (ring.active_slot < 0) {
        return;
    }
    const u32 idx = static_cast<u32>(ring.active_slot);
    if (ring.pool && in_render_pass) {
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdEndQuery(
            static_cast<VkCommandBuffer>(scheduler.CommandBuffer()), ring.pool, idx);
    }
    auto& slot = ring.slots[idx];
    if (keep_for_addr && ring.pool && in_render_pass) {
        slot.state = SlotState::ClosedPendingAddr;
        slot.tick = scheduler.CurrentTick();
        ring.closed_slot = ring.active_slot;
    } else {
        slot.state = SlotState::NeedsReset;
        slot.tick = 0;
        slot.guest_addr = nullptr;
    }
    ring.active_slot = -1;
}

} // namespace

void Init(const Vulkan::Scheduler* scheduler, const Vulkan::Instance& instance) {
    std::lock_guard lock(g_mutex);
    auto& ring = g_rings[scheduler];
    ring.device = static_cast<VkDevice>(instance.GetDevice());
    VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    ci.queryType = VK_QUERY_TYPE_OCCLUSION;
    ci.queryCount = Slots;
    if (VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateQueryPool(ring.device, &ci, nullptr, &ring.pool) !=
        VK_SUCCESS) {
        ring.pool = VK_NULL_HANDLE;
    }
}

void Destroy(Vulkan::Scheduler* scheduler) {
    u64 last = 0;
    {
        std::lock_guard lock(g_mutex);
        auto it = g_rings.find(scheduler);
        if (it == g_rings.end()) {
            return;
        }
        for (const auto& slot : it->second.slots) {
            if (slot.state == SlotState::Pending || slot.state == SlotState::ClosedPendingAddr) {
                last = std::max(last, slot.tick);
            }
        }
    }
    if (last) {
        scheduler->GetMasterSemaphore()->Wait(last);
    }
    {
        std::lock_guard lock(g_mutex);
        auto it = g_rings.find(scheduler);
        if (it == g_rings.end()) {
            return;
        }
        PollCompletedLocked(it->second, *scheduler);
        if (it->second.pool) {
            VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyQueryPool(it->second.device, it->second.pool,
                                                             nullptr);
        }
        g_rings.erase(it);
    }
}

void OnNewCommandBuffer(Vulkan::Scheduler& scheduler) {
    std::lock_guard lock(g_mutex);
    auto it = g_rings.find(&scheduler);
    if (it == g_rings.end()) {
        return;
    }
    auto& ring = it->second;
    PollCompletedLocked(ring, scheduler);
    if (!scheduler.IsRendering()) {
        ResetNeedsResetLocked(ring, static_cast<VkCommandBuffer>(scheduler.CommandBuffer()));
    }
}

void PollCompleted(Vulkan::Scheduler& scheduler) {
    std::lock_guard lock(g_mutex);
    auto it = g_rings.find(&scheduler);
    if (it == g_rings.end()) {
        return;
    }
    PollCompletedLocked(it->second, scheduler);
}

bool HasPending(const Vulkan::Scheduler& scheduler) {
    std::lock_guard lock(g_mutex);
    auto it = g_rings.find(&scheduler);
    if (it == g_rings.end() || !it->second.pool) {
        return false;
    }
    for (const auto& slot : it->second.slots) {
        if (slot.state == SlotState::Pending) {
            return true;
        }
    }
    return false;
}

bool HasPendingInCurrentTick(const Vulkan::Scheduler& scheduler) {
    std::lock_guard lock(g_mutex);
    auto it = g_rings.find(&scheduler);
    if (it == g_rings.end() || !it->second.pool) {
        return false;
    }
    const u64 current_tick = scheduler.CurrentTick();
    for (const auto& slot : it->second.slots) {
        if (slot.state == SlotState::Pending && slot.tick == current_tick) {
            return true;
        }
    }
    return false;
}

void StartQueryLocked(QueryRing& ring, Vulkan::Scheduler& scheduler) {
    if (!ring.pool) {
        ring.active_slot = -1;
        return;
    }
    for (u32 offset = 0; offset < Slots; ++offset) {
        const u32 idx = (ring.next_alloc + offset) % Slots;
        if (ring.slots[idx].state != SlotState::Ready) {
            continue;
        }
        auto& slot = ring.slots[idx];
        slot.state = SlotState::Active;
        slot.tick = 0;
        slot.guest_addr = nullptr;
        ring.active_slot = static_cast<s32>(idx);
        ring.next_alloc = (idx + 1) % Slots;
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdBeginQuery(
            static_cast<VkCommandBuffer>(scheduler.CommandBuffer()), ring.pool, idx, 0);
        g_occl_issued.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    ring.active_slot = -1;
}

void BeginQuery(Vulkan::Scheduler& scheduler) {
    std::lock_guard lock(g_mutex);
    auto it = g_rings.find(&scheduler);
    if (it == g_rings.end() || !it->second.pool) {
        return;
    }
    auto& ring = it->second;
    if (ring.active_slot >= 0) {
        CloseActiveLocked(ring, scheduler, false, scheduler.IsRendering());
    }
    if (ring.closed_slot >= 0) {
        auto& closed = ring.slots[static_cast<u32>(ring.closed_slot)];
        closed.state = SlotState::NeedsReset;
        closed.tick = 0;
        closed.guest_addr = nullptr;
        ring.closed_slot = -1;
    }
    ring.pending_begin = true;
}

void OnBeginRendering(Vulkan::Scheduler& scheduler) {
    std::lock_guard lock(g_mutex);
    auto it = g_rings.find(&scheduler);
    if (it == g_rings.end() || !it->second.pool) {
        return;
    }
    auto& ring = it->second;
    if (!ring.pending_begin || !scheduler.IsRendering() || ring.active_slot >= 0) {
        return;
    }
    ring.pending_begin = false;
    StartQueryLocked(ring, scheduler);
}

void EndQuery(Vulkan::Scheduler& scheduler, u64* guest_addr) {
    if (guest_addr && (*guest_addr & OcclusionCounterValidMask) != 0) {
        g_occl_end_prevalid.fetch_add(1, std::memory_order_relaxed);
        *guest_addr = 0;
    }
    std::lock_guard lock(g_mutex);
    auto it = g_rings.find(&scheduler);
    if (it == g_rings.end()) {
        return;
    }
    auto& ring = it->second;
    if (ring.pending_begin) {
        ring.pending_begin = false;
        if (guest_addr) {
            *guest_addr = OcclusionCounterValidMask;
        }
        return;
    }
    if (ring.active_slot >= 0) {
        const u32 idx = static_cast<u32>(ring.active_slot);
        if (ring.pool && scheduler.IsRendering()) {
            VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdEndQuery(
                static_cast<VkCommandBuffer>(scheduler.CommandBuffer()), ring.pool, idx);
            auto& slot = ring.slots[idx];
            slot.tick = scheduler.CurrentTick();
            slot.guest_addr = guest_addr;
            slot.pending_since = std::chrono::steady_clock::now();
            slot.state = guest_addr ? SlotState::Pending : SlotState::NeedsReset;
        } else {
            auto& slot = ring.slots[idx];
            slot.tick = 0;
            slot.guest_addr = nullptr;
            slot.state = SlotState::NeedsReset;
            if (ring.pool) {
                WriteSyntheticVisible(ring, guest_addr);
            }
        }
        ring.active_slot = -1;
        return;
    }
    if (ring.closed_slot >= 0) {
        const u32 idx = static_cast<u32>(ring.closed_slot);
        auto& slot = ring.slots[idx];
        slot.guest_addr = guest_addr;
        slot.pending_since = std::chrono::steady_clock::now();
        slot.state = (ring.pool && guest_addr) ? SlotState::Pending : SlotState::NeedsReset;
        ring.closed_slot = -1;
        return;
    }
    WriteSyntheticVisible(ring, guest_addr);
}

void EnsureClosed(Vulkan::Scheduler& scheduler) {
    std::lock_guard lock(g_mutex);
    auto it = g_rings.find(&scheduler);
    if (it == g_rings.end()) {
        return;
    }
    // Called from Scheduler::EndRendering() right before endRendering() (is_rendering already
    // cleared), and from SubmitExecution() after EndRendering() (active_slot already -1).
    CloseActiveLocked(it->second, scheduler, true, true);
}

Stats TakeStats() {
    Stats s;
    s.issued = g_occl_issued.exchange(0, std::memory_order_relaxed);
    s.real = g_occl_real.exchange(0, std::memory_order_relaxed);
    s.synth = g_occl_synth.exchange(0, std::memory_order_relaxed);
    s.zero = g_occl_zero.exchange(0, std::memory_order_relaxed);
    s.end_prevalid = g_occl_end_prevalid.exchange(0, std::memory_order_relaxed);
    s.timeout = g_occl_timeout.exchange(0, std::memory_order_relaxed);
    return s;
}

} // namespace T8::OcclusionQuery
