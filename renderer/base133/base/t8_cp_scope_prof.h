// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>

#ifdef __SWITCH__
#ifndef u128
#define u128 nx_u128
#include <switch/arm/counter.h>
#undef u128
#else
#include <switch/arm/counter.h>
#endif
#else
#include <chrono>
#endif

namespace T8::CpProf {

enum ScopeId : uint16_t {
    ID_Liverpool_ProcessCommands = 0,
    ID_Liverpool_ProcessGfxStep,
    ID_Liverpool_ProcessComputeStep,
    ID_Liverpool_ProcessCeStep,
    ID_Rasterizer_Draw,
    ID_Rasterizer_DrawIndirect,
    ID_Rasterizer_DispatchDirect,
    ID_Rasterizer_DispatchIndirect,
    ID_Rasterizer_FilterDraw,
    ID_Rasterizer_PrepareRenderState,
    ID_Rasterizer_EliminateFastClear,
    ID_Rasterizer_Resolve,
    ID_Rasterizer_DepthStencilCopy,
    ID_Rasterizer_BindResources,
    ID_Rasterizer_BindBuffers,
    ID_Rasterizer_BindTextures,
    ID_Rasterizer_BeginRendering,
    ID_Rasterizer_OnSubmit,
    ID_Rasterizer_Flush,
    ID_BufferCache_BindVertexBuffers,
    ID_BufferCache_BindIndexBuffer,
    ID_BufferCache_ObtainBuffer,
    ID_BufferCache_ObtainBufferForImage,
    ID_BufferCache_SynchronizeBuffer,
    ID_BufferCache_SynchronizeBuffersInRange,
    ID_BufferCache_DownloadBufferMemory,
    ID_BufferCache_InvalidateMemory,
    ID_BufferCache_ReadMemory,
    ID_BufferCache_RunGarbageCollector,
    ID_TextureCache_FindImage,
    ID_TextureCache_FindTexture,
    ID_TextureCache_FindRenderTarget,
    ID_TextureCache_FindDepthTarget,
    ID_TextureCache_RefreshImage,
    ID_TextureCache_InvalidateMemory,
    ID_TextureCache_RunGarbageCollector,
    ID_PipelineCache_GetGraphicsPipeline,
    ID_PipelineCache_GetComputePipeline,
    ID_PipelineCache_RefreshGraphicsKey,
    ID_PipelineCache_RefreshGraphicsStages,
    ID_PipelineCache_RefreshComputeKey,
    ID_Scheduler_BeginRendering,
    ID_Scheduler_EndRendering,
    ID_Scheduler_Flush,
    ID_Scheduler_Finish,
    ID_Scheduler_SubmitExecution,
    ID_Scheduler_VulkanQueueSubmit,
    ID_Scheduler_PopPendingOperationsCached,
    ID_Scheduler_AllocateWorkerCommandBuffers,
    ID_MasterSemaphore_Refresh,
    ID_MasterSemaphore_Wait,
    ID_GP_GetParams,
    ID_GP_BuildRuntimeInfo,
    ID_GP_RefreshFlatBuf,
    ID_GP_StageSpec,
    ID_GP_FindPerm,
    ID_GP_CopyFetch,
    ID_Draw_UpdateDynState,
    ID_Draw_PipeBindRes,
    ID_Draw_VkCmdDraw,
    ID_BindRes_PushConst,
    ID_BindRes_PushDesc,
    ID_Ue3Bp_CbMapCopy,
    ID_Ue3Bp_VbIbObtain,
    ID_Ue3Bp_DescPush,
    ID_Ue3Bp_BindDraw,
    ID_Ue3Bp_Recover,
    kNumScopes
};

inline constexpr const char* kScopeNames[] = {
    "Liverpool::ProcessCommands",
    "Liverpool::ProcessGfxStep",
    "Liverpool::ProcessComputeStep",
    "Liverpool::ProcessCeStep",
    "Rasterizer::Draw",
    "Rasterizer::DrawIndirect",
    "Rasterizer::DispatchDirect",
    "Rasterizer::DispatchIndirect",
    "Rasterizer::FilterDraw",
    "Rasterizer::PrepareRenderState",
    "Rasterizer::EliminateFastClear",
    "Rasterizer::Resolve",
    "Rasterizer::DepthStencilCopy",
    "Rasterizer::BindResources",
    "Rasterizer::BindBuffers",
    "Rasterizer::BindTextures",
    "Rasterizer::BeginRendering",
    "Rasterizer::OnSubmit",
    "Rasterizer::Flush",
    "BufferCache::BindVertexBuffers",
    "BufferCache::BindIndexBuffer",
    "BufferCache::ObtainBuffer",
    "BufferCache::ObtainBufferForImage",
    "BufferCache::SynchronizeBuffer",
    "BufferCache::SynchronizeBuffersInRange",
    "BufferCache::DownloadBufferMemory",
    "BufferCache::InvalidateMemory",
    "BufferCache::ReadMemory",
    "BufferCache::RunGarbageCollector",
    "TextureCache::FindImage",
    "TextureCache::FindTexture",
    "TextureCache::FindRenderTarget",
    "TextureCache::FindDepthTarget",
    "TextureCache::RefreshImage",
    "TextureCache::InvalidateMemory",
    "TextureCache::RunGarbageCollector",
    "PipelineCache::GetGraphicsPipeline",
    "PipelineCache::GetComputePipeline",
    "PipelineCache::RefreshGraphicsKey",
    "PipelineCache::RefreshGraphicsStages",
    "PipelineCache::RefreshComputeKey",
    "Scheduler::BeginRendering",
    "Scheduler::EndRendering",
    "Scheduler::Flush",
    "Scheduler::Finish",
    "Scheduler::SubmitExecution",
    "Scheduler::VulkanQueueSubmit",
    "Scheduler::PopPendingOperationsCached",
    "Scheduler::AllocateWorkerCommandBuffers",
    "MasterSemaphore::Refresh",
    "MasterSemaphore::Wait",
    "GP_GetParams",
    "GP_BuildRuntimeInfo",
    "GP_RefreshFlatBuf",
    "GP_StageSpec",
    "GP_FindPerm",
    "GP_CopyFetch",
    "Draw_UpdateDynState",
    "Draw_PipeBindRes",
    "Draw_VkCmdDraw",
    "BindRes_PushConst",
    "BindRes_PushDesc",
    "Ue3Bp_CbMapCopy",
    "Ue3Bp_VbIbObtain",
    "Ue3Bp_DescPush",
    "Ue3Bp_BindDraw",
    "Ue3Bp_Recover",
};

static_assert(sizeof(kScopeNames) / sizeof(kScopeNames[0]) == kNumScopes,
              "kScopeNames mismatch");

inline constexpr uint32_t kMaxScopes = 80;
inline constexpr uint32_t kMaxDepth = 64;
static_assert(kNumScopes <= kMaxScopes, "Too many CP profiler scopes");

struct Entry {
    uint64_t total_ticks = 0;
    uint64_t self_ticks = 0;
    uint64_t calls = 0;
    uint64_t max_ticks = 0;
};

struct Frame {
    uint64_t start_ticks = 0;
    uint64_t child_ticks = 0;
    uint16_t id = 0;
    uint16_t reserved[3]{};
};

struct State {
    std::atomic<uint8_t> enabled{0};
    std::atomic<uint8_t> finalized{0};
    std::atomic<uint8_t> cp_thread_bound{0};
    uint8_t reserved = 0;
    uint32_t stack_depth = 0;
    uint64_t draws = 0;
    uint64_t dispatches = 0;
    uint64_t submits = 0;
    uint64_t overflow_count = 0;
    uint64_t unmatched_count = 0;
    uint64_t start_wall_ticks = 0;
    uint64_t end_wall_ticks = 0;
    std::atomic<uint64_t> reset_req_seq{0};
    std::atomic<uint64_t> reset_ack_seq{0};
    std::atomic<uint64_t> reset_wall_ticks{0};
    Entry entries[kMaxScopes]{};
    Frame stack[kMaxDepth]{};
};

static_assert(sizeof(State) <= 64 * 1024, "CP profiler static table exceeds 64 KiB");

#if !defined(__SWITCH__) && !defined(T8_CP_PROF_EXTERN_STATE)
inline State g_state{};
#elif defined(T8_CP_PROF_DEFINE_STATE)
State g_state{};
#else
extern State g_state;
#endif

inline thread_local bool tls_is_cp_thread = false;

inline uint64_t ReadTicks() noexcept {
#ifdef __SWITCH__
    return armGetSystemTick();
#else
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch())
            .count());
