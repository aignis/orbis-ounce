#ifdef ME1_CP_UPSTREAM_DIAG
#include <cstdint>

extern "C" bool lift_cp_upstream_diag_active(void);
extern "C" void lift_cp_upstream_diag_add(unsigned id, uint64_t ticks);

namespace {
// IDs match the metric table in lift_session.c.
enum CpUpstreamMetric : unsigned { FetchAssign = 0, FetchNew = 1, FetchCached = 2, FetchPermutation = 3, GetParams = 17 };

uint64_t CpUpstreamTick() {
    uint64_t ticks;
    asm volatile("mrs %0, cntpct_el0" : "=r"(ticks) :: "memory");
    return ticks;
}

struct CpUpstreamTimer {
    const unsigned id;
    const uint64_t start = lift_cp_upstream_diag_active() ? CpUpstreamTick() : 0;

    ~CpUpstreamTimer() {
        if (start) {
            lift_cp_upstream_diag_add(id, CpUpstreamTick() - start);
        }
    }
};
} // namespace

#define CP_UPSTREAM_MEASURE(id, ...) ([&]() -> decltype(auto) { \
    const CpUpstreamTimer timer{id}; \
    return (__VA_ARGS__); \
}())
#else
#define CP_UPSTREAM_MEASURE(id, ...) (__VA_ARGS__)
#endif

#include "t8_diag_switches.h"
#include "t8_cp_scope_prof.h"
#ifdef __SWITCH__
#include <cstdint>
extern "C" void t33_graphics(uint64_t);
extern "C" void t33_compute(uint64_t);
#endif
#ifdef __SWITCH__
// T149_VULKAN_EMERGENCY
#include "lift_session.h"
#endif
#include "video_core/cache_storage.h"
#include "t8_cache_io.h"
#include "t8_build_cache.h"
#include "t521_vkpc_save.h"
#include "t3985_slow_frames.h"
#include "t8_shared_pcache.h"
#include <mutex>
#ifdef ME1_F1_SH_GEN_VERIFY
#include <atomic>
#include <cstdint>
#include <cstring>
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#endif
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#endif
#ifdef ME1_ORBIS_RHI_P1B_STAGES_MEMO
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstring>
#include <optional>
#include "shader_recompiler/frontend/fetch_shader.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#endif
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#ifdef __SWITCH__
extern "C" void lift_session_log_line(const char* line);
#endif
#endif
#if defined(T8_LATE_PIPELINES) && T8_LATE_PIPELINES
#include <condition_variable>
#include <deque>
#include <functional>
#include <future>
#include <memory>
#include <thread>
#include <vector>
#include "common/thread.h"
#endif

#ifdef LIFT_PC_SAMPLER
#include <array>
#include <atomic>
#include <cstdint>
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"

namespace Vulkan {
namespace {
std::atomic<std::uint64_t> gen_hit{}, gen_miss{}, gen_miss_same_pipe{};
std::atomic<std::uint64_t> prog_calls{}, prog_same_pgm{}, prog_same_spec{};

struct ProgramSample {
    const PipelineCache* cache{};
    const Shader::Info* info{};
    vk::ShaderModule module{};
    size_t permutation{};
};

void SampleProgram(const PipelineCache* cache, Shader::LogicalStage stage,
                   const Shader::Info* info, vk::ShaderModule module, size_t permutation) {
    static thread_local std::array<ProgramSample, Shader::MaxStageTypes> previous{};
    auto& last = previous[static_cast<size_t>(stage)];
    prog_calls.fetch_add(1, std::memory_order_relaxed);
    if (last.cache == cache && last.info == info) {
        prog_same_pgm.fetch_add(1, std::memory_order_relaxed);
        if (last.permutation == permutation && last.module == module) {
            prog_same_spec.fetch_add(1, std::memory_order_relaxed);
        }
    }
    last = {cache, info, module, permutation};
}
} // namespace

void ReadPipelineRepeatCounters(std::uint64_t (&values)[6]) {
    values[0] = gen_hit.load(std::memory_order_relaxed);
    values[1] = gen_miss.load(std::memory_order_relaxed);
    values[2] = gen_miss_same_pipe.load(std::memory_order_relaxed);
    values[3] = prog_calls.load(std::memory_order_relaxed);
    values[4] = prog_same_pgm.load(std::memory_order_relaxed);
    values[5] = prog_same_spec.load(std::memory_order_relaxed);
}
} // namespace Vulkan
#endif

namespace Vulkan {
namespace {
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
constexpr size_t GpPermSlotCount = 2048;
constexpr size_t GpPermMaxFlatWords = 128;

struct GpPermEntry {
    const void* program{};
    Shader::LogicalStage logical_stage{};
    Shader::RuntimeInfo runtime{};
    Shader::Backend::Bindings input{};
    Shader::Backend::Bindings output{};
    VAddr program_base{};
    size_t index{};
    size_t flat_size{};
    std::array<u32, GpPermMaxFlatWords> flat{};

    bool Matches(const void* pgm, Shader::LogicalStage stage,
                 const Shader::RuntimeInfo& current_runtime,
                 const Shader::Backend::Bindings& binding, VAddr base,
                 std::span<const u32> words) const {
        return program == pgm && logical_stage == stage &&
               runtime.stage == current_runtime.stage && input == binding &&
               program_base == base && flat_size == words.size() &&
               (words.empty() || std::memcmp(flat.data(), words.data(), words.size_bytes()) == 0) &&
               runtime == current_runtime;
    }
};

struct GpPermStats {
    std::atomic<u64> hits{};
    std::atomic<u64> misses{};
    std::atomic<u64> excluded{};
    std::atomic<u64> mismatch{};
    std::atomic<bool> emitted{};
};

// One PipelineCache owns the table at a time. Its GetProgram runs on the CP.
std::atomic<const PipelineCache*> gp_perm_owner{};
std::array<GpPermEntry, GpPermSlotCount> gp_perm_table{};
GpPermStats gp_perm_stats{};

void CountGpPerm(std::atomic<u64>& counter) {
    // The CP is the sole writer. The session closer can read concurrently.
    counter.store(counter.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);
}

bool FormatGpPermSummary(char* line, size_t capacity) {
    if (!gp_perm_owner.load(std::memory_order_acquire) ||
        gp_perm_stats.emitted.exchange(true, std::memory_order_relaxed)) {
        return false;
    }
    const auto read = [](const std::atomic<u64>& counter) {
        return static_cast<unsigned long long>(counter.load(std::memory_order_relaxed));
    };
    const int length = std::snprintf(
        line, capacity, "GP_PERM_CACHE hits=%llu misses=%llu excluded=%llu mismatch=%llu",
        read(gp_perm_stats.hits), read(gp_perm_stats.misses), read(gp_perm_stats.excluded),
        read(gp_perm_stats.mismatch));
    return length > 0 && static_cast<size_t>(length) < capacity;
}

void AcquireGpPermCache(const PipelineCache* owner) {
    const PipelineCache* expected = nullptr;
    if (gp_perm_owner.compare_exchange_strong(expected, owner)) {
        gp_perm_stats.emitted.store(false, std::memory_order_relaxed);
    }
}

void ReleaseGpPermCache(const PipelineCache* owner) {
    if (gp_perm_owner.load(std::memory_order_relaxed) != owner) {
        return;
    }
    char line[160];
    if (FormatGpPermSummary(line, sizeof(line))) {
#ifdef __SWITCH__
        lift_session_log_line(line);
#else
        std::puts(line);
#endif
    }
    gp_perm_stats.hits.store(0, std::memory_order_relaxed);
    gp_perm_stats.misses.store(0, std::memory_order_relaxed);
    gp_perm_stats.excluded.store(0, std::memory_order_relaxed);
    gp_perm_stats.mismatch.store(0, std::memory_order_relaxed);
    for (auto& entry : gp_perm_table) {
        entry.program = nullptr;
    }
    gp_perm_owner.store(nullptr, std::memory_order_release);
}

GpPermEntry* GpPermSlot(const PipelineCache* owner, const void* program,
                       Shader::Stage stage, const Shader::Info& info,
                       std::span<const u32> flat) {
    if (gp_perm_owner.load(std::memory_order_relaxed) != owner) {
        return nullptr;
    }
    // Fetch and tessellation can read guest memory outside FlatUserData.
    // Geometry runtime info can also refer to the VS copy shader.
    if (info.has_fetch_shader || info.l_stage == Shader::LogicalStage::TessellationControl ||
        info.l_stage == Shader::LogicalStage::TessellationEval ||
        stage == Shader::Stage::Local || stage == Shader::Stage::Hull ||
        stage == Shader::Stage::Geometry || flat.size() > GpPermMaxFlatWords) {
        CountGpPerm(gp_perm_stats.excluded);
        return nullptr;
    }
    const auto address = reinterpret_cast<std::uintptr_t>(program);
    return &gp_perm_table[((address >> 4) ^ (address >> 16)) & (GpPermSlotCount - 1)];
}
#endif

#ifdef ME1_F1_SH_GEN_VERIFY
extern "C" std::uint64_t t8_f1_sh_gen_verify_skipped_bumps() noexcept __attribute__((weak));

namespace {
struct F1ShGenVerifyState {
    const Vulkan::PipelineCache* prev_owner = nullptr;
    u64 prev_skipped_bumps = 0;
    Vulkan::GraphicsPipelineKey prev_key{};
    std::atomic<u64> draws{0};
    std::atomic<u64> would_skip{0};
    std::atomic<u64> mismatches{0};
    std::atomic<u64> shader_mismatches{0};
    std::atomic<u64> state_mismatches{0};
    std::atomic<u64> fail_mismatches{0};
};

F1ShGenVerifyState g_f1_sh_gen_verify{};

void F1ShGenVerifyCountHit() noexcept {
    g_f1_sh_gen_verify.draws.fetch_add(1, std::memory_order_relaxed);
}

bool F1ShGenVerifyCheckWouldSkip(const Vulkan::PipelineCache* owner, bool cached_valid,
                                 u64 cached_regs_gen, u64 cached_rp_gen, u64 cached_epoch,
                                 u64 regs_gen, u64 rp_gen, u64 epoch,
                                 Vulkan::GraphicsPipelineKey& out_prev_key) noexcept {
    g_f1_sh_gen_verify.draws.fetch_add(1, std::memory_order_relaxed);
    if (!t8_f1_sh_gen_verify_skipped_bumps) {
        return false;
    }
    const u64 cur_skipped = t8_f1_sh_gen_verify_skipped_bumps();
    const bool would_skip = cached_valid && cached_rp_gen == rp_gen && cached_epoch == epoch &&
                            g_f1_sh_gen_verify.prev_owner == owner &&
                            regs_gen > cached_regs_gen &&
                            (regs_gen - cached_regs_gen) ==
                                (cur_skipped - g_f1_sh_gen_verify.prev_skipped_bumps);
    if (would_skip) {
        g_f1_sh_gen_verify.would_skip.fetch_add(1, std::memory_order_relaxed);
        out_prev_key = g_f1_sh_gen_verify.prev_key;
    }
    return would_skip;
}

void F1ShGenVerifyAfterRefresh(bool would_skip, bool refresh_ok,
                                const Vulkan::GraphicsPipelineKey& prev_key,
                                const Vulkan::GraphicsPipelineKey& cur_key) noexcept {
    if (!would_skip) {
        return;
    }
    if (!refresh_ok) {
        g_f1_sh_gen_verify.mismatches.fetch_add(1, std::memory_order_relaxed);
        g_f1_sh_gen_verify.fail_mismatches.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    if (!(cur_key == prev_key)) {
        g_f1_sh_gen_verify.mismatches.fetch_add(1, std::memory_order_relaxed);
        if (cur_key.stage_hashes != prev_key.stage_hashes) {
            g_f1_sh_gen_verify.shader_mismatches.fetch_add(1, std::memory_order_relaxed);
        }
        constexpr size_t kStageHashesSize = sizeof(cur_key.stage_hashes);
        if (std::memcmp(reinterpret_cast<const char*>(&cur_key) + kStageHashesSize,
                        reinterpret_cast<const char*>(&prev_key) + kStageHashesSize,
                        sizeof(Vulkan::GraphicsPipelineKey) - kStageHashesSize) != 0) {
            g_f1_sh_gen_verify.state_mismatches.fetch_add(1, std::memory_order_relaxed);
        }
    }
}

void F1ShGenVerifyCommitCached(const Vulkan::PipelineCache* owner,
                               const Vulkan::GraphicsPipelineKey& key) noexcept {
    g_f1_sh_gen_verify.prev_owner = owner;
    g_f1_sh_gen_verify.prev_skipped_bumps =
        t8_f1_sh_gen_verify_skipped_bumps ? t8_f1_sh_gen_verify_skipped_bumps() : 0;
    g_f1_sh_gen_verify.prev_key = key;
}
} // namespace

extern "C" void t8_f1_sh_gen_verify_take(std::uint64_t* draws, std::uint64_t* would_skip,
                                         std::uint64_t* mismatches, std::uint64_t* shader_mm,
                                         std::uint64_t* state_mm,
                                         std::uint64_t* fail_mm) noexcept {
    *draws = g_f1_sh_gen_verify.draws.exchange(0, std::memory_order_relaxed);
    *would_skip = g_f1_sh_gen_verify.would_skip.exchange(0, std::memory_order_relaxed);
    *mismatches = g_f1_sh_gen_verify.mismatches.exchange(0, std::memory_order_relaxed);
    *shader_mm = g_f1_sh_gen_verify.shader_mismatches.exchange(0, std::memory_order_relaxed);
    *state_mm = g_f1_sh_gen_verify.state_mismatches.exchange(0, std::memory_order_relaxed);
    *fail_mm = g_f1_sh_gen_verify.fail_mismatches.exchange(0, std::memory_order_relaxed);
}
#endif

#ifdef ME1_ORBIS_RHI_P1B_MEASURE
namespace {
struct P1bStagesKey128 {
    std::uint64_t lo{};
    std::uint64_t hi{};
    bool operator==(const P1bStagesKey128&) const = default;
};

struct P1bStagesHash128 {
    std::uint64_t lo{0xcbf29ce484222325ull};
    std::uint64_t hi{0x9e3779b97f4a7c15ull};

    void MixU64(std::uint64_t v) noexcept {
        lo ^= v;
        lo *= 0x100000001b3ull;
        hi ^= v + 0x9e3779b97f4a7c15ull;
        hi *= 0xbf58476d1ce4e5b9ull;
    }

    void MixU32(std::uint32_t v) noexcept {
        MixU64(static_cast<std::uint64_t>(v));
    }

    void MixBytes(const void* data, std::size_t size) noexcept {
        const auto* p = static_cast<const std::uint8_t*>(data);
        while (size >= sizeof(std::uint64_t)) {
            std::uint64_t w{};
            std::memcpy(&w, p, sizeof(w));
            MixU64(w);
            p += sizeof(w);
            size -= sizeof(w);
        }
        if (size > 0) {
            std::uint64_t tail{};
            std::memcpy(&tail, p, size);
            MixU64(tail);
        }
    }

    [[nodiscard]] P1bStagesKey128 Finish() const noexcept {
        return {lo ^ (lo >> 33), hi ^ (hi >> 29)};
    }
};

struct P1bStagesCache64 {
    enum class Result : std::uint8_t { Miss, Hit1, Hit64, EpochMiss };
    struct Entry {
        P1bStagesKey128 key{};
        std::uint64_t epoch{};
        std::uint64_t seq{};
        bool valid{false};
    };

    std::array<Entry, 64> entries{};
    std::uint64_t seq_counter{0};
    std::size_t last_idx{0};
    bool last_eligible{false};

    void ResetHit1() noexcept {
        last_eligible = false;
    }

    Result Lookup(const P1bStagesKey128& key, std::uint64_t epoch) noexcept {
        if (last_eligible && entries[last_idx].valid && entries[last_idx].key == key) {
            entries[last_idx].seq = ++seq_counter;
            if (entries[last_idx].epoch == epoch) {
                return Result::Hit1;
            }
            entries[last_idx].epoch = epoch;
            return Result::EpochMiss;
        }

        std::size_t lru_idx = 0;
        std::uint64_t lru_seq = entries[0].seq;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (!entries[i].valid) {
                lru_idx = i;
                break;
            }
            if (entries[i].key == key) {
                entries[i].seq = ++seq_counter;
                last_idx = i;
                last_eligible = true;
                if (entries[i].epoch == epoch) {
                    return Result::Hit64;
                }
                entries[i].epoch = epoch;
                return Result::EpochMiss;
            }
            if (entries[i].seq < lru_seq) {
                lru_seq = entries[i].seq;
                lru_idx = i;
            }
        }

        entries[lru_idx] = Entry{key, epoch, ++seq_counter, true};
        last_idx = lru_idx;
        last_eligible = true;
        return Result::Miss;
    }
};

struct P1bStagesStats {
    std::atomic<std::uint64_t> calls{0};
    std::atomic<std::uint64_t> eligible{0};
    std::atomic<std::uint64_t> hit1{0};
    std::atomic<std::uint64_t> hit64{0};
    std::atomic<std::uint64_t> epoch_miss{0};
    std::atomic<std::uint64_t> ticks_total{0};
    std::atomic<std::uint64_t> ticks_hit64{0};
    std::atomic<std::uint64_t> ticks_key{0};
};

P1bStagesStats g_p1b_stages_stats{};
P1bStagesCache64 g_p1b_stages_cache{};

template <typename RegsT, typename KeyT, typename InfosT, typename FetchT>
void P1bMeasureRefreshGraphicsStages(const RegsT& regs, const KeyT& key, const InfosT& infos,
                                     const FetchT& fetch_shader, std::uint64_t pgm_epoch,
                                     std::uint64_t ticks_body, bool stage_ok) noexcept {
    g_p1b_stages_stats.calls.fetch_add(1, std::memory_order_relaxed);
    g_p1b_stages_stats.ticks_total.fetch_add(ticks_body, std::memory_order_relaxed);

    constexpr auto vs_stage = static_cast<std::uint32_t>(Shader::Stage::Vertex);
    constexpr auto fs_stage = static_cast<std::uint32_t>(Shader::Stage::Fragment);
    constexpr auto vs_logic = static_cast<std::uint32_t>(Shader::LogicalStage::Vertex);
    constexpr auto fs_logic = static_cast<std::uint32_t>(Shader::LogicalStage::Fragment);

    const auto* vs_pgm = regs.ProgramForStage(vs_stage);
    const auto* fs_pgm = regs.ProgramForStage(fs_stage);
    const auto* vs_info = infos[vs_logic];
    const auto* fs_info = infos[fs_logic];
    const bool eligible =
        stage_ok && (regs.stage_enable.raw == AmdGpu::ShaderStageEnable::VgtStages::Vs) &&
        regs.stage_enable.IsStageEnabled(vs_stage) && regs.stage_enable.IsStageEnabled(fs_stage) &&
        vs_pgm && vs_pgm->address != 0 && fs_pgm && fs_pgm->address != 0 && vs_info && fs_info;
    if (!eligible) {
        g_p1b_stages_cache.ResetHit1();
        return;
    }

    g_p1b_stages_stats.eligible.fetch_add(1, std::memory_order_relaxed);

    const std::uint64_t tk0 = T8::CpProf::ReadTicks();
    P1bStagesHash128 h;
    h.MixU32(static_cast<std::uint32_t>(regs.stage_enable.raw));
    h.MixU64(vs_pgm->address);
    h.MixU64(fs_pgm->address);
    h.MixU64(vs_info->pgm_hash);
    h.MixU64(fs_info->pgm_hash);
    h.MixBytes(key.stage_hashes.data(), sizeof(key.stage_hashes));
    if (fetch_shader.has_value()) {
        h.MixU32(static_cast<std::uint32_t>(fetch_shader->attributes.size()));
        for (const auto& attr : fetch_shader->attributes) {
            const auto sharp = attr.GetSharp(*vs_info);
            const auto step_rate = attr.GetStepRate();
            const auto num_class = AmdGpu::GetNumberClass(sharp.GetNumberFmt());
            const auto dst_select = sharp.DstSelect();
            h.MixU32(static_cast<std::uint32_t>(step_rate));
            h.MixU32(static_cast<std::uint32_t>(num_class));
            h.MixBytes(&dst_select, sizeof(dst_select));
        }
    }
    h.MixU32(key.mrt_mask);
    h.MixU32(static_cast<std::uint32_t>(key.num_color_attachments));
    h.MixBytes(&key.cb_shader_mask, sizeof(key.cb_shader_mask));
    h.MixU32(static_cast<std::uint32_t>(key.z_format));
    h.MixU32(static_cast<std::uint32_t>(key.stencil_format));
    h.MixU32(static_cast<std::uint32_t>(key.depth_samples) |
             (static_cast<std::uint32_t>(key.num_samples) << 8));
    h.MixBytes(key.color_buffers.data(), sizeof(key.color_buffers));

    const auto res = g_p1b_stages_cache.Lookup(h.Finish(), pgm_epoch);
    const std::uint64_t tk1 = T8::CpProf::ReadTicks();
    g_p1b_stages_stats.ticks_key.fetch_add(tk1 - tk0, std::memory_order_relaxed);

    switch (res) {
    case P1bStagesCache64::Result::Hit1:
        g_p1b_stages_stats.hit1.fetch_add(1, std::memory_order_relaxed);
        [[fallthrough]];
    case P1bStagesCache64::Result::Hit64:
        g_p1b_stages_stats.hit64.fetch_add(1, std::memory_order_relaxed);
        g_p1b_stages_stats.ticks_hit64.fetch_add(ticks_body, std::memory_order_relaxed);
        break;
    case P1bStagesCache64::Result::EpochMiss:
        g_p1b_stages_stats.epoch_miss.fetch_add(1, std::memory_order_relaxed);
        break;
    case P1bStagesCache64::Result::Miss:
        break;
    }
}

template <typename RegsT, typename KeyT, typename InfosT, typename FetchT, typename EpochT>
struct P1bStagesScope {
    const RegsT& regs;
    const KeyT& key;
    const InfosT& infos;
    const FetchT& fetch_shader;
    const EpochT& pgm_epoch;
    std::uint64_t t0;
    bool ok{false};

