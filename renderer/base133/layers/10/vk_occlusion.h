// SPDX-FileCopyrightText: Copyright 2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// Attribution: ported from shadPS4 PR #5582 (src/video_core/renderer_vulkan/vk_occlusion.h).

#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "common/types.h"
#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

class Instance;
class Scheduler;

class OcclusionCounter {
public:
    struct Stats {
        u64 issued = 0;
        u64 published = 0;
        u64 lost = 0;
        u64 reissued_unpublished = 0;
        u64 lat_f0 = 0;
        u64 lat_f1 = 0;
        u64 lat_f2 = 0;
        u64 lat_f3p = 0;
        u64 ns_end_to_publish_sum = 0;
        u64 ns_end_to_publish_max = 0;
        bool pool_ready = false;
        bool host_query_reset = false;
        bool has_reset_fn = false;
    };

    explicit OcclusionCounter(const Instance& instance, Scheduler& scheduler, u32 num_dbs = 8);
    ~OcclusionCounter();

    bool Dump(VAddr address, u32 num_dbs = 8, u32 stride = 16);
    void BeforeDraw(u32 db_count_control);
    void OnEndRendering();
    void OnFence();
    void OnSubmit(u64 tick);
    void OnFrameBoundary();

    Stats TakeStats();

private:
    struct Record {
        VAddr address;
        u64 id;
        u64 query_end;
        u64 tick;
        u32 num_dbs;
        u32 stride;
        u64 end_frame;
        std::chrono::steady_clock::time_point end_time;
    };

    struct DumpSlot {
        VAddr address{};
        u64 id{};
        u64 query_end{};
        u64 total{};
        u64 lost{};
        bool resolved{};
    };

    void End();
    u64* Word(VAddr address, u32 db, u32 stride) const;
    DumpSlot& SlotFor(VAddr address);

    void ResolverThread(std::stop_token stoken);
    bool WaitTick(u64 tick, std::stop_token stoken);
    bool Resolve(const Record& record, std::stop_token stoken);
    bool ResolveGroup(const Record* group, size_t group_size, std::stop_token stoken);

    const Instance& instance;
    Scheduler& scheduler;
    const u32 num_dbs;
    vk::QueryControlFlags query_flags;
    vk::UniqueQueryPool pool;

    bool active{};
    u64 query_write{};
    std::atomic<u64> query_read{};
    u64 next_dump_id{1};
    u64 last_submit_tick{0};

#if defined(T8_OCCL_GEN_GUARD) && T8_OCCL_GEN_GUARD
    // Guards dump_slots and guarded publish_samples only. Never nested with mutex.
    std::mutex gen_mutex;
#endif
    std::mutex mutex;
    std::condition_variable_any records_cv;
    bool is_resolving{false};
    std::vector<Record> records;
    std::vector<Record> pending_records;
    std::unordered_map<VAddr, DumpSlot> dump_slots;

    u64 total{};
    u64 lost{};
    std::vector<u64> results;

    std::atomic<u64> frame_index{0};
    std::atomic<u64> stat_issued{0};
    std::atomic<u64> stat_published{0};
    std::atomic<u64> stat_lost{0};
    std::atomic<u64> stat_reissued_unpublished{0};
    std::atomic<u64> stat_lat_f0{0};
    std::atomic<u64> stat_lat_f1{0};
    std::atomic<u64> stat_lat_f2{0};
    std::atomic<u64> stat_lat_f3p{0};
    std::atomic<u64> stat_ns_sum{0};
    std::atomic<u64> stat_ns_max{0};

    std::jthread resolver;
};

} // namespace Vulkan