#endif
}

inline uint64_t TicksToNs(uint64_t ticks) noexcept {
#ifdef __SWITCH__
    return armTicksToNs(ticks);
#else
    return ticks;
#endif
}

inline void SetEnabled(bool on) noexcept {
    g_state.enabled.store(on ? 1 : 0, std::memory_order_release);
}

inline bool IsEnabled() noexcept {
    return g_state.enabled.load(std::memory_order_relaxed) != 0;
}

inline void BindCpThread() noexcept {
    tls_is_cp_thread = true;
    g_state.cp_thread_bound.store(1, std::memory_order_relaxed);
    if (g_state.start_wall_ticks == 0) {
        g_state.start_wall_ticks = ReadTicks();
    }
}

inline void ResetStorageNow(uint64_t start_ticks) noexcept {
    g_state.finalized.store(0, std::memory_order_relaxed);
    g_state.stack_depth = 0;
    g_state.draws = 0;
    g_state.dispatches = 0;
    g_state.submits = 0;
    g_state.overflow_count = 0;
    g_state.unmatched_count = 0;
    g_state.start_wall_ticks = start_ticks;
    g_state.end_wall_ticks = 0;
    for (auto& e : g_state.entries) { e = Entry{}; }
    for (auto& f : g_state.stack) { f = Frame{}; }
}