    P1bStagesScope(const RegsT& r, const KeyT& k, const InfosT& i, const FetchT& f,
                   const EpochT& e) noexcept
        : regs{r}, key{k}, infos{i}, fetch_shader{f}, pgm_epoch{e}, t0{T8::CpProf::ReadTicks()} {}

    ~P1bStagesScope() noexcept {
        const std::uint64_t t1 = T8::CpProf::ReadTicks();
        P1bMeasureRefreshGraphicsStages(regs, key, infos, fetch_shader,
                                        pgm_epoch.load(std::memory_order_acquire), t1 - t0, ok);
    }
};
} // namespace

extern "C" void orbis_rhi_p1b_take_stages(std::uint64_t* calls, std::uint64_t* eligible,
                                          std::uint64_t* hit1, std::uint64_t* hit64,
                                          std::uint64_t* epoch_miss, std::uint64_t* ns_total,
                                          std::uint64_t* ns_hit64,
                                          std::uint64_t* ns_key) noexcept {
    *calls = g_p1b_stages_stats.calls.exchange(0, std::memory_order_relaxed);
    *eligible = g_p1b_stages_stats.eligible.exchange(0, std::memory_order_relaxed);
    *hit1 = g_p1b_stages_stats.hit1.exchange(0, std::memory_order_relaxed);
    *hit64 = g_p1b_stages_stats.hit64.exchange(0, std::memory_order_relaxed);
    *epoch_miss = g_p1b_stages_stats.epoch_miss.exchange(0, std::memory_order_relaxed);
    *ns_total = T8::CpProf::TicksToNs(
        g_p1b_stages_stats.ticks_total.exchange(0, std::memory_order_relaxed));
    *ns_hit64 = T8::CpProf::TicksToNs(
        g_p1b_stages_stats.ticks_hit64.exchange(0, std::memory_order_relaxed));
    *ns_key = T8::CpProf::TicksToNs(
        g_p1b_stages_stats.ticks_key.exchange(0, std::memory_order_relaxed));
}
#endif

#ifdef ME1_ORBIS_RHI_P1B_STAGES_MEMO
namespace {
std::atomic<std::uint64_t> g_p1b_stg_epoch{1};

struct P1bStgHash128 {
    std::uint64_t lo{0xcbf29ce484222325ull};
    std::uint64_t hi{0x9e3779b97f4a7c15ull};

    void MixU64(std::uint64_t v) noexcept {
        lo ^= v;
        lo *= 0x100000001b3ull;
        hi ^= v + 0x9e3779b97f4a7c15ull;
        hi *= 0xbf58476d1ce4e5b9ull;
    }

    void MixU32(std::uint32_t v) noexcept {
        MixU64(static_cast<std::uint64_t>(v));
    }

    void MixBytes(const void* data, std::size_t size) noexcept {
        const auto* p = static_cast<const std::uint8_t*>(data);
        while (size >= sizeof(std::uint64_t)) {
            std::uint64_t w{};
            std::memcpy(&w, p, sizeof(w));
            MixU64(w);
            p += sizeof(w);
            size -= sizeof(w);
        }
        if (size > 0) {
            std::uint64_t tail{};
            std::memcpy(&tail, p, size);
            MixU64(tail);
        }
    }

    [[nodiscard]] bool operator==(const P1bStgHash128&) const = default;
};

using P1bStgPsInputCtrl = decltype(Shader::RuntimeInfo::fs_info.en_flags);

struct P1bStgRegKey {
    std::uint64_t vs_addr{};
    std::uint64_t fs_addr{};
    std::uint32_t vs_settings{};
    std::uint32_t fs_settings{};
    std::uint32_t vs_output_ctrl{};
    std::uint32_t cb_shader_mask{};
    std::uint32_t step_rate_0{};
    std::uint32_t step_rate_1{};
    std::uint32_t cb0_blend_packed{};
    std::uint16_t clipper_bits{};
    std::uint8_t num_interp{};
    std::uint8_t z_export_format{};
    std::uint8_t depth_ctrl_flags{};
    P1bStgPsInputCtrl ps_input_ena{};
    P1bStgPsInputCtrl ps_input_addr{};
    std::array<Shader::PsColorBuffer, Shader::MaxColorBuffers> color_buffers{};
    std::array<std::uint16_t, 32> ps_inputs{};

    [[nodiscard]] bool Equals(const P1bStgRegKey& o) const noexcept {
        if (vs_addr != o.vs_addr || fs_addr != o.fs_addr || vs_settings != o.vs_settings ||
            fs_settings != o.fs_settings || vs_output_ctrl != o.vs_output_ctrl ||
            cb_shader_mask != o.cb_shader_mask || step_rate_0 != o.step_rate_0 ||
            step_rate_1 != o.step_rate_1 || cb0_blend_packed != o.cb0_blend_packed ||
            clipper_bits != o.clipper_bits || num_interp != o.num_interp ||
            z_export_format != o.z_export_format || depth_ctrl_flags != o.depth_ctrl_flags ||
            !(ps_input_ena == o.ps_input_ena) || !(ps_input_addr == o.ps_input_addr) ||
            color_buffers != o.color_buffers) {
            return false;
        }
        for (std::uint8_t i = 0; i < num_interp; ++i) {
            if (ps_inputs[i] != o.ps_inputs[i]) {
                return false;
            }
        }
        return true;
    }
};

template <typename ProgramT>
std::uint32_t P1bStgPackProgramSettings(const ProgramT& pgm) noexcept {
    const auto& s = pgm.settings;
    return static_cast<std::uint32_t>(s.num_user_regs) |
           (static_cast<std::uint32_t>(s.vgpr_comp_cnt) << 5) |
           (static_cast<std::uint32_t>(s.num_vgprs) << 7) |
           (static_cast<std::uint32_t>(s.fp_denorm_mode32) << 13) |
           (static_cast<std::uint32_t>(s.fp_denorm_mode64) << 15) |
           (static_cast<std::uint32_t>(s.fp_round_mode32) << 17) |
           (static_cast<std::uint32_t>(s.fp_round_mode64) << 19);
}

template <typename RegsT, typename ProgramT>
bool P1bStgBuildRegKey(const RegsT& regs, const Vulkan::GraphicsPipelineKey& key,
                       P1bStgRegKey& out, const ProgramT*& out_vs_pgm,
                       const ProgramT*& out_fs_pgm) noexcept {
    constexpr auto vs_stage = static_cast<u32>(Shader::Stage::Vertex);
    constexpr auto fs_stage = static_cast<u32>(Shader::Stage::Fragment);
    if (regs.stage_enable.raw != AmdGpu::ShaderStageEnable::VgtStages::Vs ||
        !regs.stage_enable.IsStageEnabled(vs_stage) ||
        !regs.stage_enable.IsStageEnabled(fs_stage) || regs.num_interp > 32) {
        return false;
    }
    const auto* vs_pgm = regs.ProgramForStage(vs_stage);
    const auto* fs_pgm = regs.ProgramForStage(fs_stage);
    if (!vs_pgm || vs_pgm->address == 0 || !vs_pgm->template Address<u32*>() || !fs_pgm ||
        fs_pgm->address == 0 || !fs_pgm->template Address<u32*>()) {
        return false;
    }
    out_vs_pgm = vs_pgm;
    out_fs_pgm = fs_pgm;

    out.vs_addr = vs_pgm->address;
    out.fs_addr = fs_pgm->address;
    out.vs_settings = P1bStgPackProgramSettings(regs.vs_program);
    out.fs_settings = P1bStgPackProgramSettings(regs.ps_program);

    const auto& vout = regs.vs_output_control;
    out.vs_output_ctrl = static_cast<std::uint32_t>(vout.clip_distance_enable) |
                         (static_cast<std::uint32_t>(vout.cull_distance_enable) << 8) |
                         (static_cast<std::uint32_t>(vout.use_vtx_point_size) << 16) |
                         (static_cast<std::uint32_t>(vout.use_vtx_edge_flag) << 17) |
                         (static_cast<std::uint32_t>(vout.use_vtx_render_target_idx) << 18) |
                         (static_cast<std::uint32_t>(vout.use_vtx_viewport_idx) << 19) |
                         (static_cast<std::uint32_t>(vout.use_vtx_kill_flag) << 20) |
                         (static_cast<std::uint32_t>(vout.vs_out_misc_enable) << 21) |
                         (static_cast<std::uint32_t>(vout.vs_out_ccdist0_enable) << 22) |
                         (static_cast<std::uint32_t>(vout.vs_out_ccdist1_enable) << 23) |
                         (static_cast<std::uint32_t>(vout.vs_out_misc_side_bus_ena) << 24) |
                         (static_cast<std::uint32_t>(vout.use_vtx_gs_cut_flag) << 25);

    std::uint32_t cb_mask = 0;
    for (u32 cb = 0; cb < 8; ++cb) {
        cb_mask |= (regs.color_shader_mask.GetMask(cb) & 0xfu) << (cb * 4);
    }
    out.cb_shader_mask = cb_mask;
    out.step_rate_0 = regs.vgt_instance_step_rate_0;
    out.step_rate_1 = regs.vgt_instance_step_rate_1;

    const auto& cb0 = regs.blend_control[0];
    if (cb0.enable) {
        out.cb0_blend_packed =
            1u | (static_cast<std::uint32_t>(cb0.separate_alpha_blend) << 1) |
            (static_cast<std::uint32_t>(cb0.color_src_factor) << 2) |
            (static_cast<std::uint32_t>(cb0.color_dst_factor) << 7) |
            (static_cast<std::uint32_t>(cb0.alpha_src_factor) << 12) |
            (static_cast<std::uint32_t>(cb0.alpha_dst_factor) << 17);
    } else {
        out.cb0_blend_packed = 0u;
    }

    const bool rect_or_quad = regs.primitive_type == AmdGpu::PrimitiveType::RectList ||
                              regs.primitive_type == AmdGpu::PrimitiveType::QuadList;
    out.clipper_bits =
        static_cast<std::uint16_t>(regs.clipper_control.user_clip_plane_enable) |
        (static_cast<std::uint16_t>(static_cast<u32>(regs.clipper_control.clip_space)) << 6) |
        (static_cast<std::uint16_t>(regs.IsClipDisabled() ? 1u : 0u) << 7) |
        (static_cast<std::uint16_t>(rect_or_quad ? 1u : 0u) << 8);

    out.num_interp = static_cast<std::uint8_t>(regs.num_interp);
    out.z_export_format = static_cast<std::uint8_t>(regs.z_export_format);
    out.depth_ctrl_flags =
        static_cast<std::uint8_t>(regs.depth_shader_control.z_export_enable) |
        (static_cast<std::uint8_t>(regs.depth_shader_control.stencil_op_val_export_enable) << 1) |
        (static_cast<std::uint8_t>(regs.depth_shader_control.stencil_test_val_export_enable) << 2) |
        (static_cast<std::uint8_t>(regs.depth_shader_control.mask_export_enable) << 3) |
        (static_cast<std::uint8_t>(regs.depth_shader_control.coverage_to_mask_enable) << 4);
    out.ps_input_ena = regs.ps_input_ena;
    out.ps_input_addr = regs.ps_input_addr;
    out.color_buffers = key.color_buffers;
    for (u32 i = 0; i < regs.num_interp; ++i) {
        const auto& inp = regs.ps_inputs[i];
        out.ps_inputs[i] = static_cast<std::uint16_t>(inp.input_offset) |
                           (static_cast<std::uint16_t>(inp.use_default) << 8) |
                           (static_cast<std::uint16_t>(inp.flat_shade) << 9) |
                           (static_cast<std::uint16_t>(inp.default_value) << 10);
    }
    return true;
}

template <typename ProgramT>
void P1bStgUpdateInfoPerDraw(const ProgramT& pgm, const Shader::Info* info_ptr) noexcept {
    auto* info = const_cast<Shader::Info*>(info_ptr);
#ifdef __SWITCH__
    info->pgm_base = T8::GuestOffset(pgm.template Address<u32*>());
#else
    info->pgm_base = reinterpret_cast<VAddr>(pgm.template Address<u32*>());
#endif
    info->user_data = pgm.user_data;
    info->RefreshFlatBuf();
}

void P1bStgMixStageSpec(P1bStgHash128& h, const Shader::Info& info) noexcept {
    h.MixU32(static_cast<std::uint32_t>(info.buffers.size()));
    for (const auto& desc : info.buffers) {
        const auto sharp = desc.GetSharp(info);
        if (!sharp) {
            h.MixU32(0u);
            continue;
        }
        std::uint64_t packed = 1ull | (static_cast<std::uint64_t>(sharp.GetStride()) << 1) |
                               (static_cast<std::uint64_t>(sharp.swizzle_enable ? 1u : 0u) << 16);
        if (desc.is_formatted) {
            packed |= (1ull << 17) |
                      (static_cast<std::uint64_t>(static_cast<u32>(sharp.GetDataFmt())) << 18) |
                      (static_cast<std::uint64_t>(static_cast<u32>(sharp.GetNumberFmt())) << 26) |
                      (static_cast<std::uint64_t>(static_cast<u32>(sharp.GetNumberConversion()))
                       << 34);
            const auto dst = sharp.DstSelect();
            h.MixBytes(&dst, sizeof(dst));
        }
        if (sharp.swizzle_enable) {
            packed |= (static_cast<std::uint64_t>(sharp.index_stride) << 40) |
                      (static_cast<std::uint64_t>(sharp.element_size) << 48);
        }
        h.MixU64(packed);
    }

    h.MixU32(static_cast<std::uint32_t>(info.images.size()));
    for (const auto& desc : info.images) {
        const auto sharp = desc.GetSharp(info);
        if (!sharp) {
            h.MixU32(0u);
            continue;
        }
        const auto view_type = sharp.GetViewType(desc.is_array);
        const bool is_integer = AmdGpu::IsInteger(sharp.GetNumberFmt());
        const bool is_cube = sharp.IsCube();
        std::uint64_t packed =
            1ull | (static_cast<std::uint64_t>(static_cast<u32>(view_type)) << 1) |
            (static_cast<std::uint64_t>(is_integer ? 1u : 0u) << 8) |
            (static_cast<std::uint64_t>(is_cube ? 1u : 0u) << 9) |
            (static_cast<std::uint64_t>(static_cast<u32>(sharp.GetNumberConversion())) << 10) |
            (static_cast<std::uint64_t>(desc.NumBindings(info)) << 16);
        if (desc.is_written) {
            packed |= (1ull << 24);
            const auto dst = sharp.DstSelect();
            h.MixBytes(&dst, sizeof(dst));
        } else {
            packed |=
                static_cast<std::uint64_t>(sharp.GetNumberFmt() == AmdGpu::NumberFormat::Srgb ? 1u
                                                                                             : 0u)
                << 25;
        }
        h.MixU64(packed);
    }

    h.MixU32(static_cast<std::uint32_t>(info.fmasks.size()));
    for (const auto& desc : info.fmasks) {
        const auto sharp = desc.GetSharp(info);
        if (!sharp) {
            h.MixU32(0u);
            continue;
        }
        h.MixU64(1ull | (static_cast<std::uint64_t>(sharp.width) << 1) |
                 (static_cast<std::uint64_t>(sharp.height) << 17));
    }

    h.MixU32(static_cast<std::uint32_t>(info.samplers.size()));
    for (const auto& desc : info.samplers) {
        const auto sharp = desc.GetSharp(info);
        if (!sharp) {
            h.MixU32(0u);
            continue;
        }
        h.MixU32(1u | (static_cast<std::uint32_t>(sharp.force_unnormalized) << 1) |
                 (static_cast<std::uint32_t>(sharp.force_degamma) << 2));
    }
}

P1bStgHash128 P1bStgComputeSpecBase(const Shader::Info& fs_info,
                                    const Shader::Info& vs_info) noexcept {
    P1bStgHash128 h{};
    P1bStgMixStageSpec(h, fs_info);
    P1bStgMixStageSpec(h, vs_info);
    return h;
}

P1bStgHash128 P1bStgComputeFetchSpec(const Shader::Gcn::FetchShaderData& fetch,
                                     const Shader::Info& vs_info) noexcept {
    P1bStgHash128 h{};
    h.MixU32(static_cast<std::uint32_t>(fetch.attributes.size()));
    for (const auto& attr : fetch.attributes) {
        const auto sharp = attr.GetSharp(vs_info);
        const auto dst = sharp.DstSelect();
        h.MixU32(static_cast<std::uint32_t>(attr.GetStepRate()));
        h.MixU32(static_cast<std::uint32_t>(sharp.GetDataFmt()) |
                 (static_cast<std::uint32_t>(sharp.GetNumberFmt()) << 8) |
                 (static_cast<std::uint32_t>(AmdGpu::GetNumberClass(sharp.GetNumberFmt())) << 16));
        h.MixBytes(&dst, sizeof(dst));
    }
    return h;
}

template <typename ProgramT>
bool P1bStgReadFetchPtr(const Shader::Info& vs_info, const ProgramT& vs_pgm,
                        std::uint64_t& out_ptr) noexcept {
    if (!vs_info.has_fetch_shader) {
        out_ptr = 0;
        return true;
    }
    const std::size_t base = static_cast<std::size_t>(vs_info.fetch_shader_sgpr_base);
    if (base + 1 >= vs_pgm.user_data.size()) {
        return false;
    }
    std::memcpy(&out_ptr, &vs_pgm.user_data[base], sizeof(out_ptr));
    return true;
}

struct P1bStgEntry {
    const void* owner{nullptr};
    std::uint64_t gfx_epoch{0};
    std::uint64_t stg_epoch{0};
    std::uint64_t seq{0};
    P1bStgRegKey reg_key{};
    std::uint64_t fetch_shader_ptr{0};
    std::array<u32, 16> last_vs_ud{};
    std::array<u32, 16> last_fs_ud{};
    P1bStgHash128 spec_base{};
    P1bStgHash128 fetch_spec{};
    const Shader::Info* vs_info{nullptr};
    const Shader::Info* fs_info{nullptr};
    vk::ShaderModule vs_module{};
    vk::ShaderModule fs_module{};
    std::optional<Shader::Gcn::FetchShaderData> fetch_shader{};
    Shader::RuntimeInfo vs_runtime_info{};
    Shader::RuntimeInfo fs_runtime_info{};
    std::uint64_t vs_stage_hash{0};
    std::uint64_t fs_stage_hash{0};
    std::uint32_t mrt_mask{0};
    std::uint8_t num_color_attachments{0};
    std::uint32_t vertex_buffer_count{0};
    std::array<vk::Format, Vulkan::MaxVertexBufferCount> vertex_buffer_formats{};
    bool valid{false};
};

struct P1bStgCache64 {
    enum class HitKind : std::uint8_t { Miss, Hit1, Hit64 };
    std::array<P1bStgEntry, 64> entries{};
    std::uint64_t seq_counter{0};
    std::size_t last_idx{0};
    bool last_eligible{false};

