// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// Attribution: ported from shadPS4 PR #5582 (src/video_core/renderer_vulkan/vk_occlusion.cpp).

#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <functional>

#include "common/logging/log.h"
#include "common/thread.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_occlusion.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

extern "C" int lift_session_append_profile(const char*, unsigned long, int) __attribute__((weak));
#if defined(ME1_OCCL_WAKE) && ME1_OCCL_WAKE
extern "C" void lift_occl_wake(void) __attribute__((weak));
#endif

#if OVERLAP_TRACE
extern "C" void lift_overlap_trace_zpass(uint64_t ns);
extern "C" void lift_overlap_trace_zpass_end(void);
#endif

#ifdef LIFT_PC_SAMPLER
#include <cstdint>
extern "C" void lift_pc_sampler_set_wait_site(uint8_t site);
namespace {
struct LiftPcWaitScope {
    explicit LiftPcWaitScope(uint8_t site) { lift_pc_sampler_set_wait_site(site); }
    ~LiftPcWaitScope() { lift_pc_sampler_set_wait_site(0); }
};
} // namespace
#define LIFT_PC_WAIT_SCOPE(site) LiftPcWaitScope _lift_pc_wait_scope_##__LINE__(site)
#else
#define LIFT_PC_WAIT_SCOPE(site) do {} while (0)
#endif