inline void DrainPendingReset() noexcept {
    const uint64_t req = g_state.reset_req_seq.load(std::memory_order_acquire);
    if (req != g_state.reset_ack_seq.load(std::memory_order_relaxed)) {
        const uint64_t start_t =
            g_state.cp_thread_bound.load(std::memory_order_relaxed) ? ReadTicks() : 0;
        ResetStorageNow(start_t);
        g_state.reset_ack_seq.store(req, std::memory_order_release);
    }
}

inline void RequestReset() noexcept {
    g_state.reset_wall_ticks.store(ReadTicks(), std::memory_order_relaxed);
    g_state.reset_req_seq.fetch_add(1, std::memory_order_release);
}

inline void Reset() noexcept {
    if (!g_state.cp_thread_bound.load(std::memory_order_acquire) ||
        (tls_is_cp_thread && g_state.stack_depth == 0)) {
        const uint64_t req = g_state.reset_req_seq.fetch_add(1, std::memory_order_acq_rel) + 1;
        const uint64_t start_t =
            g_state.cp_thread_bound.load(std::memory_order_relaxed) ? ReadTicks() : 0;
        ResetStorageNow(start_t);
        g_state.reset_ack_seq.store(req, std::memory_order_release);
        return;
    }
    RequestReset();
}

inline void RecordDraw() noexcept {
    if (g_state.enabled.load(std::memory_order_relaxed) && tls_is_cp_thread) {
        if (g_state.stack_depth == 0) {
            DrainPendingReset();
        }
        ++g_state.draws;
    }
}

inline void RecordDispatch() noexcept {
    if (g_state.enabled.load(std::memory_order_relaxed) && tls_is_cp_thread) {
        if (g_state.stack_depth == 0) {
            DrainPendingReset();
        }
        ++g_state.dispatches;
    }
}

inline void RecordSubmit() noexcept {
    if (g_state.enabled.load(std::memory_order_relaxed) && tls_is_cp_thread) {
        if (g_state.stack_depth == 0) {
            DrainPendingReset();
        }
        ++g_state.submits;
    }
}

class Scope {
public:
    explicit Scope(ScopeId id) noexcept {
        if (!g_state.enabled.load(std::memory_order_relaxed) || !tls_is_cp_thread) {
            return;
        }
        if (g_state.stack_depth == 0) {
            DrainPendingReset();
        }
        const uint32_t d = g_state.stack_depth;
        if (d >= kMaxDepth) {
            ++g_state.overflow_count;
            return;
        }
        depth_ = static_cast<int32_t>(d);
        Frame& f = g_state.stack[d];
        f.id = static_cast<uint16_t>(id);
        f.child_ticks = 0;
        f.start_ticks = ReadTicks();
        g_state.stack_depth = d + 1;
    }