    void ResetHit1() noexcept {
        last_eligible = false;
    }

    template <typename ProgramT>
    bool TryMatchHit1(const void* owner, std::uint64_t gfx_epoch, std::uint64_t stg_epoch,
                      const P1bStgRegKey& reg_key, const ProgramT& vs_pgm,
                      const ProgramT& fs_pgm) noexcept {
        if (!last_eligible) {
            return false;
        }
        auto& e = entries[last_idx];
        if (!e.valid) {
            return false;
        }
        if (e.owner == owner && (e.gfx_epoch != gfx_epoch || e.stg_epoch != stg_epoch)) {
            e.valid = false;
            last_eligible = false;
            return false;
        }
        if (e.owner != owner || !e.vs_info || !e.fs_info || !e.reg_key.Equals(reg_key)) {
            return false;
        }
        for (u32 m = e.vs_info->ud_mask.mask; m; m &= m - 1) {
            const u32 r = std::countr_zero(m);
            if (r < e.last_vs_ud.size() && vs_pgm.user_data[r] != e.last_vs_ud[r]) {
                return false;
            }
        }
        for (u32 m = e.fs_info->ud_mask.mask; m; m &= m - 1) {
            const u32 r = std::countr_zero(m);
            if (r < e.last_fs_ud.size() && fs_pgm.user_data[r] != e.last_fs_ud[r]) {
                return false;
            }
        }
        return true;
    }

    template <typename ProgramT>
    bool EntryMatches(std::size_t i, const void* owner, std::uint64_t gfx_epoch,
                      std::uint64_t stg_epoch, const P1bStgRegKey& reg_key,
                      const ProgramT& vs_pgm, const ProgramT& fs_pgm, bool& infos_updated,
                      std::uint64_t& cur_fetch_ptr, P1bStgHash128& cur_spec_base,
                      bool& fetch_spec_ready, P1bStgHash128& cur_fetch_spec,
                      bool& out_unusable) noexcept {
        auto& e = entries[i];
        if (!e.valid) {
            return false;
        }
        if (e.owner == owner && (e.gfx_epoch != gfx_epoch || e.stg_epoch != stg_epoch)) {
            e.valid = false;
            return false;
        }
        if (e.owner != owner || !e.vs_info || !e.fs_info || !e.reg_key.Equals(reg_key)) {
            return false;
        }
        if (!infos_updated) {
            P1bStgUpdateInfoPerDraw(vs_pgm, e.vs_info);
            P1bStgUpdateInfoPerDraw(fs_pgm, e.fs_info);
            if (!P1bStgReadFetchPtr(*e.vs_info, vs_pgm, cur_fetch_ptr)) {
                out_unusable = true;
                return false;
            }
            cur_spec_base = P1bStgComputeSpecBase(*e.fs_info, *e.vs_info);
            infos_updated = true;
        }
        if (e.fetch_shader_ptr != cur_fetch_ptr || !(e.spec_base == cur_spec_base)) {
            return false;
        }
        if (e.fetch_shader.has_value()) {
            if (!fetch_spec_ready) {
                cur_fetch_spec = P1bStgComputeFetchSpec(*e.fetch_shader, *e.vs_info);
                fetch_spec_ready = true;
            }
            if (!(e.fetch_spec == cur_fetch_spec)) {
                return false;
            }
        }
        return true;
    }

    template <typename ProgramT>
    HitKind Lookup(const void* owner, std::uint64_t gfx_epoch, std::uint64_t stg_epoch,
                   const P1bStgRegKey& reg_key, const ProgramT& vs_pgm, const ProgramT& fs_pgm,
                   std::size_t& out_idx, std::size_t& out_insert_idx) noexcept {
        if (TryMatchHit1(owner, gfx_epoch, stg_epoch, reg_key, vs_pgm, fs_pgm)) {
            entries[last_idx].seq = ++seq_counter;
            out_idx = last_idx;
            return HitKind::Hit1;
        }

        bool infos_updated = false;
        std::uint64_t cur_fetch_ptr = 0;
        P1bStgHash128 cur_spec_base{};
        bool fetch_spec_ready = false;
        P1bStgHash128 cur_fetch_spec{};
        bool unusable = false;

        std::size_t free_idx = entries.size();
        std::size_t lru_idx = 0;
        std::uint64_t lru_seq = entries[0].seq;
        for (std::size_t i = 0; i < entries.size(); ++i) {
            if (EntryMatches(i, owner, gfx_epoch, stg_epoch, reg_key, vs_pgm, fs_pgm,
                             infos_updated, cur_fetch_ptr, cur_spec_base, fetch_spec_ready,
                             cur_fetch_spec, unusable)) {
                auto& e = entries[i];
                e.last_vs_ud = vs_pgm.user_data;
                e.last_fs_ud = fs_pgm.user_data;
                e.seq = ++seq_counter;
                last_idx = i;
                last_eligible = true;
                out_idx = i;
                return HitKind::Hit64;
            }
            if (unusable) {
                out_insert_idx = entries.size();
                return HitKind::Miss;
            }
            if (!entries[i].valid) {
                if (free_idx == entries.size()) {
                    free_idx = i;
                }
            } else if (entries[i].seq < lru_seq) {
                lru_seq = entries[i].seq;
                lru_idx = i;
            }
        }

        out_insert_idx = (free_idx < entries.size()) ? free_idx : lru_idx;
        return HitKind::Miss;
    }

    void Insert(std::size_t slot, P1bStgEntry&& entry) noexcept {
        entry.seq = ++seq_counter;
        entry.valid = true;
        entries[slot] = std::move(entry);
        last_idx = slot;
        last_eligible = true;
    }
};

P1bStgCache64 g_p1b_stg_cache{};

#ifdef ME1_ORBIS_RHI_P1B_STAGES_VERIFY
struct P1bStgVerifyStats {
    std::atomic<std::uint64_t> calls{0};
    std::atomic<std::uint64_t> eligible{0};
    std::atomic<std::uint64_t> hit1{0};
    std::atomic<std::uint64_t> hit64{0};
    std::atomic<std::uint64_t> miss{0};
    std::atomic<std::uint64_t> mismatches{0};
    std::atomic<std::uint64_t> mismatch_mask{0};
    std::atomic<std::uint64_t> mm_state{0};
    std::atomic<std::uint64_t> ticks_total{0};
    std::atomic<std::uint64_t> ticks_hit64{0};
    std::atomic<std::uint64_t> ticks_key{0};
};

P1bStgVerifyStats g_p1b_stg_verify_stats{};
#endif

template <typename InfosT, typename ModulesT, typename FetchT, typename RuntimeInfosT>
void P1bStgRestore(const P1bStgEntry& e, Vulkan::GraphicsPipelineKey& key, InfosT& infos,
                   ModulesT& modules, FetchT& fetch_shader,
                   RuntimeInfosT& runtime_infos) noexcept {
    constexpr auto vs_logic = static_cast<std::size_t>(Shader::LogicalStage::Vertex);
    constexpr auto fs_logic = static_cast<std::size_t>(Shader::LogicalStage::Fragment);
    infos.fill(nullptr);
    modules.fill(nullptr);
    infos[vs_logic] = e.vs_info;
    infos[fs_logic] = e.fs_info;
    modules[vs_logic] = e.vs_module;
    modules[fs_logic] = e.fs_module;
    fetch_shader = e.fetch_shader;
    runtime_infos[vs_logic] = e.vs_runtime_info;
    runtime_infos[fs_logic] = e.fs_runtime_info;
    key.stage_hashes[vs_logic] = e.vs_stage_hash;
    key.stage_hashes[fs_logic] = e.fs_stage_hash;
    key.mrt_mask = e.mrt_mask;
    key.num_color_attachments = e.num_color_attachments;
    for (std::uint32_t i = 0; i < e.vertex_buffer_count; ++i) {
        key.vertex_buffer_formats[i] = e.vertex_buffer_formats[i];
    }
}

template <typename RegsT, typename InfosT, typename ModulesT, typename FetchT,
          typename RuntimeInfosT, typename InstanceT, typename RunStd>
bool P1bStgExecute(const void* owner, const RegsT& regs,
                   Vulkan::GraphicsPipelineKey& key, InfosT& infos, ModulesT& modules,
                   FetchT& fetch_shader, RuntimeInfosT& runtime_infos, const InstanceT& instance,
                   std::uint64_t gfx_epoch, RunStd&& run_standard) noexcept {
    constexpr auto vs_logic = static_cast<std::size_t>(Shader::LogicalStage::Vertex);
    constexpr auto fs_logic = static_cast<std::size_t>(Shader::LogicalStage::Fragment);
#ifdef ME1_ORBIS_RHI_P1B_STAGES_VERIFY
    const std::uint64_t t0 = T8::CpProf::ReadTicks();
    g_p1b_stg_verify_stats.calls.fetch_add(1, std::memory_order_relaxed);
#endif

    P1bStgRegKey reg_key{};
    using ProgramT = std::remove_cvref_t<decltype(*regs.ProgramForStage(0))>;
    const ProgramT* vs_pgm = nullptr;
    const ProgramT* fs_pgm = nullptr;
    if (!P1bStgBuildRegKey(regs, key, reg_key, vs_pgm, fs_pgm)) {
        g_p1b_stg_cache.ResetHit1();
        const bool ok = run_standard();
#ifdef ME1_ORBIS_RHI_P1B_STAGES_VERIFY
        const std::uint64_t t1 = T8::CpProf::ReadTicks();
        g_p1b_stg_verify_stats.ticks_total.fetch_add(t1 - t0, std::memory_order_relaxed);
#endif
        return ok;
    }

#ifdef ME1_ORBIS_RHI_P1B_STAGES_VERIFY
    g_p1b_stg_verify_stats.eligible.fetch_add(1, std::memory_order_relaxed);
    const std::uint64_t tk0 = T8::CpProf::ReadTicks();
#endif
    const std::uint64_t stg_epoch = g_p1b_stg_epoch.load(std::memory_order_acquire);
    std::size_t hit_idx = 0;
    std::size_t insert_idx = g_p1b_stg_cache.entries.size();
    const auto hit_kind = g_p1b_stg_cache.Lookup(owner, gfx_epoch, stg_epoch, reg_key, *vs_pgm,
                                                 *fs_pgm, hit_idx, insert_idx);
    if (hit_kind != P1bStgCache64::HitKind::Miss) {
        const auto& hit_entry = g_p1b_stg_cache.entries[hit_idx];
#ifdef ME1_ORBIS_RHI_P1B_STAGES_VERIFY
        auto shadow_infos = infos;
        auto shadow_modules = modules;
        auto shadow_fetch = fetch_shader;
        auto shadow_runtime_infos = runtime_infos;
        auto shadow_key = key;
        P1bStgRestore(hit_entry, shadow_key, shadow_infos, shadow_modules,
                      shadow_fetch, shadow_runtime_infos);
        if (hit_kind == P1bStgCache64::HitKind::Hit1) {
            P1bStgUpdateInfoPerDraw(*vs_pgm, hit_entry.vs_info);
            P1bStgUpdateInfoPerDraw(*fs_pgm, hit_entry.fs_info);
        }
        const auto fast_vs_pgm_base = hit_entry.vs_info->pgm_base;
        const auto fast_vs_ud = hit_entry.vs_info->user_data;
        const auto fast_vs_flat = hit_entry.vs_info->flattened_ud_buf;
        const auto fast_fs_pgm_base = hit_entry.fs_info->pgm_base;
        const auto fast_fs_ud = hit_entry.fs_info->user_data;
        const auto fast_fs_flat = hit_entry.fs_info->flattened_ud_buf;
        const std::uint64_t tk1 = T8::CpProf::ReadTicks();
        g_p1b_stg_verify_stats.ticks_key.fetch_add(tk1 - tk0, std::memory_order_relaxed);
        if (hit_kind == P1bStgCache64::HitKind::Hit1) {
            g_p1b_stg_verify_stats.hit1.fetch_add(1, std::memory_order_relaxed);
        }
        g_p1b_stg_verify_stats.hit64.fetch_add(1, std::memory_order_relaxed);
        g_p1b_stg_verify_stats.ticks_hit64.fetch_add(tk1 - t0, std::memory_order_relaxed);
        g_p1b_stg_verify_stats.ticks_total.fetch_add(tk1 - t0, std::memory_order_relaxed);

        const bool std_ok = run_standard();
        std::uint64_t mm_mask = 0;
        if (key.stage_hashes != shadow_key.stage_hashes) {
            mm_mask |= 0x01ull;
        }
        if (modules != shadow_modules) {
            mm_mask |= 0x02ull;
        }
        if (!(runtime_infos[vs_logic] == shadow_runtime_infos[vs_logic]) ||
            !(runtime_infos[fs_logic] == shadow_runtime_infos[fs_logic])) {
            mm_mask |= 0x04ull;
        }
        if (key.mrt_mask != shadow_key.mrt_mask ||
            key.num_color_attachments != shadow_key.num_color_attachments) {
            mm_mask |= 0x08ull;
        }
        if (key.vertex_buffer_formats != shadow_key.vertex_buffer_formats) {
            mm_mask |= 0x10ull;
        }
        if (!std_ok || infos != shadow_infos || fetch_shader != shadow_fetch) {
            mm_mask |= 0x20ull;
        }
        if (mm_mask != 0) {
            g_p1b_stg_verify_stats.mismatches.fetch_add(1, std::memory_order_relaxed);
            g_p1b_stg_verify_stats.mismatch_mask.fetch_or(mm_mask, std::memory_order_relaxed);
        }
        if (std_ok && infos[vs_logic] && infos[fs_logic]) {
            const auto* std_vs = infos[vs_logic];
            const auto* std_fs = infos[fs_logic];
            if (std_vs->pgm_base != fast_vs_pgm_base ||
                !std::ranges::equal(std_vs->user_data, fast_vs_ud) ||
                std_vs->flattened_ud_buf != fast_vs_flat ||
                std_fs->pgm_base != fast_fs_pgm_base ||
                !std::ranges::equal(std_fs->user_data, fast_fs_ud) ||
                std_fs->flattened_ud_buf != fast_fs_flat) {
                g_p1b_stg_verify_stats.mm_state.fetch_add(1, std::memory_order_relaxed);
            }
        }
        return std_ok;
#else
        if (hit_kind == P1bStgCache64::HitKind::Hit1) {
            P1bStgUpdateInfoPerDraw(*vs_pgm, hit_entry.vs_info);
            P1bStgUpdateInfoPerDraw(*fs_pgm, hit_entry.fs_info);
        }
        P1bStgRestore(hit_entry, key, infos, modules, fetch_shader, runtime_infos);
        return true;
#endif
    }

#ifdef ME1_ORBIS_RHI_P1B_STAGES_VERIFY
    const std::uint64_t tk1 = T8::CpProf::ReadTicks();
    g_p1b_stg_verify_stats.ticks_key.fetch_add(tk1 - tk0, std::memory_order_relaxed);
    g_p1b_stg_verify_stats.miss.fetch_add(1, std::memory_order_relaxed);
#endif

    const bool ok = run_standard();
    const auto* vs_info = infos[vs_logic];
    const auto* fs_info = infos[fs_logic];
    std::uint64_t fetch_ptr = 0;
    const std::uint32_t vb_count = (!instance.IsVertexInputDynamicState() && fetch_shader)
                                       ? static_cast<std::uint32_t>(fetch_shader->attributes.size())
                                       : 0u;
    if (ok && insert_idx < g_p1b_stg_cache.entries.size() && vs_info && fs_info &&
        vb_count <= Vulkan::MaxVertexBufferCount &&
        P1bStgReadFetchPtr(*vs_info, *vs_pgm, fetch_ptr)) {
        P1bStgEntry e{};
        e.owner = owner;
        e.gfx_epoch = gfx_epoch;
        e.stg_epoch = stg_epoch;
        e.reg_key = reg_key;
        e.fetch_shader_ptr = fetch_ptr;
        e.last_vs_ud = vs_pgm->user_data;
        e.last_fs_ud = fs_pgm->user_data;
        e.spec_base = P1bStgComputeSpecBase(*fs_info, *vs_info);
        if (fetch_shader.has_value()) {
            e.fetch_spec = P1bStgComputeFetchSpec(*fetch_shader, *vs_info);
        }
        e.vs_info = vs_info;
        e.fs_info = fs_info;
        e.vs_module = modules[vs_logic];
        e.fs_module = modules[fs_logic];
        e.fetch_shader = fetch_shader;
        e.vs_runtime_info = runtime_infos[vs_logic];
        e.fs_runtime_info = runtime_infos[fs_logic];
        e.vs_stage_hash = key.stage_hashes[vs_logic];
        e.fs_stage_hash = key.stage_hashes[fs_logic];
        e.mrt_mask = key.mrt_mask;
        e.num_color_attachments = key.num_color_attachments;
        e.vertex_buffer_count = vb_count;
        for (std::uint32_t i = 0; i < vb_count; ++i) {
            e.vertex_buffer_formats[i] = key.vertex_buffer_formats[i];
        }
        g_p1b_stg_cache.Insert(insert_idx, std::move(e));
    } else {
        g_p1b_stg_cache.ResetHit1();
    }

#ifdef ME1_ORBIS_RHI_P1B_STAGES_VERIFY
    const std::uint64_t t1 = T8::CpProf::ReadTicks();
    g_p1b_stg_verify_stats.ticks_total.fetch_add(t1 - t0, std::memory_order_relaxed);
#endif
    return ok;
}
} // namespace

extern "C" void orbis_rhi_p1b_stg_bump_epoch() noexcept {
    g_p1b_stg_epoch.fetch_add(1, std::memory_order_release);
}

#ifdef ME1_ORBIS_RHI_P1B_STAGES_VERIFY
extern "C" void orbis_rhi_p1b_stg_take(std::uint64_t* calls, std::uint64_t* eligible,
                                       std::uint64_t* hit1, std::uint64_t* hit64,
                                       std::uint64_t* miss, std::uint64_t* mismatches,
                                       std::uint64_t* mismatch_mask, std::uint64_t* mm_state,
                                       std::uint64_t* ns_total, std::uint64_t* ns_hit64,
                                       std::uint64_t* ns_key) noexcept {
    *calls = g_p1b_stg_verify_stats.calls.exchange(0, std::memory_order_relaxed);
    *eligible = g_p1b_stg_verify_stats.eligible.exchange(0, std::memory_order_relaxed);
    *hit1 = g_p1b_stg_verify_stats.hit1.exchange(0, std::memory_order_relaxed);
    *hit64 = g_p1b_stg_verify_stats.hit64.exchange(0, std::memory_order_relaxed);
    *miss = g_p1b_stg_verify_stats.miss.exchange(0, std::memory_order_relaxed);
    *mismatches = g_p1b_stg_verify_stats.mismatches.exchange(0, std::memory_order_relaxed);
    *mismatch_mask = g_p1b_stg_verify_stats.mismatch_mask.exchange(0, std::memory_order_relaxed);
    *mm_state = g_p1b_stg_verify_stats.mm_state.exchange(0, std::memory_order_relaxed);
    *ns_total = T8::CpProf::TicksToNs(
        g_p1b_stg_verify_stats.ticks_total.exchange(0, std::memory_order_relaxed));
    *ns_hit64 = T8::CpProf::TicksToNs(
        g_p1b_stg_verify_stats.ticks_hit64.exchange(0, std::memory_order_relaxed));
    *ns_key = T8::CpProf::TicksToNs(
        g_p1b_stg_verify_stats.ticks_key.exchange(0, std::memory_order_relaxed));
}
#endif
#endif

std::mutex g_shared_pcache_mutex;
VkDevice g_shared_pcache_device = VK_NULL_HANDLE;
VkPipelineCache g_shared_pcache_handle = VK_NULL_HANDLE;

void RegisterSharedPipelineCache(vk::Device device, vk::PipelineCache cache) noexcept {
    std::scoped_lock lock{g_shared_pcache_mutex};
    g_shared_pcache_device = static_cast<VkDevice>(device);
    g_shared_pcache_handle = static_cast<VkPipelineCache>(cache);
}

void UnregisterSharedPipelineCache(vk::Device device, vk::PipelineCache cache) noexcept {
    std::scoped_lock lock{g_shared_pcache_mutex};
    if (g_shared_pcache_device == static_cast<VkDevice>(device) &&
        g_shared_pcache_handle == static_cast<VkPipelineCache>(cache)) {
        g_shared_pcache_device = VK_NULL_HANDLE;
        g_shared_pcache_handle = VK_NULL_HANDLE;
    }
}

#if defined(T8_LATE_PIPELINES) && T8_LATE_PIPELINES
class PipeBuildPool {
public:
    static constexpr size_t kWorkerCount = 2;