namespace Vulkan {

namespace {

std::atomic<u64> fence_flush{0};
std::atomic<u64> fence_skip_empty{0};
#if defined(ME1_F3_OCCL_LATENCY1) && ME1_F3_OCCL_LATENCY1
std::atomic<u64> diag_begin_stale{0};
std::atomic<u64> diag_delta_zero{0};
std::atomic<u64> diag_delta_pos{0};
#endif

constexpr u32 NumQueries = 16384;
constexpr u64 WaitSliceNs = 5'000'000;
constexpr u64 ValidBit = 1ULL << 63;
constexpr u32 DumpStride = 16;
constexpr u32 ZpassIncrementDisable = 1;

} // namespace

OcclusionCounter::OcclusionCounter(const Instance& instance_, Scheduler& scheduler_, u32 num_dbs_)
    : instance{instance_}, scheduler{scheduler_}, num_dbs{num_dbs_} {
    if (!instance.IsHostQueryResetSupported() ||
        VULKAN_HPP_DEFAULT_DISPATCHER.vkResetQueryPool == nullptr) {
        std::fprintf(
            stderr,
            "[T8_OCCL_UPSTREAM] occlusion disabled (hostQueryReset=%d, vkResetQueryPool=%p)\n",
            static_cast<int>(instance.IsHostQueryResetSupported()),
            reinterpret_cast<const void*>(VULKAN_HPP_DEFAULT_DISPATCHER.vkResetQueryPool));
        return;
    }
    const vk::Device device = instance.GetDevice();
    auto [result, query_pool] = device.createQueryPoolUnique({
        .queryType = vk::QueryType::eOcclusion,
        .queryCount = NumQueries,
    });
    if (result != vk::Result::eSuccess) {
        std::fprintf(stderr, "[T8_OCCL_UPSTREAM] createQueryPoolUnique failed: %d\n",
                     static_cast<int>(result));
        return;
    }
    pool = std::move(query_pool);
    query_flags = {};
    device.resetQueryPool(*pool, 0, NumQueries);
    results.resize(NumQueries * 2);
    pending_records.reserve(1024);
    records.reserve(1024);
    resolver = std::jthread(std::bind_front(&OcclusionCounter::ResolverThread, this));
}

OcclusionCounter::~OcclusionCounter() {
    if (resolver.joinable()) {
        resolver.request_stop();
        records_cv.notify_all();
        resolver.join();
    }
}

OcclusionCounter::DumpSlot& OcclusionCounter::SlotFor(VAddr address) {
    auto& slot = dump_slots[address];
    slot.address = address;
    return slot;
}

bool OcclusionCounter::Dump(VAddr address, u32 dbs, u32 stride) {
    if (!pool) {
        return false;
    }
    End();
#if defined(ME1_F3_OCCL_LATENCY1) && ME1_F3_OCCL_LATENCY1
    {
        const u32 eff_stride = stride ? stride : DumpStride;
        if (const u64* word = Word(address, 0, eff_stride)) {
            if ((*word & ValidBit) != 0) {
                diag_begin_stale.fetch_add(1, std::memory_order_relaxed);
            }
        }
    }
#endif
#if OVERLAP_TRACE
    lift_overlap_trace_zpass_end();
#endif
    const u64 cur_frame = frame_index.load(std::memory_order_acquire);
#if defined(T8_OCCL_GEN_GUARD) && T8_OCCL_GEN_GUARD
    const auto now = std::chrono::steady_clock::now();
#endif
    stat_issued.fetch_add(1, std::memory_order_relaxed);
    const u64 id = next_dump_id++;
#if defined(T8_OCCL_GEN_GUARD) && T8_OCCL_GEN_GUARD
    {
        std::scoped_lock gen_lk{gen_mutex};
        if (auto it = dump_slots.find(address); it != dump_slots.end() && !it->second.resolved) {
            stat_reissued_unpublished.fetch_add(1, std::memory_order_relaxed);
        }
        SlotFor(address) = {
            .address = address,
            .id = id,
            .query_end = query_write,
            .resolved = false,
        };
    }
#endif
    pending_records.push_back({
        .address = address,
        .id = id,
        .query_end = query_write,
        .tick = 0,
        .num_dbs = dbs ? dbs : num_dbs,
        .stride = stride ? stride : DumpStride,
        .end_frame = cur_frame,
#if defined(T8_OCCL_GEN_GUARD) && T8_OCCL_GEN_GUARD
        .end_time = now,
#else
        .end_time = {},
#endif
    });
    return true;
}

void OcclusionCounter::OnSubmit(u64 tick) {
    if (pending_records.empty()) {
        return;
    }
#if defined(T8_OCCL_GEN_GUARD) && T8_OCCL_GEN_GUARD
    u64 last_id = 0;
    {
        std::scoped_lock lk{mutex};
        if (tick < last_submit_tick) {
            tick = last_submit_tick;
        } else {
            last_submit_tick = tick;
        }
        for (auto& record : pending_records) {
            record.tick = tick;
            records.push_back(record);
        }
        last_id = pending_records.back().id;
        pending_records.clear();
    }
    records_cv.notify_one();
    {
        std::scoped_lock gen_lk{gen_mutex};
        if (dump_slots.size() > 8192) {
            std::erase_if(dump_slots, [&](const auto& pair) {
                return pair.second.resolved && (last_id - pair.second.id > 4096);
            });
        }
    }
#else
    const auto now = std::chrono::steady_clock::now();
    u64 last_id = 0;
    {
        std::scoped_lock lk{mutex};
        if (tick < last_submit_tick) {
            tick = last_submit_tick;
        } else {
            last_submit_tick = tick;
        }
        for (auto& record : pending_records) {
            if (auto it = dump_slots.find(record.address);
                it != dump_slots.end() && !it->second.resolved) {
                stat_reissued_unpublished.fetch_add(1, std::memory_order_relaxed);
            }
            SlotFor(record.address) = {
                .address = record.address,
                .id = record.id,
                .query_end = record.query_end,
                .resolved = false,
            };
            record.tick = tick;
            record.end_time = now;
            records.push_back(record);
        }
        last_id = pending_records.back().id;
        pending_records.clear();
        if (dump_slots.size() > 8192) {
            std::erase_if(dump_slots, [&](const auto& pair) {
                return pair.second.resolved && (last_id - pair.second.id > 4096);
            });
        }
    }
    records_cv.notify_one();
#endif
}

void OcclusionCounter::BeforeDraw(u32 db_count_control) {
    if (!pool) {
        return;
    }
    if (db_count_control & ZpassIncrementDisable) {
        End();
        return;
    }
    if (active) {
        return;
    }
    if (query_write - query_read.load(std::memory_order_acquire) >= NumQueries) {
        LOG_TRACE(Render_Vulkan, "Occlusion query pool exhausted ({}/{}), skipping query",
                  NumQueries, NumQueries);
        return;
    }
    scheduler.CommandBuffer().beginQuery(*pool, query_write % NumQueries, query_flags);
    active = true;
}

void OcclusionCounter::OnEndRendering() {
    End();
}

void OcclusionCounter::End() {
    if (!active) {
        return;
    }
    scheduler.CommandBuffer().endQuery(*pool, query_write % NumQueries);
    ++query_write;
    active = false;
}

u64* OcclusionCounter::Word(VAddr address, u32 db, u32 stride) const {
    if (address == 0) {
        return nullptr;
    }
    const VAddr word = address + static_cast<VAddr>(db) * stride;
    return reinterpret_cast<u64*>(word);
}

void OcclusionCounter::ResolverThread(std::stop_token stoken) {
    Common::SetCurrentThreadName("shadPS4:OcclusionResolver");
    std::vector<Record> batch;
    while (!stoken.stop_requested()) {
        {
            std::unique_lock lk{mutex};
            if (!records_cv.wait(lk, stoken, [this] { return !records.empty(); })) {
                return;
            }
            batch.swap(records);
            is_resolving = true;
        }
        size_t i = 0;
        while (i < batch.size()) {
            const u64 group_tick = batch[i].tick;
            size_t j = i + 1;
            while (j < batch.size() && batch[j].tick == group_tick) {
                ++j;
            }
            if (!WaitTick(group_tick, stoken) || !ResolveGroup(&batch[i], j - i, stoken)) {
                return;
            }
            i = j;
        }
        batch.clear();
        {
            std::unique_lock lk{mutex};
            is_resolving = false;
        }
    }
}

bool OcclusionCounter::WaitTick(u64 tick, std::stop_token stoken) {
    auto* sem = scheduler.GetMasterSemaphore();
    while (sem->Wait(tick, WaitSliceNs) == vk::Result::eTimeout) {
        if (stoken.stop_requested()) {
            return false;
        }
    }
    return true;
}

bool OcclusionCounter::Resolve(const Record& record, std::stop_token stoken) {
    return ResolveGroup(&record, 1, stoken);
}

bool OcclusionCounter::ResolveGroup(const Record* group, size_t group_size,
                                    std::stop_token /*stoken*/) {
    if (group_size == 0) {
        return true;
    }
    const vk::Device device = instance.GetDevice();
    const u64 first = query_read.load(std::memory_order_relaxed);
    const u64 last = group[group_size - 1].query_end;
    const u64 span = last > first ? (last - first) : 0;

    // Bulk read [first, last) across the circular pool in at most 2 calls (wrap-safe).
    bool chunk_ok[2] = {false, false};
    u64 chunk0_end = 0;
    if (span > 0 && span <= NumQueries) {
        u64 out_off = 0;
        int chunk_idx = 0;
        for (u64 query = first; query < last && chunk_idx < 2;) {
            const u32 slot = static_cast<u32>(query % NumQueries);
            const u32 count = static_cast<u32>(std::min<u64>(last - query, NumQueries - slot));
            vk::Result result{};
            {
                LIFT_PC_WAIT_SCOPE(3);
                result = device.getQueryPoolResults(
                    *pool, slot, count, count * 2 * sizeof(u64), results.data() + out_off * 2,
                    2 * sizeof(u64),
                    vk::QueryResultFlagBits::e64 | vk::QueryResultFlagBits::eWithAvailability |
                        vk::QueryResultFlagBits::eWait);
            }
            chunk_ok[chunk_idx] = (result == vk::Result::eSuccess || result == vk::Result::eNotReady);
            out_off += count;
            if (chunk_idx == 0) {
                chunk0_end = out_off;
            }
            query += count;
            ++chunk_idx;
        }
    }

    struct GroupEntry {
        u64 total{};
        u64 lost{};
        bool complete{true};
        bool published{false};
    };
    thread_local std::vector<GroupEntry> entries;
    entries.resize(group_size);

    u64 prev_end = first;
    for (size_t k = 0; k < group_size; ++k) {
        const Record& record = group[k];
        bool complete = true;
#if defined(ME1_F3_OCCL_LATENCY1) && ME1_F3_OCCL_LATENCY1
        u64 added = 0;
#endif
#if defined(T8_OCCL_ZPASS_ACCUM) && T8_OCCL_ZPASS_ACCUM
        constexpr u64 MaxZPass = ValidBit - 1;
        u64 next_total = total;
#endif
        const u64 rec_end = record.query_end;
        if (rec_end > prev_end) {
            for (u64 q = prev_end; q < rec_end; ++q) {
                const u64 idx = q - first;
                const bool in_range = (span <= NumQueries) && (idx < span);
                const bool read = in_range && ((idx < chunk0_end) ? chunk_ok[0] : chunk_ok[1]);
                if (read && results[2 * idx + 1] != 0) {
#if defined(ME1_F3_OCCL_LATENCY1) && ME1_F3_OCCL_LATENCY1
                    added += results[2 * idx];
#endif
#if defined(T8_OCCL_ZPASS_ACCUM) && T8_OCCL_ZPASS_ACCUM
                    next_total += std::min(results[2 * idx], MaxZPass - next_total);
#else
                    total += results[2 * idx];
#endif
                } else {
                    complete = false;
                    ++lost;
                    stat_lost.fetch_add(1, std::memory_order_relaxed);
                }
            }
            prev_end = rec_end;
        }
#if defined(ME1_F3_OCCL_LATENCY1) && ME1_F3_OCCL_LATENCY1
        if (added == 0) {
            diag_delta_zero.fetch_add(1, std::memory_order_relaxed);
        } else {
            diag_delta_pos.fetch_add(1, std::memory_order_relaxed);
        }
#endif
#if defined(T8_OCCL_ZPASS_ACCUM) && T8_OCCL_ZPASS_ACCUM
        // A stale dump still advances the counter. The guard only controls guest writes.
        if (complete) {
            total = next_total;
        }
#endif
        entries[k] = {
            .total = total,
            .lost = lost,
            .complete = complete,
            .published = false,
        };
    }

    const auto publish_samples = [&](const Record& record, u64 rec_total) {
        for (u32 db = 0; db < record.num_dbs; ++db) {
            if (u64* word = Word(record.address, db, record.stride)) {
                std::atomic_ref<u64>{*word}.store(ValidBit | (rec_total + db) / record.num_dbs,
                                                  std::memory_order_release);
            }
        }
    };

    bool any_published = false;
#if defined(T8_OCCL_GEN_GUARD) && T8_OCCL_GEN_GUARD
    {
        std::scoped_lock lk{mutex};
        if (last > first) {
            if (VULKAN_HPP_DEFAULT_DISPATCHER.vkResetQueryPool != nullptr) {
                for (u64 query = first; query < last;) {
                    const u32 slot = static_cast<u32>(query % NumQueries);
                    const u32 count =
                        static_cast<u32>(std::min<u64>(last - query, NumQueries - slot));
                    device.resetQueryPool(*pool, slot, count);
                    query += count;
                }
            }
            query_read.store(last, std::memory_order_release);
        }
    }
    {
        std::scoped_lock gen_lk{gen_mutex};
        for (size_t k = 0; k < group_size; ++k) {
            const Record& record = group[k];
            GroupEntry& entry = entries[k];
            DumpSlot& slot = SlotFor(record.address);
            const bool current_generation =
                slot.address == record.address && slot.id == record.id;
            if (current_generation) {
                slot.total = entry.total;
                slot.lost = entry.lost;
                slot.resolved = true;
            }
            if (entry.complete && current_generation) {
                publish_samples(record, entry.total);
                entry.published = true;
                any_published = true;
            }
        }
    }
#else
    {
        std::scoped_lock lk{mutex};
        if (last > first) {
            if (VULKAN_HPP_DEFAULT_DISPATCHER.vkResetQueryPool != nullptr) {
                for (u64 query = first; query < last;) {
                    const u32 slot = static_cast<u32>(query % NumQueries);
                    const u32 count =
                        static_cast<u32>(std::min<u64>(last - query, NumQueries - slot));
                    device.resetQueryPool(*pool, slot, count);
                    query += count;
                }
            }
            query_read.store(last, std::memory_order_release);
        }
        for (size_t k = 0; k < group_size; ++k) {
            const Record& record = group[k];
            GroupEntry& entry = entries[k];
            DumpSlot& slot = SlotFor(record.address);
            const bool current_generation =
                slot.address == record.address && slot.id == record.id;
            if (current_generation) {
                slot.total = entry.total;
                slot.lost = entry.lost;
                slot.resolved = true;
            }
        }
    }
    for (size_t k = 0; k < group_size; ++k) {
        GroupEntry& entry = entries[k];
        if (entry.complete) {
            publish_samples(group[k], entry.total);
            entry.published = true;
            any_published = true;
        }
    }
#endif

#if defined(ME1_OCCL_WAKE) && ME1_OCCL_WAKE
    if (any_published && lift_occl_wake) {
        lift_occl_wake();
    }
#else
    (void)any_published;
#endif

    const u64 pub_frame = frame_index.load(std::memory_order_acquire);
    const auto pub_now = std::chrono::steady_clock::now();
    u64 f0 = 0, f1 = 0, f2 = 0, f3p = 0;
    u64 ns_sum = 0, ns_max = 0, pub_count = 0;
    for (size_t k = 0; k < group_size; ++k) {
        if (!entries[k].published) {
            continue;
        }
        const Record& record = group[k];
        const u64 df = pub_frame >= record.end_frame ? (pub_frame - record.end_frame) : 0;
        if (df == 0) {
            ++f0;
        } else if (df == 1) {
            ++f1;
        } else if (df == 2) {
            ++f2;
        } else {
            ++f3p;
        }
        const auto elapsed = pub_now - record.end_time;
        const u64 ns = static_cast<u64>(std::max<s64>(
            0, std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()));
#if OVERLAP_TRACE
        lift_overlap_trace_zpass(ns);
#endif
        ns_sum += ns;
        if (ns > ns_max) {
            ns_max = ns;
        }
        ++pub_count;
    }
    if (pub_count > 0) {
        if (f0) stat_lat_f0.fetch_add(f0, std::memory_order_relaxed);
        if (f1) stat_lat_f1.fetch_add(f1, std::memory_order_relaxed);
        if (f2) stat_lat_f2.fetch_add(f2, std::memory_order_relaxed);
        if (f3p) stat_lat_f3p.fetch_add(f3p, std::memory_order_relaxed);
        stat_ns_sum.fetch_add(ns_sum, std::memory_order_relaxed);
        u64 prev_max = stat_ns_max.load(std::memory_order_relaxed);
        while (ns_max > prev_max &&
               !stat_ns_max.compare_exchange_weak(prev_max, ns_max, std::memory_order_relaxed)) {}
        stat_published.fetch_add(pub_count, std::memory_order_relaxed);
    }
    return true;
}

void OcclusionCounter::OnFence() {
    if (!pool) {
        return;
    }
    End();
#if defined(ME1_F3_OCCL_LATENCY1) && ME1_F3_OCCL_LATENCY1
    return;
#endif
    if (pending_records.empty()) {
        std::scoped_lock lk{mutex};
        if (records.empty() && !is_resolving) {
            return;
        }
#if defined(T8_OCCL_NO_EMPTY_FLUSH) && T8_OCCL_NO_EMPTY_FLUSH
        fence_skip_empty.fetch_add(1, std::memory_order_relaxed);
        return;
#endif
    }
    fence_flush.fetch_add(1, std::memory_order_relaxed);
    scheduler.Flush();
}

void OcclusionCounter::OnFrameBoundary() {
    frame_index.fetch_add(1, std::memory_order_release);
}

OcclusionCounter::Stats OcclusionCounter::TakeStats() {
    const auto flushed = fence_flush.exchange(0, std::memory_order_relaxed);
    const auto skipped = fence_skip_empty.exchange(0, std::memory_order_relaxed);
    if (lift_session_append_profile) {
#if defined(ME1_F3_OCCL_LATENCY1) && ME1_F3_OCCL_LATENCY1
        const auto begin_stale = diag_begin_stale.exchange(0, std::memory_order_relaxed);
        const auto delta_zero = diag_delta_zero.exchange(0, std::memory_order_relaxed);
        const auto delta_pos = diag_delta_pos.exchange(0, std::memory_order_relaxed);
        char line[192];
        const int length = std::snprintf(
            line, sizeof(line),
            "OCCL_STATS fence_flush=%llu fence_skip_empty=%llu begin_stale=%llu delta_zero=%llu "
            "delta_pos=%llu\n",
            static_cast<unsigned long long>(flushed), static_cast<unsigned long long>(skipped),
            static_cast<unsigned long long>(begin_stale),
            static_cast<unsigned long long>(delta_zero),
            static_cast<unsigned long long>(delta_pos));
#else
        char line[128];
        const int length = std::snprintf(
            line, sizeof(line), "OCCL_STATS fence_flush=%llu fence_skip_empty=%llu\n",
            static_cast<unsigned long long>(flushed), static_cast<unsigned long long>(skipped));
#endif
        if (length > 0 && static_cast<size_t>(length) < sizeof(line)) {
            (void)lift_session_append_profile(line, static_cast<unsigned long>(length), 1);
        }
    }

    Stats s;
    s.issued = stat_issued.exchange(0, std::memory_order_relaxed);
    s.published = stat_published.exchange(0, std::memory_order_relaxed);
    s.lost = stat_lost.exchange(0, std::memory_order_relaxed);
    s.reissued_unpublished = stat_reissued_unpublished.exchange(0, std::memory_order_relaxed);
    s.lat_f0 = stat_lat_f0.exchange(0, std::memory_order_relaxed);
    s.lat_f1 = stat_lat_f1.exchange(0, std::memory_order_relaxed);
    s.lat_f2 = stat_lat_f2.exchange(0, std::memory_order_relaxed);
    s.lat_f3p = stat_lat_f3p.exchange(0, std::memory_order_relaxed);
    s.ns_end_to_publish_sum = stat_ns_sum.exchange(0, std::memory_order_relaxed);
    s.ns_end_to_publish_max = stat_ns_max.exchange(0, std::memory_order_relaxed);
    s.pool_ready = static_cast<bool>(pool);
    s.host_query_reset = instance.IsHostQueryResetSupported();
    s.has_reset_fn = VULKAN_HPP_DEFAULT_DISPATCHER.vkResetQueryPool != nullptr;
    return s;
}

} // namespace Vulkan
#endif