    ~Scope() noexcept {
        if (depth_ < 0) {
            return;
        }
        const uint64_t end_ticks = ReadTicks();
        const uint32_t cur = g_state.stack_depth;
        const uint32_t expected = static_cast<uint32_t>(depth_);
        if (cur == 0 || expected >= cur) {
            ++g_state.unmatched_count;
            return;
        }
        if (expected + 1 != cur) {
            ++g_state.unmatched_count;
        }
        const Frame& f = g_state.stack[expected];
        const uint64_t elapsed = (end_ticks >= f.start_ticks) ? (end_ticks - f.start_ticks) : 0;
        const uint64_t child = (f.child_ticks <= elapsed) ? f.child_ticks : elapsed;
        const uint64_t self = elapsed - child;
        if (f.id < kNumScopes) {
            Entry& e = g_state.entries[f.id];
            e.total_ticks += elapsed;
            e.self_ticks += self;
            e.calls += 1;
            if (elapsed > e.max_ticks) {
                e.max_ticks = elapsed;
            }
        }
        if (expected > 0) {
            g_state.stack[expected - 1].child_ticks += elapsed;
        }
        g_state.stack_depth = expected;
        if (expected == 0) {
            DrainPendingReset();
        }
    }

    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

private:
    int32_t depth_ = -1;
};

struct Snapshot {
    bool enabled = false;
    bool cp_bound = false;
    uint64_t draws = 0;
    uint64_t dispatches = 0;
    uint64_t submits = 0;
    uint64_t overflow = 0;
    uint64_t unmatched = 0;
    uint64_t wall_ns = 0;
    uint64_t total_self_ns = 0;
    uint32_t non_zero_count = 0;
    uint16_t order[kNumScopes]{};
    uint64_t self_ns[kNumScopes]{};
    uint64_t total_ns[kNumScopes]{};
    uint64_t max_ns[kNumScopes]{};
    uint64_t calls[kNumScopes]{};
};

inline Snapshot CaptureSnapshot(bool disable_after = true) noexcept {
    Snapshot snap{};
    const uint8_t was = disable_after
                            ? g_state.enabled.exchange(0, std::memory_order_acq_rel)
                            : g_state.enabled.load(std::memory_order_acquire);
    std::atomic_thread_fence(std::memory_order_acquire);
    snap.enabled = (was != 0);
    snap.cp_bound = (g_state.cp_thread_bound.load(std::memory_order_relaxed) != 0);
    const uint64_t end_t = ReadTicks();
    if (g_state.reset_req_seq.load(std::memory_order_acquire) !=
        g_state.reset_ack_seq.load(std::memory_order_relaxed)) {
        const uint64_t reset_t = g_state.reset_wall_ticks.load(std::memory_order_relaxed);
        if (reset_t && end_t >= reset_t) {
            snap.wall_ns = TicksToNs(end_t - reset_t);
        }
        for (uint16_t i = 0; i < kNumScopes; ++i) {
            snap.order[i] = i;
        }
        return snap;
    }
    snap.draws = g_state.draws;
    snap.dispatches = g_state.dispatches;
    snap.submits = g_state.submits;
    snap.overflow = g_state.overflow_count;
    snap.unmatched = g_state.unmatched_count;
    if (g_state.start_wall_ticks && end_t >= g_state.start_wall_ticks) {
        snap.wall_ns = TicksToNs(end_t - g_state.start_wall_ticks);
    }

    uint16_t count = 0;
    for (uint16_t i = 0; i < kNumScopes; ++i) {
        snap.self_ns[i] = TicksToNs(g_state.entries[i].self_ticks);
        snap.total_ns[i] = TicksToNs(g_state.entries[i].total_ticks);
        snap.max_ns[i] = TicksToNs(g_state.entries[i].max_ticks);
        snap.calls[i] = g_state.entries[i].calls;
        snap.total_self_ns += snap.self_ns[i];
        snap.order[i] = i;
        if (snap.calls[i] > 0) {
            ++count;
        }
    }
    snap.non_zero_count = count;

    for (uint16_t i = 0; i < kNumScopes; ++i) {
        uint16_t best = i;
        for (uint16_t j = i + 1; j < kNumScopes; ++j) {
            const uint16_t a = snap.order[j];
            const uint16_t b = snap.order[best];
            const bool better =
                (snap.self_ns[a] > snap.self_ns[b]) ||
                (snap.self_ns[a] == snap.self_ns[b] && snap.total_ns[a] > snap.total_ns[b]) ||
                (snap.self_ns[a] == snap.self_ns[b] && snap.total_ns[a] == snap.total_ns[b] &&
                 snap.calls[a] > snap.calls[b]);
            if (better) {
                best = j;
            }
        }
        if (best != i) {
            const uint16_t tmp = snap.order[i];
            snap.order[i] = snap.order[best];
            snap.order[best] = tmp;
        }
    }
    return snap;
}