    PipeBuildPool() {
        workers_.reserve(kWorkerCount);
        for (size_t i = 0; i < kWorkerCount; ++i) {
            workers_.emplace_back([this] { WorkerLoop(); });
        }
    }

    ~PipeBuildPool() {
        Shutdown();
    }

    void Shutdown() {
        {
            std::scoped_lock lock{mutex_};
            if (stopping_) {
                return;
            }
            stopping_ = true;
        }
        cv_.notify_all();
        for (auto& t : workers_) {
            if (t.joinable()) {
                t.join();
            }
        }
        workers_.clear();
    }

    template <typename Fn>
    auto WaitBuild(Fn&& fn) -> decltype(fn()) {
        using Result = decltype(fn());
        auto task = std::make_shared<std::packaged_task<Result()>>(std::forward<Fn>(fn));
        auto future = task->get_future();
        {
            std::scoped_lock lock{mutex_};
            if (stopping_) {
                (*task)();
                return future.get();
            }
            queue_.emplace_back([task] { (*task)(); });
        }
        cv_.notify_one();
        return future.get();
    }

private:
    void WorkerLoop() {
        Common::SetCurrentThreadName("me1:PipeBuild");
        for (;;) {
            std::function<void()> job;
            {
                std::unique_lock lock{mutex_};
                cv_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_ && queue_.empty()) {
                    return;
                }
                job = std::move(queue_.front());
                queue_.pop_front();
            }
            job();
        }
    }

    std::mutex mutex_;
    std::condition_variable cv_;
    std::deque<std::function<void()>> queue_;
    std::vector<std::thread> workers_;
    bool stopping_{false};
};

std::mutex g_pipe_build_pool_mutex;
std::shared_ptr<PipeBuildPool> g_pipe_build_pool;
size_t g_pipe_build_refs = 0;

void AcquirePipeBuildPool() {
    std::scoped_lock lock{g_pipe_build_pool_mutex};
    if (g_pipe_build_refs++ == 0) {
        g_pipe_build_pool = std::make_shared<PipeBuildPool>();
    }
}

void ReleasePipeBuildPool() {
    std::shared_ptr<PipeBuildPool> old;
    {
        std::scoped_lock lock{g_pipe_build_pool_mutex};
        if (g_pipe_build_refs > 0 && --g_pipe_build_refs == 0) {
            old = std::move(g_pipe_build_pool);
        }
    }
    if (old) {
        old->Shutdown();
    }
}

template <typename Fn>
auto RunPipeBuildWait(Fn&& fn) -> decltype(fn()) {
    std::shared_ptr<PipeBuildPool> pool;
    {
        std::scoped_lock lock{g_pipe_build_pool_mutex};
        pool = g_pipe_build_pool;
    }
    if (!pool) {
        return fn();
    }
    return pool->WaitBuild(std::forward<Fn>(fn));
}
#endif
} // namespace

#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE && defined(__SWITCH__)
extern "C" bool t8_gp_perm_cache_finalize(char* line, size_t capacity) {
    return FormatGpPermSummary(line, capacity);
}
#endif

vk::PipelineCache GetSharedPipelineCache(vk::Device device) noexcept {
    std::scoped_lock lock{g_shared_pcache_mutex};
    if (g_shared_pcache_device == static_cast<VkDevice>(device)) {
        return vk::PipelineCache{g_shared_pcache_handle};
    }
    return VK_NULL_HANDLE;
}
} // namespace Vulkan

#if defined(__SWITCH__) || defined(ME1_PC_PIPELINE_CACHE_OVERLAY)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include "common/path_util.h"
// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <ranges>

#include "common/hash.h"
#include "common/io_file.h"
#include "common/path_util.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/recompiler.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/cache_storage.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_serialization.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

namespace Vulkan {

using Shader::LogicalStage;
using Shader::Output;
using Shader::Stage;

constexpr static auto SpirvVersion1_6 = 0x00010600U;

constexpr static std::array DescriptorHeapSizes = {
    vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, 512},
    vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, 8192},
    vk::DescriptorPoolSize{vk::DescriptorType::eSampledImage, 8192},
    vk::DescriptorPoolSize{vk::DescriptorType::eStorageImage, 1024},
    vk::DescriptorPoolSize{vk::DescriptorType::eSampler, 1024},
};

static u32 MapOutputs(std::span<Shader::OutputMap, 3> outputs, const AmdGpu::VsOutputControl& ctl) {
    u32 num_outputs = 0;

    if (ctl.vs_out_misc_enable) {
        auto& misc_vec = outputs[num_outputs++];
        misc_vec[0] = ctl.use_vtx_point_size ? Output::PointSize : Output::None;
        misc_vec[1] = ctl.use_vtx_edge_flag
                          ? Output::EdgeFlag
                          : (ctl.use_vtx_gs_cut_flag ? Output::GsCutFlag : Output::None);
        misc_vec[2] =
            ctl.use_vtx_kill_flag
                ? Output::KillFlag
                : (ctl.use_vtx_render_target_idx ? Output::RenderTargetIndex : Output::None);
        misc_vec[3] = ctl.use_vtx_viewport_idx ? Output::ViewportIndex : Output::None;
    }

    if (ctl.vs_out_ccdist0_enable) {
        auto& ccdist0 = outputs[num_outputs++];
        ccdist0[0] = ctl.IsClipDistEnabled(0)
                         ? Output::ClipDist0
                         : (ctl.IsCullDistEnabled(0) ? Output::CullDist0 : Output::None);
        ccdist0[1] = ctl.IsClipDistEnabled(1)
                         ? Output::ClipDist1
                         : (ctl.IsCullDistEnabled(1) ? Output::CullDist1 : Output::None);
        ccdist0[2] = ctl.IsClipDistEnabled(2)
                         ? Output::ClipDist2
                         : (ctl.IsCullDistEnabled(2) ? Output::CullDist2 : Output::None);
        ccdist0[3] = ctl.IsClipDistEnabled(3)
                         ? Output::ClipDist3
                         : (ctl.IsCullDistEnabled(3) ? Output::CullDist3 : Output::None);
    }

    if (ctl.vs_out_ccdist1_enable) {
        auto& ccdist1 = outputs[num_outputs++];
        ccdist1[0] = ctl.IsClipDistEnabled(4)
                         ? Output::ClipDist4
                         : (ctl.IsCullDistEnabled(4) ? Output::CullDist4 : Output::None);
        ccdist1[1] = ctl.IsClipDistEnabled(5)
                         ? Output::ClipDist5
                         : (ctl.IsCullDistEnabled(5) ? Output::CullDist5 : Output::None);
        ccdist1[2] = ctl.IsClipDistEnabled(6)
                         ? Output::ClipDist6
                         : (ctl.IsCullDistEnabled(6) ? Output::CullDist6 : Output::None);
        ccdist1[3] = ctl.IsClipDistEnabled(7)
                         ? Output::ClipDist7
                         : (ctl.IsCullDistEnabled(7) ? Output::CullDist7 : Output::None);
    }

    return num_outputs;
}

const Shader::RuntimeInfo& PipelineCache::BuildRuntimeInfo(Stage stage, LogicalStage l_stage) {
    auto& info = runtime_infos[u32(l_stage)];
    const auto& regs = liverpool->regs;
    const auto BuildCommon = [&](const auto& program) {
        info.num_user_data = program.settings.num_user_regs;
        info.num_input_vgprs = program.settings.vgpr_comp_cnt;
        info.num_allocated_vgprs = program.NumVgprs();
        info.fp_denorm_mode32 = program.settings.fp_denorm_mode32;
        info.fp_denorm_mode16_64 = program.settings.fp_denorm_mode64;
        info.fp_round_mode32 = program.settings.fp_round_mode32;
        info.fp_round_mode16_64 = program.settings.fp_round_mode64;
    };
    info.Initialize(stage);
    switch (stage) {
    case Stage::Local: {
        BuildCommon(regs.ls_program);
        Shader::TessellationDataConstantBuffer tess_constants{};
        const auto* hull_info = infos[u32(Shader::LogicalStage::TessellationControl)];
        hull_info->ReadTessConstantBuffer(tess_constants);
        info.ls_info.ls_stride = tess_constants.ls_stride;
        break;
    }
    case Stage::Hull: {
        BuildCommon(regs.hs_program);
        info.hs_info.num_input_control_points = regs.ls_hs_config.hs_input_control_points;
        info.hs_info.num_threads = regs.ls_hs_config.hs_output_control_points;
        info.hs_info.tess_type = regs.tess_config.type;
        info.hs_info.offchip_lds_enable = regs.hs_program.settings.oc_lds_en;

        // We need to initialize most hs_info fields after finding the V# with tess constants
        break;
    }
    case Stage::Export: {
        BuildCommon(regs.es_program);
        info.es_info.vertex_data_size = regs.vgt_esgs_ring_itemsize;
        if (l_stage == LogicalStage::TessellationEval) {
            info.es_vs_info.tess_type = regs.tess_config.type;
            info.es_vs_info.tess_topology = regs.tess_config.topology;
            info.es_vs_info.tess_partitioning = regs.tess_config.partitioning;
        }
        break;
    }
    case Stage::Vertex: {
        BuildCommon(regs.vs_program);
        info.vs_info.user_clip_plane_mask = regs.clipper_control.user_clip_plane_enable;
        info.vs_info.step_rate_0 = regs.vgt_instance_step_rate_0;
        info.vs_info.step_rate_1 = regs.vgt_instance_step_rate_1;
        info.vs_info.num_outputs = MapOutputs(info.vs_info.outputs, regs.vs_output_control);
        info.vs_info.emulate_depth_negative_one_to_one =
            !instance.IsDepthClipControlSupported() &&
            regs.clipper_control.clip_space == AmdGpu::ClipSpace::MinusWToW;
        info.vs_info.tess_emulated_primitive =
            regs.primitive_type == AmdGpu::PrimitiveType::RectList ||
            regs.primitive_type == AmdGpu::PrimitiveType::QuadList;
        info.vs_info.clip_disable = regs.IsClipDisabled();
        if (l_stage == LogicalStage::TessellationEval) {
            info.es_vs_info.tess_type = regs.tess_config.type;
            info.es_vs_info.tess_topology = regs.tess_config.topology;
            info.es_vs_info.tess_partitioning = regs.tess_config.partitioning;
        }
        break;
    }
    case Stage::Geometry: {
        BuildCommon(regs.gs_program);
        auto& gs_info = info.gs_info;
        gs_info.num_outputs = MapOutputs(gs_info.outputs, regs.vs_output_control);
        gs_info.output_vertices = regs.vgt_gs_max_vert_out;
        gs_info.num_invocations =
            regs.vgt_gs_instance_cnt.IsEnabled() ? regs.vgt_gs_instance_cnt.count : 1;
        if (regs.stage_enable.raw == AmdGpu::ShaderStageEnable::LsHsEsGs) {
            gs_info.in_primitive = [&]() {
                switch (regs.tess_config.topology) {
                case AmdGpu::TessellationTopology::Point:
                    return AmdGpu::PrimitiveType::PointList;
                case AmdGpu::TessellationTopology::Line:
                    return AmdGpu::PrimitiveType::LineList;
                case AmdGpu::TessellationTopology::TriangleCw:
                case AmdGpu::TessellationTopology::TriangleCcw:
                    return AmdGpu::PrimitiveType::TriangleList;
                default:
                    UNREACHABLE();
                }
            }();
        } else {
            gs_info.in_primitive = regs.primitive_type;
        }
        for (u32 stream_id = 0; stream_id < Shader::GsMaxOutputStreams; ++stream_id) {
            gs_info.out_primitive[stream_id] =
                regs.vgt_gs_out_prim_type.GetPrimitiveType(stream_id);
        }
        gs_info.in_vertex_data_size = regs.vgt_esgs_ring_itemsize;
        gs_info.out_vertex_data_size = regs.vgt_gs_vert_itemsize[0];
        gs_info.mode = regs.vgt_gs_mode.mode;
        const auto params_vc = AmdGpu::GetParams(regs.vs_program);
        gs_info.vs_copy = params_vc.code;
        gs_info.vs_copy_hash = params_vc.hash;
        DumpShader(gs_info.vs_copy, gs_info.vs_copy_hash, Shader::Stage::Vertex, 0, "copy.bin");
        break;
    }
    case Stage::Fragment: {
        BuildCommon(regs.ps_program);
        info.fs_info.en_flags = regs.ps_input_ena;
        info.fs_info.addr_flags = regs.ps_input_addr;
        info.fs_info.num_inputs = regs.num_interp;
        info.fs_info.z_export_format = regs.z_export_format;
        u8 stencil_ref_export_enable = regs.depth_shader_control.stencil_op_val_export_enable |
                                       regs.depth_shader_control.stencil_test_val_export_enable;
        info.fs_info.mrtz_mask = regs.depth_shader_control.z_export_enable |
                                 (stencil_ref_export_enable << 1) |
                                 (regs.depth_shader_control.mask_export_enable << 2) |
                                 (regs.depth_shader_control.coverage_to_mask_enable << 3);
        const auto& cb0_blend = regs.blend_control[0];
        if (cb0_blend.enable) {
            info.fs_info.dual_source_blending =
                LiverpoolToVK::IsDualSourceBlendFactor(cb0_blend.color_dst_factor) ||
                LiverpoolToVK::IsDualSourceBlendFactor(cb0_blend.color_src_factor);
            if (cb0_blend.separate_alpha_blend) {
                info.fs_info.dual_source_blending |=
                    LiverpoolToVK::IsDualSourceBlendFactor(cb0_blend.alpha_dst_factor) ||
                    LiverpoolToVK::IsDualSourceBlendFactor(cb0_blend.alpha_src_factor);
            }
        } else {
            info.fs_info.dual_source_blending = false;
        }
        const auto& ps_inputs = regs.ps_inputs;
        for (u32 i = 0; i < regs.num_interp; i++) {
            info.fs_info.inputs[i] = {
                .param_index = u8(ps_inputs[i].input_offset),
                .is_default = bool(ps_inputs[i].use_default),
                .is_flat = bool(ps_inputs[i].flat_shade),
                .default_value = u8(ps_inputs[i].default_value),
            };
        }
        info.fs_info.mrt_remap = Shader::BuildMrtRemap(regs);
        for (u32 i = 0; i < Shader::MaxColorBuffers; i++) {
            info.fs_info.color_buffers[i] = graphics_key.color_buffers[i];
        }
        // Lowered user clip planes ride the same emulation path as guest-exported distances, so
        // the fragment side arms whenever the hardware vertex stage lowers them, keeping its input
        // locations in sync with the shifted vertex outputs.
        const bool lowers_user_clip_planes =
            regs.clipper_control.user_clip_plane_enable &&
            !regs.stage_enable.IsStageEnabled(static_cast<u32>(Stage::Geometry));
        info.fs_info.clip_distance_emulation =
            ((regs.vs_output_control.clip_distance_enable &&
              !regs.stage_enable.IsStageEnabled(static_cast<u32>(Stage::Local))) ||
             lowers_user_clip_planes) &&
            profile.needs_clip_distance_emulation;
        break;
    }
    case Stage::Compute: {
        const auto& cs_pgm = liverpool->GetCsRegs();
        info.num_user_data = cs_pgm.settings.num_user_regs;
        info.num_allocated_vgprs = cs_pgm.settings.num_vgprs * 4;
        info.cs_info.workgroup_size = {cs_pgm.num_thread_x.full, cs_pgm.num_thread_y.full,
                                       cs_pgm.num_thread_z.full};
        info.cs_info.tgid_enable = {cs_pgm.IsTgidEnabled(0), cs_pgm.IsTgidEnabled(1),
                                    cs_pgm.IsTgidEnabled(2)};
        info.cs_info.shared_memory_size = cs_pgm.SharedMemSize();
        break;
    }
    default:
        break;
    }
    return info;
}

PipelineCache::PipelineCache(const Instance& instance_, Scheduler& scheduler_,
                             AmdGpu::Liverpool* liverpool_)
    : instance{instance_}, scheduler{scheduler_}, liverpool{liverpool_},
      desc_heap{instance, scheduler.GetMasterSemaphore(), DescriptorHeapSizes} {
    const auto& vk12_props = instance.GetVk12Properties();
    profile = Shader::Profile{
        .max_viewport_width = instance.GetMaxViewportWidth(),
        .max_viewport_height = instance.GetMaxViewportHeight(),
        .max_shared_memory_size = instance.MaxComputeSharedMemorySize(),
        .supported_spirv = SpirvVersion1_6,
        .subgroup_size = instance.SubgroupSize(),
        .support_int8 = instance.IsShaderInt8Supported(),
        .support_int16 = instance.IsShaderInt16Supported(),
        .support_int64 = instance.IsShaderInt64Supported(),
        .support_float16 = instance.IsShaderFloat16Supported(),
        .support_float64 = instance.IsShaderFloat64Supported(),
        .supports_denorm_behavior_independence =
            vk12_props.denormBehaviorIndependence != vk::ShaderFloatControlsIndependence::eNone,
        .supports_rounding_mode_independence =
            vk12_props.roundingModeIndependence != vk::ShaderFloatControlsIndependence::eNone,
        .support_fp16_denorm_preserve = bool(vk12_props.shaderDenormPreserveFloat16),
        .support_fp16_denorm_flush = bool(vk12_props.shaderDenormFlushToZeroFloat16),
        .support_fp16_round_to_zero = bool(vk12_props.shaderRoundingModeRTZFloat16),
        .support_fp32_denorm_preserve = bool(vk12_props.shaderDenormPreserveFloat32),
        .support_fp32_denorm_flush = bool(vk12_props.shaderDenormFlushToZeroFloat32),
        .support_fp32_round_to_zero = bool(vk12_props.shaderRoundingModeRTZFloat32),
        .support_fp64_denorm_preserve = bool(vk12_props.shaderDenormPreserveFloat64),
        .support_fp64_denorm_flush = bool(vk12_props.shaderDenormFlushToZeroFloat64),
        .support_fp64_round_to_zero = bool(vk12_props.shaderRoundingModeRTZFloat64),
        .support_fp16_signed_zero_inf_nan_preserve =
            bool(vk12_props.shaderSignedZeroInfNanPreserveFloat16),
        .support_fp32_signed_zero_inf_nan_preserve =
            bool(vk12_props.shaderSignedZeroInfNanPreserveFloat32),
        .support_fp64_signed_zero_inf_nan_preserve =
            bool(vk12_props.shaderSignedZeroInfNanPreserveFloat64),
        .supports_image_load_store_lod = instance_.IsImageLoadStoreLodSupported(),
        .supports_native_cube_calc = instance_.IsAmdGcnShaderSupported(),
        .supports_trinary_minmax = instance_.IsAmdShaderTrinaryMinMaxSupported(),
        .supports_buffer_fp32_atomic_min_max =
            instance_.IsShaderAtomicFloatBuffer32MinMaxSupported(),
        .supports_image_fp32_atomic_min_max = instance_.IsShaderAtomicFloatImage32MinMaxSupported(),
        .supports_buffer_int64_atomics = instance_.IsBufferInt64AtomicsSupported(),
        .supports_shared_int64_atomics = instance_.IsSharedInt64AtomicsSupported(),
        .supports_workgroup_explicit_memory_layout =
            instance_.IsWorkgroupMemoryExplicitLayoutSupported(),
        .supports_amd_shader_explicit_vertex_parameter =
            instance_.IsAmdShaderExplicitVertexParameterSupported(),
        .supports_fragment_shader_barycentric = instance_.IsFragmentShaderBarycentricSupported(),
        .needs_manual_interpolation = instance.IsFragmentShaderBarycentricSupported() &&
                                      instance.GetDriverID() == vk::DriverId::eNvidiaProprietary,
        .needs_lds_barriers = !instance.IsSubgroupSize64Supported(),
        .needs_buffer_offsets = instance.StorageMinAlignment() > 4,
        .needs_unorm_fixup = instance.GetDriverID() == vk::DriverId::eMesaKosmickrisp,
        .needs_clip_distance_emulation = instance.GetDriverID() == vk::DriverId::eNvidiaProprietary,
        .supports_shader_stencil_export = instance_.IsShaderStencilExportSupported(),
    };
#ifdef ME1_PC_PIPELINE_CACHE_OVERLAY
    if(const char* variant=std::getenv("T8_TEST_PROFILE_VARIANT");variant && *variant=='1') --profile.max_viewport_width;
#endif
    Storage::DataBase::Instance().Open(&profile,sizeof(profile));
    std::vector<u8> vkpc_blob{};
    {
        std::filesystem::path base_dir = Common::FS::GetUserPath(Common::FS::PathType::CacheDir);
#ifndef __SWITCH__
        if (const char* env = std::getenv("ME1_T8_CACHE_DIR"); env && *env) {
            base_dir = std::filesystem::path(env);
        }
#endif
        const auto vkpc_path = Storage::DataBase::Instance().Directory() / "vkpc.bin";
        std::vector<unsigned char> raw;
        if(T8::Cache::HasBuild() && Storage::DataBase::Instance().IsOpened() && T8::Cache::Read(vkpc_path,raw) && raw.size()>=32) {
                    u32 hdr_size{}, hdr_ver{}, vendor{}, dev{};
                    std::memcpy(&hdr_size, raw.data() + 0, 4);
                    std::memcpy(&hdr_ver, raw.data() + 4, 4);
                    std::memcpy(&vendor, raw.data() + 8, 4);
                    std::memcpy(&dev, raw.data() + 12, 4);
                    const auto props = instance.GetPhysicalDevice().getProperties();
                    if (hdr_size == 32 && hdr_ver == 1 && vendor == props.vendorID &&
                        dev == props.deviceID &&
                        std::memcmp(raw.data() + 16, props.pipelineCacheUUID.data(), 16) == 0) {
                        vkpc_blob = std::move(raw);
                        LOG_INFO(Render_Vulkan, "Loaded VkPipelineCache blob ({} bytes)", vkpc_blob.size());
                    } else {
                        LOG_WARNING(Render_Vulkan, "Ignoring incompatible/corrupted vkpc.bin (hdr={}, ver={}, vendor={:#x}, dev={:#x})",
                                    hdr_size, hdr_ver, vendor, dev);
                    }
        } else LOG_WARNING(Render_Vulkan,"Ignoring cache identity/size/read: vkpc.bin");
    }
    vk::PipelineCacheCreateInfo pc_ci{};
    if (!vkpc_blob.empty()) {
        pc_ci.initialDataSize = vkpc_blob.size();
        pc_ci.pInitialData = vkpc_blob.data();
    }
    #ifdef __SWITCH__
    (void)lift_session_phase("vk_pipeline_cache","createPipelineCacheUnique");
    #endif
    auto [cache_result, cache] = instance.GetDevice().createPipelineCacheUnique(pc_ci);
    if (cache_result != vk::Result::eSuccess && !vkpc_blob.empty()) {
        LOG_WARNING(Render_Vulkan, "createPipelineCacheUnique failed with vkpc.bin ({}), falling back to empty cache",
                    vk::to_string(cache_result));
        #ifdef __SWITCH__
        (void)lift_session_phase("vk_pipeline_cache","createPipelineCacheUnique");
        #endif
        auto [fallback_rc, fallback_cache] = instance.GetDevice().createPipelineCacheUnique({});
        cache_result = fallback_rc;
        cache = std::move(fallback_cache);
    }
    #ifdef __SWITCH__
    if (cache_result != vk::Result::eSuccess) (void)lift_session_failure("vk_pipeline_cache","createPipelineCacheUnique",static_cast<int32_t>(cache_result),0,-1,0);
    #endif
    ASSERT_MSG(cache_result == vk::Result::eSuccess, "Failed to create pipeline cache: {}",
               vk::to_string(cache_result));
    pipeline_cache = std::move(cache);
    RegisterSharedPipelineCache(instance.GetDevice(), *pipeline_cache);
#if defined(T8_LATE_PIPELINES) && T8_LATE_PIPELINES
    AcquirePipeBuildPool();
#endif

    WarmUp();
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
    AcquireGpPermCache(this);
#endif
}

PipelineCache::~PipelineCache() {
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
    ReleaseGpPermCache(this);
#endif
#if defined(T8_LATE_PIPELINES) && T8_LATE_PIPELINES
    ReleasePipeBuildPool();
#endif
    UnregisterSharedPipelineCache(instance.GetDevice(), *pipeline_cache);
}

const GraphicsPipeline* PipelineCache::GetGraphicsPipeline() {
    T8_CP_PROF_SCOPE(PipelineCache_GetGraphicsPipeline);
    const u64 regs_gen = liverpool->GetGraphicsPipelineGen();
    const u64 rp_gen = scheduler.GetRenderPassGeneration();
    const u64 epoch = graphics_cache_epoch.load(std::memory_order_acquire);
    if (cached_graphics.valid && cached_graphics.regs_gen == regs_gen &&
        cached_graphics.render_pass_gen == rp_gen && cached_graphics.cache_epoch == epoch) {
#ifdef ME1_F1_SH_GEN_VERIFY
        F1ShGenVerifyCountHit();
#endif
#ifdef LIFT_PC_SAMPLER
        gen_hit.fetch_add(1, std::memory_order_relaxed);
#endif
        ++graphics_cache_stats.hits;
#ifdef ME1_F1_SH_GEN
        for (const Shader::Info* c_info : cached_graphics.stages) {
            if (!c_info) {
                continue;
            }
            if (const auto* pgm = liverpool->regs.ProgramForStage(static_cast<u32>(c_info->stage))) {
                auto* info = const_cast<Shader::Info*>(c_info);
                info->user_data = pgm->user_data;
                info->RefreshFlatBuf();
            }
        }
#endif
        return cached_graphics.pipeline;
    }
#ifdef LIFT_PC_SAMPLER
    gen_miss.fetch_add(1, std::memory_order_relaxed);
#endif
    ++graphics_cache_stats.misses;

#ifdef ME1_F1_SH_GEN_VERIFY
    GraphicsPipelineKey f1_verify_prev_key{};
    const bool f1_verify_would_skip = F1ShGenVerifyCheckWouldSkip(
        this, cached_graphics.valid, cached_graphics.regs_gen, cached_graphics.render_pass_gen,
        cached_graphics.cache_epoch, regs_gen, rp_gen, epoch, f1_verify_prev_key);
    const bool f1_verify_refresh_ok = RefreshGraphicsKey();
    F1ShGenVerifyAfterRefresh(f1_verify_would_skip, f1_verify_refresh_ok, f1_verify_prev_key,
                               graphics_key);
    if (!f1_verify_refresh_ok) {
        cached_graphics.Invalidate();
        return nullptr;
    }
#else
    if (!RefreshGraphicsKey()) {
        cached_graphics.Invalidate();
        return nullptr;
    }
#endif
    const auto pipeline_hash = std::hash<GraphicsPipelineKey>{}(graphics_key);
#ifdef __SWITCH__
    t33_graphics(pipeline_hash);
#endif
    auto it = graphics_pipelines.find(graphics_key, pipeline_hash);
    if (it == graphics_pipelines.end()) {
        LOG_INFO(Render_Vulkan, "Compiling graphics pipeline {:#x}", pipeline_hash);

        GraphicsPipeline::SerializationSupport sdata{};
        std::unique_ptr<GraphicsPipeline> pipeline;
        {
            T3985::CauseScope cause_pipe{T3985::Causes::Instance().pipe_compile};
#if defined(T8_LATE_PIPELINES) && T8_LATE_PIPELINES
            pipeline = RunPipeBuildWait([&] {
                return std::make_unique<GraphicsPipeline>(
                    instance, scheduler, desc_heap, profile, graphics_key, *pipeline_cache, infos,
                    runtime_infos, fetch_shader, modules, sdata, false);
            });
#else
            pipeline = std::make_unique<GraphicsPipeline>(
                instance, scheduler, desc_heap, profile, graphics_key, *pipeline_cache, infos,
                runtime_infos, fetch_shader, modules, sdata, false);
#endif
        }
        it = graphics_pipelines.emplace(graphics_key, std::move(pipeline)).first;

        RegisterPipelineData(graphics_key, pipeline_hash, sdata);
        ++num_new_pipelines;
        T521::pipelines.fetch_add(1,std::memory_order_relaxed);

        if (EmulatorSettings.IsShaderCollect()) {
            for (auto stage = 0; stage < MaxShaderStages; ++stage) {
                if (infos[stage]) {
                    auto& m = modules[stage];
                    module_related_pipelines[m].emplace_back(graphics_key);
                }
            }
        }
        fetch_shader.reset();
    }
    const GraphicsPipeline* result = it->second.get();
#ifdef LIFT_PC_SAMPLER
    if (cached_graphics.valid && cached_graphics.pipeline == result) {
        gen_miss_same_pipe.fetch_add(1, std::memory_order_relaxed);
    }
#endif
    cached_graphics.stages = infos;
    cached_graphics.pipeline = result;
    cached_graphics.regs_gen = regs_gen;
    cached_graphics.render_pass_gen = rp_gen;
    cached_graphics.cache_epoch = epoch;
    cached_graphics.valid = true;
#ifdef ME1_F1_SH_GEN_VERIFY
    F1ShGenVerifyCommitCached(this, graphics_key);
#endif
    return result;
}

const ComputePipeline* PipelineCache::GetComputePipeline() {
    T8_CP_PROF_SCOPE(PipelineCache_GetComputePipeline);
    if (!RefreshComputeKey()) {
        return nullptr;
    }
#ifdef __SWITCH__
    t33_compute(std::hash<ComputePipelineKey>{}(compute_key));
#endif
    const auto [it, is_new] = compute_pipelines.try_emplace(compute_key);
    if (is_new) {
        const auto pipeline_hash = std::hash<ComputePipelineKey>{}(compute_key);
        LOG_INFO(Render_Vulkan, "Compiling compute pipeline {:#x}", pipeline_hash);

        ComputePipeline::SerializationSupport sdata{};
        {
            T3985::CauseScope cause_pipe{T3985::Causes::Instance().pipe_compile};
#if defined(T8_LATE_PIPELINES) && T8_LATE_PIPELINES
            it.value() = RunPipeBuildWait([&] {
                return std::make_unique<ComputePipeline>(instance, scheduler, desc_heap, profile,
                                                         *pipeline_cache, compute_key, *infos[0],
                                                         modules[0], sdata, false);
            });
#else
            it.value() = std::make_unique<ComputePipeline>(instance, scheduler, desc_heap, profile,
                                                           *pipeline_cache, compute_key, *infos[0],
                                                           modules[0], sdata, false);
#endif
        }
        RegisterPipelineData(compute_key, sdata);
        ++num_new_pipelines;
        T521::pipelines.fetch_add(1,std::memory_order_relaxed);

        if (EmulatorSettings.IsShaderCollect()) {
            auto& m = modules[0];
            module_related_pipelines[m].emplace_back(compute_key);
        }
    }
    return it->second.get();
}

bool PipelineCache::RefreshGraphicsKey() {
    T8_CP_PROF_SCOPE(PipelineCache_RefreshGraphicsKey);
    std::memset(&graphics_key, 0, sizeof(GraphicsPipelineKey));
    const auto& regs = liverpool->regs;
    auto& key = graphics_key;

    const bool db_enabled = regs.depth_buffer.DepthValid() || regs.depth_buffer.StencilValid();

    key.z_format = regs.depth_buffer.DepthValid() ? regs.depth_buffer.z_info.format
                                                  : AmdGpu::DepthBuffer::ZFormat::Invalid;
    key.stencil_format = regs.depth_buffer.StencilValid()
                             ? regs.depth_buffer.stencil_info.format
                             : AmdGpu::DepthBuffer::StencilFormat::Invalid;
    key.depth_clamp_enable = !regs.depth_render_override.disable_viewport_clamp;
    key.depth_clip_enable = regs.clipper_control.ZclipEnable();
    key.clip_space = regs.clipper_control.clip_space;
    key.provoking_vtx_last = regs.polygon_control.provoking_vtx_last;
    key.prim_type = regs.primitive_type;
    key.polygon_mode = regs.polygon_control.PolyMode();
    key.patch_control_points =
        regs.stage_enable.hs_en ? regs.ls_hs_config.hs_input_control_points : 0;
    key.logic_op = regs.color_control.rop3;
    key.depth_samples = db_enabled ? regs.depth_buffer.NumSamples() : 1;
    key.num_samples = key.depth_samples;
    key.cb_shader_mask = regs.color_shader_mask;

    const bool skip_cb_binding =
        regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Disable;

    // First pass to fill render target information needed by shader recompiler
    const auto mrt_remap = Shader::BuildMrtRemap(regs);
    for (u32 slot = 0; slot < 8 && !skip_cb_binding; ++slot) {
        const u32 cb = mrt_remap[slot];
        if (cb >= 8) continue;
        const auto& col_buf = regs.color_buffers[cb];
        if (!col_buf || !regs.color_target_mask.GetMask(cb)) {
            // No attachment bound or writing to it is disabled.
            continue;
        }

        // Fill color target information
        auto& color_buffer = key.color_buffers[cb];
        color_buffer.data_format = col_buf.GetDataFmt();
        color_buffer.num_format = col_buf.GetNumberFmt();
        color_buffer.num_conversion = col_buf.GetNumberConversion();
        color_buffer.export_format = regs.color_export_format.GetFormat(slot);
        color_buffer.swizzle = col_buf.Swizzle();
    }

    // Compile and bind shader stages
    if (!RefreshGraphicsStages()) {
        return false;
    }

    // Second pass to mask out render targets not written by shader and fill remaining info
    u8 color_samples = 0;
    bool all_color_samples_same = true;
    for (s32 cb = 0; cb < key.num_color_attachments && !skip_cb_binding; ++cb) {
        const auto& col_buf = regs.color_buffers[cb];
        const u32 target_mask = regs.color_target_mask.GetMask(cb);
        if (!col_buf || !target_mask) {
            continue;
        }
        if ((key.mrt_mask & (1u << cb)) == 0) {
            std::memset(&key.color_buffers[cb], 0, sizeof(Shader::PsColorBuffer));
            continue;
        }

        // Fill color blending information
        if (regs.blend_control[cb].enable && !col_buf.info.blend_bypass) {
            key.blend_controls[cb] = regs.blend_control[cb];
        }

        // Apply swizzle to target mask
        key.write_masks[cb] =
            vk::ColorComponentFlags{key.color_buffers[cb].swizzle.ApplyMask(target_mask)};

        // Fill color samples
        const u8 prev_color_samples = std::exchange(color_samples, col_buf.NumSamples());
        all_color_samples_same &= color_samples == prev_color_samples || prev_color_samples == 0;
        key.color_samples[cb] = color_samples;
        key.num_samples = std::max(key.num_samples, color_samples);
    }

    // Force all color samples to match depth samples to avoid unsupported MSAA configuration
    if (color_samples != 0) {
        const bool depth_mismatch = db_enabled && color_samples != key.depth_samples;
        if (!all_color_samples_same && !instance.IsMixedAnySamplesSupported() ||
            all_color_samples_same && depth_mismatch && !instance.IsMixedDepthSamplesSupported()) {
            key.color_samples.fill(key.depth_samples);
            key.num_samples = key.depth_samples;
        }
    }

    return true;
}