inline bool AppendFmt(char* out, size_t cap, size_t& pos, int n) noexcept {
    (void)out;
    if (n < 0 || pos + static_cast<size_t>(n) >= cap) {
        return false;
    }
    pos += static_cast<size_t>(n);
    return true;
}

inline size_t FormatJson(const Snapshot& s, const char* build, const char* run, char* out,
                         size_t cap) noexcept {
    if (!out || cap == 0) {
        return 0;
    }
    const char* b = (build && *build) ? build : "unknown";
    const char* r = (run && *run) ? run : "unknown";
    const double total_self_us = static_cast<double>(s.total_self_ns) / 1000.0;
    const double total_us_per_draw = s.draws ? (total_self_us / static_cast<double>(s.draws)) : 0.0;

    size_t pos = 0;
    int n = std::snprintf(
        out + pos, cap - pos,
        "{\n"
        "  \"schema\": 1,\n"
        "  \"enabled\": %s,\n"
        "  \"cp_thread_bound\": %s,\n"
        "  \"build\": \"%s\",\n"
        "  \"run\": \"%s\",\n"
        "  \"table_bytes\": %zu,\n"
        "  \"scope_capacity\": %u,\n"
        "  \"depth_capacity\": %u,\n"
        "  \"draws\": %llu,\n"
        "  \"dispatches\": %llu,\n"
        "  \"submits\": %llu,\n"
        "  \"overflow\": %llu,\n"
        "  \"unmatched\": %llu,\n"
        "  \"wall_us\": %.3f,\n"
        "  \"self_sum_us\": %.3f,\n"
        "  \"total_us_per_draw\": %.3f,\n"
        "  \"top20\": [",
        s.enabled ? "true" : "false", s.cp_bound ? "true" : "false", b, r, sizeof(State),
        kMaxScopes, kMaxDepth, static_cast<unsigned long long>(s.draws),
        static_cast<unsigned long long>(s.dispatches),
        static_cast<unsigned long long>(s.submits),
        static_cast<unsigned long long>(s.overflow),
        static_cast<unsigned long long>(s.unmatched),
        static_cast<double>(s.wall_ns) / 1000.0, total_self_us, total_us_per_draw);
    if (!AppendFmt(out, cap, pos, n)) {
        return 0;
    }

    uint32_t emitted = 0;
    for (uint16_t i = 0; i < kNumScopes && emitted < 32; ++i) {
        const uint16_t id = s.order[i];
        if (s.calls[id] == 0) {
            continue;
        }
        const double self_us = static_cast<double>(s.self_ns[id]) / 1000.0;
        const double tot_us = static_cast<double>(s.total_ns[id]) / 1000.0;
        const double max_us = static_cast<double>(s.max_ns[id]) / 1000.0;
        const double us_per_call = self_us / static_cast<double>(s.calls[id]);
        const double us_per_draw = s.draws ? (self_us / static_cast<double>(s.draws)) : 0.0;
        const double pct =
            s.total_self_ns ? (static_cast<double>(s.self_ns[id]) * 100.0 /
                               static_cast<double>(s.total_self_ns))
                            : 0.0;
        n = std::snprintf(
            out + pos, cap - pos,
            "%s\n"
            "    {\"rank\": %u, \"id\": %u, \"name\": \"%s\", \"self_ns\": %llu, "
            "\"self_us\": %.3f, \"total_ns\": %llu, \"total_us\": %.3f, \"calls\": %llu, "
            "\"us_per_call\": %.3f, \"us_per_draw\": %.3f, \"max_us\": %.3f, \"pct_self\": %.2f}",
            emitted ? "," : "", emitted + 1, id, kScopeNames[id],
            static_cast<unsigned long long>(s.self_ns[id]), self_us,
            static_cast<unsigned long long>(s.total_ns[id]), tot_us,
            static_cast<unsigned long long>(s.calls[id]), us_per_call, us_per_draw, max_us, pct);
        if (!AppendFmt(out, cap, pos, n)) {
            return 0;
        }
        ++emitted;
    }

    n = std::snprintf(out + pos, cap - pos, "%s]\n}\n", emitted ? "\n  " : "");
    if (!AppendFmt(out, cap, pos, n)) {
        return 0;
    }
    return pos;
}

} // namespace T8::CpProf

#define T8_CP_PROF_SCOPE(name) T8::CpProf::Scope _t8_cp_prof_scope_##__LINE__{T8::CpProf::ID_##name}