bool PipelineCache::RefreshGraphicsStages() {
    T8_CP_PROF_SCOPE(PipelineCache_RefreshGraphicsStages);
    const auto& regs = liverpool->regs;
    auto& key = graphics_key;
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    fetch_shader = std::nullopt;
    P1bStagesScope p1b_scope{regs, key, infos, fetch_shader, graphics_cache_epoch};
#endif

    const auto run_standard = [&]() -> bool {
    fetch_shader = std::nullopt;
    Shader::Backend::Bindings binding{};
    const auto bind_stage = [&](Shader::Stage stage_in, Shader::LogicalStage stage_out) -> bool {
        const auto stage_in_idx = static_cast<u32>(stage_in);
        const auto stage_out_idx = static_cast<u32>(stage_out);
        if (!regs.stage_enable.IsStageEnabled(stage_in_idx)) {
            key.stage_hashes[stage_out_idx] = 0;
            infos[stage_out_idx] = nullptr;
            return false;
        }

        const auto* pgm = regs.ProgramForStage(stage_in_idx);
        if (!pgm || !pgm->Address<u32*>()) {
            key.stage_hashes[stage_out_idx] = 0;
            infos[stage_out_idx] = nullptr;
            return false;
        }

        const auto params = [&] {
            T8_CP_PROF_SCOPE(GP_GetParams);
            return CP_UPSTREAM_MEASURE(GetParams, AmdGpu::GetParams(*pgm));
        }();
        std::optional<Shader::Gcn::FetchShaderData> fetch_shader_;
        std::tie(infos[stage_out_idx], modules[stage_out_idx], fetch_shader_,
                 key.stage_hashes[stage_out_idx]) =
            GetProgram(stage_in, stage_out, params, binding);
        if (fetch_shader_) {
            T8_CP_PROF_SCOPE(GP_CopyFetch);
            CP_UPSTREAM_MEASURE(FetchAssign, fetch_shader = fetch_shader_);
        }
        return true;
    };

    infos.fill(nullptr);
    modules.fill(nullptr);

    bind_stage(Stage::Fragment, LogicalStage::Fragment);

    const auto* fs_info = infos[static_cast<u32>(LogicalStage::Fragment)];
    key.mrt_mask = fs_info ? fs_info->mrt_mask : 0u;
    key.num_color_attachments = std::bit_width(key.mrt_mask);

    switch (regs.stage_enable.raw) {
    case AmdGpu::ShaderStageEnable::VgtStages::EsGs:
        if (!instance.IsGeometryStageSupported()) {
            LOG_WARNING(Render_Vulkan, "Geometry shader stage unsupported, skipping");
            return false;
        }
        if (regs.vgt_gs_mode.onchip || regs.vgt_strmout_config.raw) {
            LOG_WARNING(Render_Vulkan, "Geometry shader features unsupported, skipping");
            return false;
        }
        if (!bind_stage(Stage::Export, LogicalStage::Vertex)) {
            return false;
        }
        if (!bind_stage(Stage::Geometry, LogicalStage::Geometry)) {
            return false;
        }
        break;
    case AmdGpu::ShaderStageEnable::VgtStages::LsHs:
        if (!instance.IsTessellationSupported()) {
            return false;
        }
        if (!bind_stage(Stage::Hull, LogicalStage::TessellationControl)) {
            return false;
        }
        if (!bind_stage(Stage::Vertex, LogicalStage::TessellationEval)) {
            return false;
        }
        if (!bind_stage(Stage::Local, LogicalStage::Vertex)) {
            return false;
        }
        break;
    case AmdGpu::ShaderStageEnable::VgtStages::LsHsEsGs:
        if (!instance.IsTessellationSupported()) {
            return false;
        }
        if (!instance.IsGeometryStageSupported()) {
            LOG_WARNING(Render_Vulkan, "Geometry shader stage unsupported, skipping");
            return false;
        }
        if (regs.vgt_gs_mode.onchip || regs.vgt_strmout_config.raw) {
            LOG_WARNING(Render_Vulkan, "Geometry shader features unsupported, skipping");
            return false;
        }
        if (!bind_stage(Stage::Hull, LogicalStage::TessellationControl)) {
            return false;
        }
        if (!bind_stage(Stage::Export, LogicalStage::TessellationEval)) {
            return false;
        }
        if (!bind_stage(Stage::Local, LogicalStage::Vertex)) {
            return false;
        }
        if (!bind_stage(Stage::Geometry, LogicalStage::Geometry)) {
            return false;
        }
        break;
    case AmdGpu::ShaderStageEnable::VgtStages::Vs:
        bind_stage(Stage::Vertex, LogicalStage::Vertex);
        break;
    default:
        UNREACHABLE_MSG("unhandled stage_en: {}", (u32)regs.stage_enable.raw);
    }

    const auto* vs_info = infos[static_cast<u32>(Shader::LogicalStage::Vertex)];
    if (vs_info && fetch_shader && !instance.IsVertexInputDynamicState()) {
        // Without vertex input dynamic state, the pipeline needs to specialize on format.
        // Stride will still be handled outside the pipeline using dynamic state.
        u32 vertex_binding = 0;
        for (const auto& attrib : fetch_shader->attributes) {
            const auto& buffer = attrib.GetSharp(*vs_info);
            ASSERT_MSG(vertex_binding < MaxVertexBufferCount,
                       "Vertex attribute binding count exceeded limit: {} >= {}", vertex_binding,
                       MaxVertexBufferCount);
            key.vertex_buffer_formats[vertex_binding++] =
                Vulkan::LiverpoolToVK::SurfaceFormat(buffer.GetDataFmt(), buffer.GetNumberFmt());
        }
    }

    return true;
    };

#ifdef ME1_ORBIS_RHI_P1B_STAGES_MEMO
    const bool p1b_stg_ok = P1bStgExecute(
        this, regs, key, infos, modules, fetch_shader, runtime_infos, instance,
        graphics_cache_epoch.load(std::memory_order_acquire), run_standard);
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    p1b_scope.ok = p1b_stg_ok;
#endif
    return p1b_stg_ok;
#else
    const bool std_ok = run_standard();
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    p1b_scope.ok = std_ok;
#endif
    return std_ok;
#endif
}

bool PipelineCache::RefreshComputeKey() {
    T8_CP_PROF_SCOPE(PipelineCache_RefreshComputeKey);
    Shader::Backend::Bindings binding{};
    const auto& cs_pgm = liverpool->GetCsRegs();
    const auto cs_params = AmdGpu::GetParams(cs_pgm);
    std::tie(infos[0], modules[0], fetch_shader, compute_key.value) =
        GetProgram(Shader::Stage::Compute, LogicalStage::Compute, cs_params, binding);
    return true;
}

vk::ShaderModule PipelineCache::CompileModule(Shader::Info& info, Shader::RuntimeInfo& runtime_info,
                                              const std::span<const u32>& code, size_t perm_idx,
                                              Shader::Backend::Bindings& binding) {
    T8::Diag::Compiling compiling_scope;
    T3985::CauseScope cause_shader{T3985::Causes::Instance().shader_compile};
    LOG_INFO(Render_Vulkan, "Compiling {} shader {:#x} {}", info.stage, info.pgm_hash,
             perm_idx != 0 ? "(permutation)" : "");
    DumpShader(code, info.pgm_hash, info.stage, perm_idx, "bin");

    std::fprintf(stderr,"T235_TRANSLATE hash=%016llx perm=%zu\n", (unsigned long long)info.pgm_hash, perm_idx);
    const auto ir_program = Shader::TranslateProgram(code, pools, info, runtime_info, profile);
    auto spv = Shader::Backend::SPIRV::EmitSPIRV(profile, runtime_info, ir_program, binding);
    DumpShader(spv, info.pgm_hash, info.stage, perm_idx, "spv");

    vk::ShaderModule module;

    auto patch = GetShaderPatch(info.pgm_hash, info.stage, perm_idx, "spv");
    const bool is_patched = patch && EmulatorSettings.IsPatchShaders();
    if (is_patched) {
        LOG_INFO(Loader, "Loaded patch for {} shader {:#x}", info.stage, info.pgm_hash);
        module = CompileSPV(*patch, instance.GetDevice());
    } else {
        module = CompileSPV(spv, instance.GetDevice());
    }

    RegisterShaderBinary(std::move(spv), info.pgm_hash, perm_idx);

    const auto name = GetShaderName(info.stage, info.pgm_hash, perm_idx);
    Vulkan::SetObjectName(instance.GetDevice(), module, name);
    if (EmulatorSettings.IsShaderCollect()) {
        DebugState.CollectShader(name, info.l_stage, module, spv, code,
                                 patch ? *patch : std::span<const u32>{}, is_patched);
    }
    return module;
}

PipelineCache::Result PipelineCache::GetProgram(Stage stage, LogicalStage l_stage,
                                                const Shader::ShaderParams& params,
                                                Shader::Backend::Bindings& binding) {
    auto runtime_info = [&] {
        T8_CP_PROF_SCOPE(GP_BuildRuntimeInfo);
        return BuildRuntimeInfo(stage, l_stage);
    }();
    auto [it_pgm, new_program] = program_cache.try_emplace(params.hash);
    if (new_program) {
        it_pgm.value() = std::make_unique<Program>(stage, l_stage, params);
        auto& program = it_pgm.value();
        auto start = binding;
        const auto module = CompileModule(program->info, runtime_info, params.code, 0, binding);
        auto spec = [&] {
            T8_CP_PROF_SCOPE(GP_StageSpec);
            return Shader::StageSpecialization(program->info, runtime_info, profile, start);
        }();
        const auto perm_hash = HashCombine(params.hash, 0);

        RegisterShaderMeta(program->info, spec.fetch_shader_data, spec, perm_hash, 0);
        program->AddPermut(module, std::move(spec));
#ifdef LIFT_PC_SAMPLER
        SampleProgram(this, l_stage, &program->info, module, 0);
#endif
        return CP_UPSTREAM_MEASURE(FetchNew, std::make_tuple(&program->info, module, program->modules[0].spec.fetch_shader_data,
                               perm_hash));
    }

    auto& program = it_pgm.value();
    auto& info = program->info;
    info.pgm_base = params.Base(); // Needs to be actualized for inline cbuffer address fixup
    info.user_data = params.user_data;
    {
        T8_CP_PROF_SCOPE(GP_RefreshFlatBuf);
        info.RefreshFlatBuf();
    }
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
    const auto flat = info.FlatUserData();
    const auto base = info.ProgramBase();
    const auto input_binding = binding;
    auto* entry = GpPermSlot(this, program.get(), stage, info, flat);
    if (entry) {
        if (entry->Matches(program.get(), l_stage, runtime_info, binding, base, flat)) {
            CountGpPerm(gp_perm_stats.hits);
#if !defined(T8_GP_PERM_CACHE_VERIFY) || !T8_GP_PERM_CACHE_VERIFY
            binding = entry->output;
            const auto& cached = program->modules[entry->index];
#ifdef LIFT_PC_SAMPLER
            SampleProgram(this, l_stage, &info, cached.module, entry->index);
#endif
            return CP_UPSTREAM_MEASURE(FetchCached, std::make_tuple(&info, cached.module, cached.spec.fetch_shader_data,
                                   HashCombine(params.hash, entry->index)));
#endif
        } else {
            CountGpPerm(gp_perm_stats.misses);
            entry->program = nullptr;
        }
    }
#endif
    auto spec = [&] {
        T8_CP_PROF_SCOPE(GP_StageSpec);
        return Shader::StageSpecialization(info, runtime_info, profile, binding);
    }();

    size_t perm_idx = program->modules.size();
    u64 perm_hash = HashCombine(params.hash, perm_idx);

    vk::ShaderModule module{};

    const auto it = [&] {
        T8_CP_PROF_SCOPE(GP_FindPerm);
        return std::ranges::find(program->modules, spec, &Program::Module::spec);
    }();
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
    const bool found_perm = it != program->modules.end();
    if (!found_perm) {
#else
    if (it == program->modules.end()) {
#endif
        auto new_info = Shader::Info(stage, l_stage, params);
        module = CompileModule(new_info, runtime_info, params.code, perm_idx, binding);

        RegisterShaderMeta(info, spec.fetch_shader_data, spec, perm_hash, perm_idx);
        program->AddPermut(module, std::move(spec));
    } else {
        info.AddBindings(binding);
        module = it->module;
        perm_idx = std::distance(program->modules.begin(), it);
        perm_hash = HashCombine(params.hash, perm_idx);
    }
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
    if (entry) {
#if defined(T8_GP_PERM_CACHE_VERIFY) && T8_GP_PERM_CACHE_VERIFY
        if (entry->program && (entry->index != perm_idx || entry->output != binding)) {
            CountGpPerm(gp_perm_stats.mismatch);
        }
#endif
        // Cache only successful finds. The compile path advances bindings using new_info.
        if (found_perm) {
            entry->program = program.get();
            entry->logical_stage = l_stage;
            entry->runtime = runtime_info;
            entry->input = input_binding;
            entry->output = binding;
            entry->program_base = base;
            entry->index = perm_idx;
            entry->flat_size = flat.size();
            std::ranges::copy(flat, entry->flat.begin());
        } else {
            entry->program = nullptr;
        }
    }
#endif
#ifdef LIFT_PC_SAMPLER
    SampleProgram(this, l_stage, &info, module, perm_idx);
#endif
    return CP_UPSTREAM_MEASURE(FetchPermutation, std::make_tuple(&program->info, module,
                           program->modules[perm_idx].spec.fetch_shader_data, perm_hash));
}

std::optional<vk::ShaderModule> PipelineCache::ReplaceShader(vk::ShaderModule module,
                                                             std::span<const u32> spv_code) {
    InvalidateGraphicsCache();
    std::optional<vk::ShaderModule> new_module{};
    for (const auto& [_, program] : program_cache) {
        for (auto& m : program->modules) {
            if (m.module == module) {
                const auto& d = instance.GetDevice();
                d.destroyShaderModule(m.module);
                m.module = CompileSPV(spv_code, d);
                new_module = m.module;
            }
        }
    }
    if (module_related_pipelines.contains(module)) {
        auto& pipeline_keys = module_related_pipelines[module];
        for (auto& key : pipeline_keys) {
            if (std::holds_alternative<GraphicsPipelineKey>(key)) {
                auto& graphics_key = std::get<GraphicsPipelineKey>(key);
                graphics_pipelines.erase(graphics_key);
            } else if (std::holds_alternative<ComputePipelineKey>(key)) {
                auto& compute_key = std::get<ComputePipelineKey>(key);
                compute_pipelines.erase(compute_key);
            }
        }
    }
    return new_module;
}

std::string PipelineCache::GetShaderName(Shader::Stage stage, u64 hash,
                                         std::optional<size_t> perm) {
    if (perm) {
        return fmt::format("{}_{:#018x}_{}", stage, hash, *perm);
    }
    return fmt::format("{}_{:#018x}", stage, hash);
}

void PipelineCache::DumpShader(std::span<const u32> code, u64 hash, Shader::Stage stage,
                               size_t perm_idx, std::string_view ext) {
    if (!EmulatorSettings.IsDumpShaders()) {
        return;
    }

    using namespace Common::FS;
    const auto dump_dir = GetUserPath(PathType::ShaderDir) / "dumps";
    if (!std::filesystem::exists(dump_dir)) {
        std::filesystem::create_directories(dump_dir);
    }
    const auto filename = fmt::format("{}.{}", GetShaderName(stage, hash, perm_idx), ext);
    const auto file = IOFile{dump_dir / filename, FileAccessMode::Create};
    file.WriteSpan(code);
}

std::optional<std::vector<u32>> PipelineCache::GetShaderPatch(u64 hash, Shader::Stage stage,
                                                              size_t perm_idx,
                                                              std::string_view ext) {

    using namespace Common::FS;
    const auto patch_dir = GetUserPath(PathType::ShaderDir) / "patch";
    if (!std::filesystem::exists(patch_dir)) {
        std::filesystem::create_directories(patch_dir);
    }
    const auto filename = fmt::format("{}.{}", GetShaderName(stage, hash, perm_idx), ext);
    const auto filepath = patch_dir / filename;
    if (!std::filesystem::exists(filepath)) {
        return {};
    }
    const auto file = IOFile{patch_dir / filename, FileAccessMode::Read};
    std::vector<u32> code(file.GetSize() / sizeof(u32));
    file.Read(code);
    return code;
}
} // namespace Vulkan

#else
// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <ranges>

#include "common/hash.h"
#include "common/io_file.h"
#include "common/path_util.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "shader_recompiler/backend/spirv/emit_spirv.h"
#include "shader_recompiler/info.h"
#include "shader_recompiler/recompiler.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/cache_storage.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_serialization.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"

namespace Vulkan {

using Shader::LogicalStage;
using Shader::Output;
using Shader::Stage;

constexpr static auto SpirvVersion1_6 = 0x00010600U;

constexpr static std::array DescriptorHeapSizes = {
    vk::DescriptorPoolSize{vk::DescriptorType::eUniformBuffer, 512},
    vk::DescriptorPoolSize{vk::DescriptorType::eStorageBuffer, 8192},
    vk::DescriptorPoolSize{vk::DescriptorType::eSampledImage, 8192},
    vk::DescriptorPoolSize{vk::DescriptorType::eStorageImage, 1024},
    vk::DescriptorPoolSize{vk::DescriptorType::eSampler, 1024},
};

static u32 MapOutputs(std::span<Shader::OutputMap, 3> outputs, const AmdGpu::VsOutputControl& ctl) {
    u32 num_outputs = 0;

    if (ctl.vs_out_misc_enable) {
        auto& misc_vec = outputs[num_outputs++];
        misc_vec[0] = ctl.use_vtx_point_size ? Output::PointSize : Output::None;
        misc_vec[1] = ctl.use_vtx_edge_flag
                          ? Output::EdgeFlag
                          : (ctl.use_vtx_gs_cut_flag ? Output::GsCutFlag : Output::None);
        misc_vec[2] =
            ctl.use_vtx_kill_flag
                ? Output::KillFlag
                : (ctl.use_vtx_render_target_idx ? Output::RenderTargetIndex : Output::None);
        misc_vec[3] = ctl.use_vtx_viewport_idx ? Output::ViewportIndex : Output::None;
    }

    if (ctl.vs_out_ccdist0_enable) {
        auto& ccdist0 = outputs[num_outputs++];
        ccdist0[0] = ctl.IsClipDistEnabled(0)
                         ? Output::ClipDist0
                         : (ctl.IsCullDistEnabled(0) ? Output::CullDist0 : Output::None);
        ccdist0[1] = ctl.IsClipDistEnabled(1)
                         ? Output::ClipDist1
                         : (ctl.IsCullDistEnabled(1) ? Output::CullDist1 : Output::None);
        ccdist0[2] = ctl.IsClipDistEnabled(2)
                         ? Output::ClipDist2
                         : (ctl.IsCullDistEnabled(2) ? Output::CullDist2 : Output::None);
        ccdist0[3] = ctl.IsClipDistEnabled(3)
                         ? Output::ClipDist3
                         : (ctl.IsCullDistEnabled(3) ? Output::CullDist3 : Output::None);
    }

    if (ctl.vs_out_ccdist1_enable) {
        auto& ccdist1 = outputs[num_outputs++];
        ccdist1[0] = ctl.IsClipDistEnabled(4)
                         ? Output::ClipDist4
                         : (ctl.IsCullDistEnabled(4) ? Output::CullDist4 : Output::None);
        ccdist1[1] = ctl.IsClipDistEnabled(5)
                         ? Output::ClipDist5
                         : (ctl.IsCullDistEnabled(5) ? Output::CullDist5 : Output::None);
        ccdist1[2] = ctl.IsClipDistEnabled(6)
                         ? Output::ClipDist6
                         : (ctl.IsCullDistEnabled(6) ? Output::CullDist6 : Output::None);
        ccdist1[3] = ctl.IsClipDistEnabled(7)
                         ? Output::ClipDist7
                         : (ctl.IsCullDistEnabled(7) ? Output::CullDist7 : Output::None);
    }

    return num_outputs;
}

const Shader::RuntimeInfo& PipelineCache::BuildRuntimeInfo(Stage stage, LogicalStage l_stage) {
    auto& info = runtime_infos[u32(l_stage)];
    const auto& regs = liverpool->regs;
    const auto BuildCommon = [&](const auto& program) {
        info.num_user_data = program.settings.num_user_regs;
        info.num_input_vgprs = program.settings.vgpr_comp_cnt;
        info.num_allocated_vgprs = program.NumVgprs();
        info.fp_denorm_mode32 = program.settings.fp_denorm_mode32;
        info.fp_denorm_mode16_64 = program.settings.fp_denorm_mode64;
        info.fp_round_mode32 = program.settings.fp_round_mode32;
        info.fp_round_mode16_64 = program.settings.fp_round_mode64;
    };
    info.Initialize(stage);
    switch (stage) {
    case Stage::Local: {
        BuildCommon(regs.ls_program);
        Shader::TessellationDataConstantBuffer tess_constants{};
        const auto* hull_info = infos[u32(Shader::LogicalStage::TessellationControl)];
        hull_info->ReadTessConstantBuffer(tess_constants);
        info.ls_info.ls_stride = tess_constants.ls_stride;
        break;
    }
    case Stage::Hull: {
        BuildCommon(regs.hs_program);
        info.hs_info.num_input_control_points = regs.ls_hs_config.hs_input_control_points;
        info.hs_info.num_threads = regs.ls_hs_config.hs_output_control_points;
        info.hs_info.tess_type = regs.tess_config.type;
        info.hs_info.offchip_lds_enable = regs.hs_program.settings.oc_lds_en;

        // We need to initialize most hs_info fields after finding the V# with tess constants
        break;
    }
    case Stage::Export: {
        BuildCommon(regs.es_program);
        info.es_info.vertex_data_size = regs.vgt_esgs_ring_itemsize;
        if (l_stage == LogicalStage::TessellationEval) {
            info.es_vs_info.tess_type = regs.tess_config.type;
            info.es_vs_info.tess_topology = regs.tess_config.topology;
            info.es_vs_info.tess_partitioning = regs.tess_config.partitioning;
        }
        break;
    }
    case Stage::Vertex: {
        BuildCommon(regs.vs_program);
        info.vs_info.user_clip_plane_mask = regs.clipper_control.user_clip_plane_enable;
        info.vs_info.step_rate_0 = regs.vgt_instance_step_rate_0;
        info.vs_info.step_rate_1 = regs.vgt_instance_step_rate_1;
        info.vs_info.num_outputs = MapOutputs(info.vs_info.outputs, regs.vs_output_control);
        info.vs_info.emulate_depth_negative_one_to_one =
            !instance.IsDepthClipControlSupported() &&
            regs.clipper_control.clip_space == AmdGpu::ClipSpace::MinusWToW;
        info.vs_info.tess_emulated_primitive =
            regs.primitive_type == AmdGpu::PrimitiveType::RectList ||
            regs.primitive_type == AmdGpu::PrimitiveType::QuadList;
        info.vs_info.clip_disable = regs.IsClipDisabled();
        if (l_stage == LogicalStage::TessellationEval) {
            info.es_vs_info.tess_type = regs.tess_config.type;
            info.es_vs_info.tess_topology = regs.tess_config.topology;
            info.es_vs_info.tess_partitioning = regs.tess_config.partitioning;
        }
        break;
    }
    case Stage::Geometry: {
        BuildCommon(regs.gs_program);
        auto& gs_info = info.gs_info;
        gs_info.num_outputs = MapOutputs(gs_info.outputs, regs.vs_output_control);
        gs_info.output_vertices = regs.vgt_gs_max_vert_out;
        gs_info.num_invocations =
            regs.vgt_gs_instance_cnt.IsEnabled() ? regs.vgt_gs_instance_cnt.count : 1;
        if (regs.stage_enable.raw == AmdGpu::ShaderStageEnable::LsHsEsGs) {
            gs_info.in_primitive = [&]() {
                switch (regs.tess_config.topology) {
                case AmdGpu::TessellationTopology::Point:
                    return AmdGpu::PrimitiveType::PointList;
                case AmdGpu::TessellationTopology::Line:
                    return AmdGpu::PrimitiveType::LineList;
                case AmdGpu::TessellationTopology::TriangleCw:
                case AmdGpu::TessellationTopology::TriangleCcw:
                    return AmdGpu::PrimitiveType::TriangleList;
                default:
                    UNREACHABLE();
                }
            }();
        } else {
            gs_info.in_primitive = regs.primitive_type;
        }
        for (u32 stream_id = 0; stream_id < Shader::GsMaxOutputStreams; ++stream_id) {
            gs_info.out_primitive[stream_id] =
                regs.vgt_gs_out_prim_type.GetPrimitiveType(stream_id);
        }
        gs_info.in_vertex_data_size = regs.vgt_esgs_ring_itemsize;
        gs_info.out_vertex_data_size = regs.vgt_gs_vert_itemsize[0];
        gs_info.mode = regs.vgt_gs_mode.mode;
        const auto params_vc = AmdGpu::GetParams(regs.vs_program);
        gs_info.vs_copy = params_vc.code;
        gs_info.vs_copy_hash = params_vc.hash;
        DumpShader(gs_info.vs_copy, gs_info.vs_copy_hash, Shader::Stage::Vertex, 0, "copy.bin");
        break;
    }
    case Stage::Fragment: {
        BuildCommon(regs.ps_program);
        info.fs_info.en_flags = regs.ps_input_ena;
        info.fs_info.addr_flags = regs.ps_input_addr;
        info.fs_info.num_inputs = regs.num_interp;
        info.fs_info.z_export_format = regs.z_export_format;
        u8 stencil_ref_export_enable = regs.depth_shader_control.stencil_op_val_export_enable |
                                       regs.depth_shader_control.stencil_test_val_export_enable;
        info.fs_info.mrtz_mask = regs.depth_shader_control.z_export_enable |
                                 (stencil_ref_export_enable << 1) |
                                 (regs.depth_shader_control.mask_export_enable << 2) |
                                 (regs.depth_shader_control.coverage_to_mask_enable << 3);
        const auto& cb0_blend = regs.blend_control[0];
        if (cb0_blend.enable) {
            info.fs_info.dual_source_blending =
                LiverpoolToVK::IsDualSourceBlendFactor(cb0_blend.color_dst_factor) ||
                LiverpoolToVK::IsDualSourceBlendFactor(cb0_blend.color_src_factor);
            if (cb0_blend.separate_alpha_blend) {
                info.fs_info.dual_source_blending |=
                    LiverpoolToVK::IsDualSourceBlendFactor(cb0_blend.alpha_dst_factor) ||
                    LiverpoolToVK::IsDualSourceBlendFactor(cb0_blend.alpha_src_factor);
            }
        } else {
            info.fs_info.dual_source_blending = false;
        }
        const auto& ps_inputs = regs.ps_inputs;
        for (u32 i = 0; i < regs.num_interp; i++) {
            info.fs_info.inputs[i] = {
                .param_index = u8(ps_inputs[i].input_offset),
                .is_default = bool(ps_inputs[i].use_default),
                .is_flat = bool(ps_inputs[i].flat_shade),
                .default_value = u8(ps_inputs[i].default_value),
            };
        }
        info.fs_info.mrt_remap = Shader::BuildMrtRemap(regs);
        for (u32 i = 0; i < Shader::MaxColorBuffers; i++) {
            info.fs_info.color_buffers[i] = graphics_key.color_buffers[i];
        }
        // Lowered user clip planes ride the same emulation path as guest-exported distances, so
        // the fragment side arms whenever the hardware vertex stage lowers them, keeping its input
        // locations in sync with the shifted vertex outputs.
        const bool lowers_user_clip_planes =
            regs.clipper_control.user_clip_plane_enable &&
            !regs.stage_enable.IsStageEnabled(static_cast<u32>(Stage::Geometry));
        info.fs_info.clip_distance_emulation =
            ((regs.vs_output_control.clip_distance_enable &&
              !regs.stage_enable.IsStageEnabled(static_cast<u32>(Stage::Local))) ||
             lowers_user_clip_planes) &&
            profile.needs_clip_distance_emulation;
        break;
    }
    case Stage::Compute: {
        const auto& cs_pgm = liverpool->GetCsRegs();
        info.num_user_data = cs_pgm.settings.num_user_regs;
        info.num_allocated_vgprs = cs_pgm.settings.num_vgprs * 4;
        info.cs_info.workgroup_size = {cs_pgm.num_thread_x.full, cs_pgm.num_thread_y.full,
                                       cs_pgm.num_thread_z.full};
        info.cs_info.tgid_enable = {cs_pgm.IsTgidEnabled(0), cs_pgm.IsTgidEnabled(1),
                                    cs_pgm.IsTgidEnabled(2)};
        info.cs_info.shared_memory_size = cs_pgm.SharedMemSize();
        break;
    }
    default:
        break;
    }
    return info;
}

PipelineCache::PipelineCache(const Instance& instance_, Scheduler& scheduler_,
                             AmdGpu::Liverpool* liverpool_)
    : instance{instance_}, scheduler{scheduler_}, liverpool{liverpool_},
      desc_heap{instance, scheduler.GetMasterSemaphore(), DescriptorHeapSizes} {
    const auto& vk12_props = instance.GetVk12Properties();
    profile = Shader::Profile{
        .max_viewport_width = instance.GetMaxViewportWidth(),
        .max_viewport_height = instance.GetMaxViewportHeight(),
        .max_shared_memory_size = instance.MaxComputeSharedMemorySize(),
        .supported_spirv = SpirvVersion1_6,
        .subgroup_size = instance.SubgroupSize(),
        .support_int8 = instance.IsShaderInt8Supported(),
        .support_int16 = instance.IsShaderInt16Supported(),
        .support_int64 = instance.IsShaderInt64Supported(),
        .support_float16 = instance.IsShaderFloat16Supported(),
        .support_float64 = instance.IsShaderFloat64Supported(),
        .supports_denorm_behavior_independence =
            vk12_props.denormBehaviorIndependence != vk::ShaderFloatControlsIndependence::eNone,
        .supports_rounding_mode_independence =
            vk12_props.roundingModeIndependence != vk::ShaderFloatControlsIndependence::eNone,
        .support_fp16_denorm_preserve = bool(vk12_props.shaderDenormPreserveFloat16),
        .support_fp16_denorm_flush = bool(vk12_props.shaderDenormFlushToZeroFloat16),
        .support_fp16_round_to_zero = bool(vk12_props.shaderRoundingModeRTZFloat16),
        .support_fp32_denorm_preserve = bool(vk12_props.shaderDenormPreserveFloat32),
        .support_fp32_denorm_flush = bool(vk12_props.shaderDenormFlushToZeroFloat32),
        .support_fp32_round_to_zero = bool(vk12_props.shaderRoundingModeRTZFloat32),
        .support_fp64_denorm_preserve = bool(vk12_props.shaderDenormPreserveFloat64),
        .support_fp64_denorm_flush = bool(vk12_props.shaderDenormFlushToZeroFloat64),
        .support_fp64_round_to_zero = bool(vk12_props.shaderRoundingModeRTZFloat64),
        .support_fp16_signed_zero_inf_nan_preserve =
            bool(vk12_props.shaderSignedZeroInfNanPreserveFloat16),
        .support_fp32_signed_zero_inf_nan_preserve =
            bool(vk12_props.shaderSignedZeroInfNanPreserveFloat32),
        .support_fp64_signed_zero_inf_nan_preserve =
            bool(vk12_props.shaderSignedZeroInfNanPreserveFloat64),
        .supports_image_load_store_lod = instance_.IsImageLoadStoreLodSupported(),
        .supports_native_cube_calc = instance_.IsAmdGcnShaderSupported(),
        .supports_trinary_minmax = instance_.IsAmdShaderTrinaryMinMaxSupported(),
        .supports_buffer_fp32_atomic_min_max =
            instance_.IsShaderAtomicFloatBuffer32MinMaxSupported(),
        .supports_image_fp32_atomic_min_max = instance_.IsShaderAtomicFloatImage32MinMaxSupported(),
        .supports_buffer_int64_atomics = instance_.IsBufferInt64AtomicsSupported(),
        .supports_shared_int64_atomics = instance_.IsSharedInt64AtomicsSupported(),
        .supports_workgroup_explicit_memory_layout =
            instance_.IsWorkgroupMemoryExplicitLayoutSupported(),
        .supports_amd_shader_explicit_vertex_parameter =
            instance_.IsAmdShaderExplicitVertexParameterSupported(),
        .supports_fragment_shader_barycentric = instance_.IsFragmentShaderBarycentricSupported(),
        .needs_manual_interpolation = instance.IsFragmentShaderBarycentricSupported() &&
                                      instance.GetDriverID() == vk::DriverId::eNvidiaProprietary,
        .needs_lds_barriers = !instance.IsSubgroupSize64Supported(),
        .needs_buffer_offsets = instance.StorageMinAlignment() > 4,
        .needs_unorm_fixup = instance.GetDriverID() == vk::DriverId::eMesaKosmickrisp,
        .needs_clip_distance_emulation = instance.GetDriverID() == vk::DriverId::eNvidiaProprietary,
        .supports_shader_stencil_export = instance_.IsShaderStencilExportSupported(),
    };
    WarmUp();

    #ifdef __SWITCH__
    (void)lift_session_phase("vk_pipeline_cache","createPipelineCacheUnique");
    #endif
    auto [cache_result, cache] = instance.GetDevice().createPipelineCacheUnique({});
    #ifdef __SWITCH__
    if (cache_result != vk::Result::eSuccess) (void)lift_session_failure("vk_pipeline_cache","createPipelineCacheUnique",static_cast<int32_t>(cache_result),0,-1,0);
    #endif
    ASSERT_MSG(cache_result == vk::Result::eSuccess, "Failed to create pipeline cache: {}",
               vk::to_string(cache_result));
    pipeline_cache = std::move(cache);
    RegisterSharedPipelineCache(instance.GetDevice(), *pipeline_cache);
#if defined(T8_LATE_PIPELINES) && T8_LATE_PIPELINES
    AcquirePipeBuildPool();
#endif
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
    AcquireGpPermCache(this);
#endif
}

PipelineCache::~PipelineCache() {
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
    ReleaseGpPermCache(this);
#endif
#if defined(T8_LATE_PIPELINES) && T8_LATE_PIPELINES
    ReleasePipeBuildPool();
#endif
    UnregisterSharedPipelineCache(instance.GetDevice(), *pipeline_cache);
}

const GraphicsPipeline* PipelineCache::GetGraphicsPipeline() {
    T8_CP_PROF_SCOPE(PipelineCache_GetGraphicsPipeline);
    const u64 regs_gen = liverpool->GetGraphicsPipelineGen();
    const u64 rp_gen = scheduler.GetRenderPassGeneration();
    const u64 epoch = graphics_cache_epoch.load(std::memory_order_acquire);
    if (cached_graphics.valid && cached_graphics.regs_gen == regs_gen &&
        cached_graphics.render_pass_gen == rp_gen && cached_graphics.cache_epoch == epoch) {
#ifdef ME1_F1_SH_GEN_VERIFY
        F1ShGenVerifyCountHit();
#endif
#ifdef LIFT_PC_SAMPLER
        gen_hit.fetch_add(1, std::memory_order_relaxed);
#endif
        ++graphics_cache_stats.hits;
#ifdef ME1_F1_SH_GEN
        for (const Shader::Info* c_info : cached_graphics.stages) {
            if (!c_info) {
                continue;
            }
            if (const auto* pgm = liverpool->regs.ProgramForStage(static_cast<u32>(c_info->stage))) {
                auto* info = const_cast<Shader::Info*>(c_info);
                info->user_data = pgm->user_data;
                info->RefreshFlatBuf();
            }
        }
#endif
        return cached_graphics.pipeline;
    }
#ifdef LIFT_PC_SAMPLER
    gen_miss.fetch_add(1, std::memory_order_relaxed);
#endif
    ++graphics_cache_stats.misses;

#ifdef ME1_F1_SH_GEN_VERIFY
    GraphicsPipelineKey f1_verify_prev_key{};
    const bool f1_verify_would_skip = F1ShGenVerifyCheckWouldSkip(
        this, cached_graphics.valid, cached_graphics.regs_gen, cached_graphics.render_pass_gen,
        cached_graphics.cache_epoch, regs_gen, rp_gen, epoch, f1_verify_prev_key);
    const bool f1_verify_refresh_ok = RefreshGraphicsKey();
    F1ShGenVerifyAfterRefresh(f1_verify_would_skip, f1_verify_refresh_ok, f1_verify_prev_key,
                               graphics_key);
    if (!f1_verify_refresh_ok) {
        cached_graphics.Invalidate();
        return nullptr;
    }
#else
    if (!RefreshGraphicsKey()) {
        cached_graphics.Invalidate();
        return nullptr;
    }
#endif
    const auto pipeline_hash = std::hash<GraphicsPipelineKey>{}(graphics_key);
#ifdef __SWITCH__
    t33_graphics(pipeline_hash);
#endif
    auto it = graphics_pipelines.find(graphics_key, pipeline_hash);
    if (it == graphics_pipelines.end()) {
        LOG_INFO(Render_Vulkan, "Compiling graphics pipeline {:#x}", pipeline_hash);

        GraphicsPipeline::SerializationSupport sdata{};
        std::unique_ptr<GraphicsPipeline> pipeline;
        {
            T3985::CauseScope cause_pipe{T3985::Causes::Instance().pipe_compile};
#if defined(T8_LATE_PIPELINES) && T8_LATE_PIPELINES
            pipeline = RunPipeBuildWait([&] {
                return std::make_unique<GraphicsPipeline>(
                    instance, scheduler, desc_heap, profile, graphics_key, *pipeline_cache, infos,
                    runtime_infos, fetch_shader, modules, sdata, false);
            });
#else
            pipeline = std::make_unique<GraphicsPipeline>(
                instance, scheduler, desc_heap, profile, graphics_key, *pipeline_cache, infos,
                runtime_infos, fetch_shader, modules, sdata, false);
#endif
        }
        it = graphics_pipelines.emplace(graphics_key, std::move(pipeline)).first;

        RegisterPipelineData(graphics_key, pipeline_hash, sdata);
        ++num_new_pipelines;
        T521::pipelines.fetch_add(1,std::memory_order_relaxed);

        if (EmulatorSettings.IsShaderCollect()) {
            for (auto stage = 0; stage < MaxShaderStages; ++stage) {
                if (infos[stage]) {
                    auto& m = modules[stage];
                    module_related_pipelines[m].emplace_back(graphics_key);
                }
            }
        }
        fetch_shader.reset();
    }
    const GraphicsPipeline* result = it->second.get();
#ifdef LIFT_PC_SAMPLER
    if (cached_graphics.valid && cached_graphics.pipeline == result) {
        gen_miss_same_pipe.fetch_add(1, std::memory_order_relaxed);
    }
#endif
    cached_graphics.stages = infos;
    cached_graphics.pipeline = result;
    cached_graphics.regs_gen = regs_gen;
    cached_graphics.render_pass_gen = rp_gen;
    cached_graphics.cache_epoch = epoch;
    cached_graphics.valid = true;
#ifdef ME1_F1_SH_GEN_VERIFY
    F1ShGenVerifyCommitCached(this, graphics_key);
#endif
    return result;
}

const ComputePipeline* PipelineCache::GetComputePipeline() {
    T8_CP_PROF_SCOPE(PipelineCache_GetComputePipeline);
    if (!RefreshComputeKey()) {
        return nullptr;
    }
#ifdef __SWITCH__
    t33_compute(std::hash<ComputePipelineKey>{}(compute_key));
#endif
    const auto [it, is_new] = compute_pipelines.try_emplace(compute_key);
    if (is_new) {
        const auto pipeline_hash = std::hash<ComputePipelineKey>{}(compute_key);
        LOG_INFO(Render_Vulkan, "Compiling compute pipeline {:#x}", pipeline_hash);

        ComputePipeline::SerializationSupport sdata{};
        {
            T3985::CauseScope cause_pipe{T3985::Causes::Instance().pipe_compile};
#if defined(T8_LATE_PIPELINES) && T8_LATE_PIPELINES
            it.value() = RunPipeBuildWait([&] {
                return std::make_unique<ComputePipeline>(instance, scheduler, desc_heap, profile,
                                                         *pipeline_cache, compute_key, *infos[0],
                                                         modules[0], sdata, false);
            });
#else
            it.value() = std::make_unique<ComputePipeline>(instance, scheduler, desc_heap, profile,
                                                           *pipeline_cache, compute_key, *infos[0],
                                                           modules[0], sdata, false);
#endif
        }
        RegisterPipelineData(compute_key, sdata);
        ++num_new_pipelines;
        T521::pipelines.fetch_add(1,std::memory_order_relaxed);

        if (EmulatorSettings.IsShaderCollect()) {
            auto& m = modules[0];
            module_related_pipelines[m].emplace_back(compute_key);
        }
    }
    return it->second.get();
}

bool PipelineCache::RefreshGraphicsKey() {
    T8_CP_PROF_SCOPE(PipelineCache_RefreshGraphicsKey);
    std::memset(&graphics_key, 0, sizeof(GraphicsPipelineKey));
    const auto& regs = liverpool->regs;
    auto& key = graphics_key;

    const bool db_enabled = regs.depth_buffer.DepthValid() || regs.depth_buffer.StencilValid();

    key.z_format = regs.depth_buffer.DepthValid() ? regs.depth_buffer.z_info.format
                                                  : AmdGpu::DepthBuffer::ZFormat::Invalid;
    key.stencil_format = regs.depth_buffer.StencilValid()
                             ? regs.depth_buffer.stencil_info.format
                             : AmdGpu::DepthBuffer::StencilFormat::Invalid;
    key.depth_clamp_enable = !regs.depth_render_override.disable_viewport_clamp;
    key.depth_clip_enable = regs.clipper_control.ZclipEnable();
    key.clip_space = regs.clipper_control.clip_space;
    key.provoking_vtx_last = regs.polygon_control.provoking_vtx_last;
    key.prim_type = regs.primitive_type;
    key.polygon_mode = regs.polygon_control.PolyMode();
    key.patch_control_points =
        regs.stage_enable.hs_en ? regs.ls_hs_config.hs_input_control_points : 0;
    key.logic_op = regs.color_control.rop3;
    key.depth_samples = db_enabled ? regs.depth_buffer.NumSamples() : 1;
    key.num_samples = key.depth_samples;
    key.cb_shader_mask = regs.color_shader_mask;

    const bool skip_cb_binding =
        regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Disable;

    // First pass to fill render target information needed by shader recompiler
    const auto mrt_remap = Shader::BuildMrtRemap(regs);
    for (u32 slot = 0; slot < 8 && !skip_cb_binding; ++slot) {
        const u32 cb = mrt_remap[slot];
        if (cb >= 8) continue;
        const auto& col_buf = regs.color_buffers[cb];
        if (!col_buf || !regs.color_target_mask.GetMask(cb)) {
            // No attachment bound or writing to it is disabled.
            continue;
        }

        // Fill color target information
        auto& color_buffer = key.color_buffers[cb];
        color_buffer.data_format = col_buf.GetDataFmt();
        color_buffer.num_format = col_buf.GetNumberFmt();
        color_buffer.num_conversion = col_buf.GetNumberConversion();
        color_buffer.export_format = regs.color_export_format.GetFormat(slot);
        color_buffer.swizzle = col_buf.Swizzle();
    }

    // Compile and bind shader stages
    if (!RefreshGraphicsStages()) {
        return false;
    }

    // Second pass to mask out render targets not written by shader and fill remaining info
    u8 color_samples = 0;
    bool all_color_samples_same = true;
    for (s32 cb = 0; cb < key.num_color_attachments && !skip_cb_binding; ++cb) {
        const auto& col_buf = regs.color_buffers[cb];
        const u32 target_mask = regs.color_target_mask.GetMask(cb);
        if (!col_buf || !target_mask) {
            continue;
        }
        if ((key.mrt_mask & (1u << cb)) == 0) {
            std::memset(&key.color_buffers[cb], 0, sizeof(Shader::PsColorBuffer));
            continue;
        }

        // Fill color blending information
        if (regs.blend_control[cb].enable && !col_buf.info.blend_bypass) {
            key.blend_controls[cb] = regs.blend_control[cb];
        }

        // Apply swizzle to target mask
        key.write_masks[cb] =
            vk::ColorComponentFlags{key.color_buffers[cb].swizzle.ApplyMask(target_mask)};

        // Fill color samples
        const u8 prev_color_samples = std::exchange(color_samples, col_buf.NumSamples());
        all_color_samples_same &= color_samples == prev_color_samples || prev_color_samples == 0;
        key.color_samples[cb] = color_samples;
        key.num_samples = std::max(key.num_samples, color_samples);
    }

    // Force all color samples to match depth samples to avoid unsupported MSAA configuration
    if (color_samples != 0) {
        const bool depth_mismatch = db_enabled && color_samples != key.depth_samples;
        if (!all_color_samples_same && !instance.IsMixedAnySamplesSupported() ||
            all_color_samples_same && depth_mismatch && !instance.IsMixedDepthSamplesSupported()) {
            key.color_samples.fill(key.depth_samples);
            key.num_samples = key.depth_samples;
        }
    }

    return true;
}

bool PipelineCache::RefreshGraphicsStages() {
    T8_CP_PROF_SCOPE(PipelineCache_RefreshGraphicsStages);
    const auto& regs = liverpool->regs;
    auto& key = graphics_key;
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    fetch_shader = std::nullopt;
    P1bStagesScope p1b_scope{regs, key, infos, fetch_shader, graphics_cache_epoch};
#endif

    const auto run_standard = [&]() -> bool {
    fetch_shader = std::nullopt;
    Shader::Backend::Bindings binding{};
    const auto bind_stage = [&](Shader::Stage stage_in, Shader::LogicalStage stage_out) -> bool {
        const auto stage_in_idx = static_cast<u32>(stage_in);
        const auto stage_out_idx = static_cast<u32>(stage_out);
        if (!regs.stage_enable.IsStageEnabled(stage_in_idx)) {
            key.stage_hashes[stage_out_idx] = 0;
            infos[stage_out_idx] = nullptr;
            return false;
        }

        const auto* pgm = regs.ProgramForStage(stage_in_idx);
        if (!pgm || !pgm->Address<u32*>()) {
            key.stage_hashes[stage_out_idx] = 0;
            infos[stage_out_idx] = nullptr;
            return false;
        }

        const auto params = [&] {
            T8_CP_PROF_SCOPE(GP_GetParams);
            return AmdGpu::GetParams(*pgm);
        }();
        std::optional<Shader::Gcn::FetchShaderData> fetch_shader_;
        std::tie(infos[stage_out_idx], modules[stage_out_idx], fetch_shader_,
                 key.stage_hashes[stage_out_idx]) =
            GetProgram(stage_in, stage_out, params, binding);
        if (fetch_shader_) {
            T8_CP_PROF_SCOPE(GP_CopyFetch);
            CP_UPSTREAM_MEASURE(FetchAssign, fetch_shader = fetch_shader_);
        }
        return true;
    };

    infos.fill(nullptr);
    modules.fill(nullptr);

    bind_stage(Stage::Fragment, LogicalStage::Fragment);

    const auto* fs_info = infos[static_cast<u32>(LogicalStage::Fragment)];
    key.mrt_mask = fs_info ? fs_info->mrt_mask : 0u;
    key.num_color_attachments = std::bit_width(key.mrt_mask);

    switch (regs.stage_enable.raw) {
    case AmdGpu::ShaderStageEnable::VgtStages::EsGs:
        if (!instance.IsGeometryStageSupported()) {
            LOG_WARNING(Render_Vulkan, "Geometry shader stage unsupported, skipping");
            return false;
        }
        if (regs.vgt_gs_mode.onchip || regs.vgt_strmout_config.raw) {
            LOG_WARNING(Render_Vulkan, "Geometry shader features unsupported, skipping");
            return false;
        }
        if (!bind_stage(Stage::Export, LogicalStage::Vertex)) {
            return false;
        }
        if (!bind_stage(Stage::Geometry, LogicalStage::Geometry)) {
            return false;
        }
        break;
    case AmdGpu::ShaderStageEnable::VgtStages::LsHs:
        if (!instance.IsTessellationSupported()) {
            return false;
        }
        if (!bind_stage(Stage::Hull, LogicalStage::TessellationControl)) {
            return false;
        }
        if (!bind_stage(Stage::Vertex, LogicalStage::TessellationEval)) {
            return false;
        }
        if (!bind_stage(Stage::Local, LogicalStage::Vertex)) {
            return false;
        }
        break;
    case AmdGpu::ShaderStageEnable::VgtStages::LsHsEsGs:
        if (!instance.IsTessellationSupported()) {
            return false;
        }
        if (!instance.IsGeometryStageSupported()) {
            LOG_WARNING(Render_Vulkan, "Geometry shader stage unsupported, skipping");
            return false;
        }
        if (regs.vgt_gs_mode.onchip || regs.vgt_strmout_config.raw) {
            LOG_WARNING(Render_Vulkan, "Geometry shader features unsupported, skipping");
            return false;
        }
        if (!bind_stage(Stage::Hull, LogicalStage::TessellationControl)) {
            return false;
        }
        if (!bind_stage(Stage::Export, LogicalStage::TessellationEval)) {
            return false;
        }
        if (!bind_stage(Stage::Local, LogicalStage::Vertex)) {
            return false;
        }
        if (!bind_stage(Stage::Geometry, LogicalStage::Geometry)) {
            return false;
        }
        break;
    case AmdGpu::ShaderStageEnable::VgtStages::Vs:
        bind_stage(Stage::Vertex, LogicalStage::Vertex);
        break;
    default:
        UNREACHABLE_MSG("unhandled stage_en: {}", (u32)regs.stage_enable.raw);
    }

    const auto* vs_info = infos[static_cast<u32>(Shader::LogicalStage::Vertex)];
    if (vs_info && fetch_shader && !instance.IsVertexInputDynamicState()) {
        // Without vertex input dynamic state, the pipeline needs to specialize on format.
        // Stride will still be handled outside the pipeline using dynamic state.
        u32 vertex_binding = 0;
        for (const auto& attrib : fetch_shader->attributes) {
            const auto& buffer = attrib.GetSharp(*vs_info);
            ASSERT_MSG(vertex_binding < MaxVertexBufferCount,
                       "Vertex attribute binding count exceeded limit: {} >= {}", vertex_binding,
                       MaxVertexBufferCount);
            key.vertex_buffer_formats[vertex_binding++] =
                Vulkan::LiverpoolToVK::SurfaceFormat(buffer.GetDataFmt(), buffer.GetNumberFmt());
        }
    }

    return true;
    };

#ifdef ME1_ORBIS_RHI_P1B_STAGES_MEMO
    const bool p1b_stg_ok = P1bStgExecute(
        this, regs, key, infos, modules, fetch_shader, runtime_infos, instance,
        graphics_cache_epoch.load(std::memory_order_acquire), run_standard);
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    p1b_scope.ok = p1b_stg_ok;
#endif
    return p1b_stg_ok;
#else
    const bool std_ok = run_standard();
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    p1b_scope.ok = std_ok;
#endif
    return std_ok;
#endif
}

bool PipelineCache::RefreshComputeKey() {
    T8_CP_PROF_SCOPE(PipelineCache_RefreshComputeKey);
    Shader::Backend::Bindings binding{};
    const auto& cs_pgm = liverpool->GetCsRegs();
    const auto cs_params = AmdGpu::GetParams(cs_pgm);
    std::tie(infos[0], modules[0], fetch_shader, compute_key.value) =
        GetProgram(Shader::Stage::Compute, LogicalStage::Compute, cs_params, binding);
    return true;
}

vk::ShaderModule PipelineCache::CompileModule(Shader::Info& info, Shader::RuntimeInfo& runtime_info,
                                              const std::span<const u32>& code, size_t perm_idx,
                                              Shader::Backend::Bindings& binding) {
    T8::Diag::Compiling compiling_scope;
    T3985::CauseScope cause_shader{T3985::Causes::Instance().shader_compile};
    LOG_INFO(Render_Vulkan, "Compiling {} shader {:#x} {}", info.stage, info.pgm_hash,
             perm_idx != 0 ? "(permutation)" : "");
    DumpShader(code, info.pgm_hash, info.stage, perm_idx, "bin");

    std::fprintf(stderr,"T235_TRANSLATE hash=%016llx perm=%zu\n", (unsigned long long)info.pgm_hash, perm_idx);
    const auto ir_program = Shader::TranslateProgram(code, pools, info, runtime_info, profile);
    auto spv = Shader::Backend::SPIRV::EmitSPIRV(profile, runtime_info, ir_program, binding);
    DumpShader(spv, info.pgm_hash, info.stage, perm_idx, "spv");

    vk::ShaderModule module;

    auto patch = GetShaderPatch(info.pgm_hash, info.stage, perm_idx, "spv");
    const bool is_patched = patch && EmulatorSettings.IsPatchShaders();
    if (is_patched) {
        LOG_INFO(Loader, "Loaded patch for {} shader {:#x}", info.stage, info.pgm_hash);
        module = CompileSPV(*patch, instance.GetDevice());
    } else {
        module = CompileSPV(spv, instance.GetDevice());
    }

    RegisterShaderBinary(std::move(spv), info.pgm_hash, perm_idx);

    const auto name = GetShaderName(info.stage, info.pgm_hash, perm_idx);
    Vulkan::SetObjectName(instance.GetDevice(), module, name);
    if (EmulatorSettings.IsShaderCollect()) {
        DebugState.CollectShader(name, info.l_stage, module, spv, code,
                                 patch ? *patch : std::span<const u32>{}, is_patched);
    }
    return module;
}

PipelineCache::Result PipelineCache::GetProgram(Stage stage, LogicalStage l_stage,
                                                const Shader::ShaderParams& params,
                                                Shader::Backend::Bindings& binding) {
    auto runtime_info = [&] {
        T8_CP_PROF_SCOPE(GP_BuildRuntimeInfo);
        return BuildRuntimeInfo(stage, l_stage);
    }();
    auto [it_pgm, new_program] = program_cache.try_emplace(params.hash);
    if (new_program) {
        it_pgm.value() = std::make_unique<Program>(stage, l_stage, params);
        auto& program = it_pgm.value();
        auto start = binding;
        const auto module = CompileModule(program->info, runtime_info, params.code, 0, binding);
        auto spec = [&] {
            T8_CP_PROF_SCOPE(GP_StageSpec);
            return Shader::StageSpecialization(program->info, runtime_info, profile, start);
        }();
        const auto perm_hash = HashCombine(params.hash, 0);

        RegisterShaderMeta(program->info, spec.fetch_shader_data, spec, perm_hash, 0);
        program->AddPermut(module, std::move(spec));
#ifdef LIFT_PC_SAMPLER
        SampleProgram(this, l_stage, &program->info, module, 0);
#endif
        return CP_UPSTREAM_MEASURE(FetchNew, std::make_tuple(&program->info, module, program->modules[0].spec.fetch_shader_data,
                               perm_hash));
    }

    auto& program = it_pgm.value();
    auto& info = program->info;
    info.pgm_base = params.Base(); // Needs to be actualized for inline cbuffer address fixup
    info.user_data = params.user_data;
    {
        T8_CP_PROF_SCOPE(GP_RefreshFlatBuf);
        info.RefreshFlatBuf();
    }
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
    const auto flat = info.FlatUserData();
    const auto base = info.ProgramBase();
    const auto input_binding = binding;
    auto* entry = GpPermSlot(this, program.get(), stage, info, flat);
    if (entry) {
        if (entry->Matches(program.get(), l_stage, runtime_info, binding, base, flat)) {
            CountGpPerm(gp_perm_stats.hits);
#if !defined(T8_GP_PERM_CACHE_VERIFY) || !T8_GP_PERM_CACHE_VERIFY
            binding = entry->output;
            const auto& cached = program->modules[entry->index];
#ifdef LIFT_PC_SAMPLER
            SampleProgram(this, l_stage, &info, cached.module, entry->index);
#endif
            return CP_UPSTREAM_MEASURE(FetchCached, std::make_tuple(&info, cached.module, cached.spec.fetch_shader_data,
                                   HashCombine(params.hash, entry->index)));
#endif
        } else {
            CountGpPerm(gp_perm_stats.misses);
            entry->program = nullptr;
        }
    }
#endif
    auto spec = [&] {
        T8_CP_PROF_SCOPE(GP_StageSpec);
        return Shader::StageSpecialization(info, runtime_info, profile, binding);
    }();

    size_t perm_idx = program->modules.size();
    u64 perm_hash = HashCombine(params.hash, perm_idx);

    vk::ShaderModule module{};

    const auto it = [&] {
        T8_CP_PROF_SCOPE(GP_FindPerm);
        return std::ranges::find(program->modules, spec, &Program::Module::spec);
    }();
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
    const bool found_perm = it != program->modules.end();
    if (!found_perm) {
#else
    if (it == program->modules.end()) {
#endif
        auto new_info = Shader::Info(stage, l_stage, params);
        module = CompileModule(new_info, runtime_info, params.code, perm_idx, binding);

        RegisterShaderMeta(info, spec.fetch_shader_data, spec, perm_hash, perm_idx);
        program->AddPermut(module, std::move(spec));
    } else {
        info.AddBindings(binding);
        module = it->module;
        perm_idx = std::distance(program->modules.begin(), it);
        perm_hash = HashCombine(params.hash, perm_idx);
    }
#if defined(T8_GP_PERM_CACHE) && T8_GP_PERM_CACHE
    if (entry) {
#if defined(T8_GP_PERM_CACHE_VERIFY) && T8_GP_PERM_CACHE_VERIFY
        if (entry->program && (entry->index != perm_idx || entry->output != binding)) {
            CountGpPerm(gp_perm_stats.mismatch);
        }
#endif
        // Cache only successful finds. The compile path advances bindings using new_info.
        if (found_perm) {
            entry->program = program.get();
            entry->logical_stage = l_stage;
            entry->runtime = runtime_info;
            entry->input = input_binding;
            entry->output = binding;
            entry->program_base = base;
            entry->index = perm_idx;
            entry->flat_size = flat.size();
            std::ranges::copy(flat, entry->flat.begin());
        } else {
            entry->program = nullptr;
        }
    }
#endif
#ifdef LIFT_PC_SAMPLER
    SampleProgram(this, l_stage, &info, module, perm_idx);
#endif
    return CP_UPSTREAM_MEASURE(FetchPermutation, std::make_tuple(&program->info, module,
                           program->modules[perm_idx].spec.fetch_shader_data, perm_hash));
}

std::optional<vk::ShaderModule> PipelineCache::ReplaceShader(vk::ShaderModule module,
                                                             std::span<const u32> spv_code) {
    InvalidateGraphicsCache();
    std::optional<vk::ShaderModule> new_module{};
    for (const auto& [_, program] : program_cache) {
        for (auto& m : program->modules) {
            if (m.module == module) {
                const auto& d = instance.GetDevice();
                d.destroyShaderModule(m.module);
                m.module = CompileSPV(spv_code, d);
                new_module = m.module;
            }
        }
    }
    if (module_related_pipelines.contains(module)) {
        auto& pipeline_keys = module_related_pipelines[module];
        for (auto& key : pipeline_keys) {
            if (std::holds_alternative<GraphicsPipelineKey>(key)) {
                auto& graphics_key = std::get<GraphicsPipelineKey>(key);
                graphics_pipelines.erase(graphics_key);
            } else if (std::holds_alternative<ComputePipelineKey>(key)) {
                auto& compute_key = std::get<ComputePipelineKey>(key);
                compute_pipelines.erase(compute_key);
            }
        }
    }
    return new_module;
}

std::string PipelineCache::GetShaderName(Shader::Stage stage, u64 hash,
                                         std::optional<size_t> perm) {
    if (perm) {
        return fmt::format("{}_{:#018x}_{}", stage, hash, *perm);
    }
    return fmt::format("{}_{:#018x}", stage, hash);
}

void PipelineCache::DumpShader(std::span<const u32> code, u64 hash, Shader::Stage stage,
                               size_t perm_idx, std::string_view ext) {
    if (!EmulatorSettings.IsDumpShaders()) {
        return;
    }

    using namespace Common::FS;
    const auto dump_dir = GetUserPath(PathType::ShaderDir) / "dumps";
    if (!std::filesystem::exists(dump_dir)) {
        std::filesystem::create_directories(dump_dir);
    }
    const auto filename = fmt::format("{}.{}", GetShaderName(stage, hash, perm_idx), ext);
    const auto file = IOFile{dump_dir / filename, FileAccessMode::Create};
    file.WriteSpan(code);
}

std::optional<std::vector<u32>> PipelineCache::GetShaderPatch(u64 hash, Shader::Stage stage,
                                                              size_t perm_idx,
                                                              std::string_view ext) {

    using namespace Common::FS;
    const auto patch_dir = GetUserPath(PathType::ShaderDir) / "patch";
    if (!std::filesystem::exists(patch_dir)) {
        std::filesystem::create_directories(patch_dir);
    }
    const auto filename = fmt::format("{}.{}", GetShaderName(stage, hash, perm_idx), ext);
    const auto filepath = patch_dir / filename;
    if (!std::filesystem::exists(filepath)) {
        return {};
    }
    const auto file = IOFile{patch_dir / filename, FileAccessMode::Read};
    std::vector<u32> code(file.GetSize() / sizeof(u32));
    file.Read(code);
    return code;
}
} // namespace Vulkan

#endif

#include <cstddef>
#include "shader_recompiler/runtime_info.h"
extern "C" {
extern const unsigned long long t462_abi_pipeline_cache[] = {offsetof(Shader::FragmentRuntimeInfo, color_buffers), sizeof(Shader::RuntimeInfo)};
}

extern "C" const unsigned long long runtime_info_abi_sentinel[2] __attribute__((weak, alias("t462_abi_pipeline_cache")));
