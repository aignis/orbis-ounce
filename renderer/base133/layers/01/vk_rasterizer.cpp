#ifdef ME1_CP_UPSTREAM_DIAG
#include <cstdint>

extern "C" bool lift_cp_upstream_diag_active(void);
extern "C" void lift_cp_upstream_diag_add(unsigned id, uint64_t ticks);

namespace {
// IDs match the metric table in lift_session.c.
enum CpUpstreamMetric : unsigned {
    BindingsClear = 10,
    BindingsAppend = 11,
    DrawPrepareState = 18,
    DrawBindPipeline = 19,
    ValidateTsharp = 20,
    TextureL1 = 21,
    TextureSecondPass = 22,
};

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

#define CP_UPSTREAM_SCOPE(id) const CpUpstreamTimer cp_upstream_timer{id}
#define CP_UPSTREAM_MEASURE(id, ...) ([&]() -> decltype(auto) { \
    const CpUpstreamTimer timer{id}; \
    return (__VA_ARGS__); \
}())
#else
#define CP_UPSTREAM_SCOPE(id)
#define CP_UPSTREAM_MEASURE(id, ...) (__VA_ARGS__)
#endif

#ifdef ME1_TUNE_MENU
#include <atomic>
#include <cstdint>
namespace {
struct Me1TuneResTrack {
    std::atomic<uint32_t> rt_w{0};
    std::atomic<uint32_t> rt_h{0};
    std::atomic<uint32_t> vp_w{0};
    std::atomic<uint32_t> vp_h{0};
    void record_rt(uint32_t w, uint32_t h) {
        const uint64_t area = static_cast<uint64_t>(w) * h;
        const uint64_t cur = static_cast<uint64_t>(rt_w.load(std::memory_order_relaxed)) *
                             rt_h.load(std::memory_order_relaxed);
        if (area > cur) {
            rt_w.store(w, std::memory_order_relaxed);
            rt_h.store(h, std::memory_order_relaxed);
        }
    }
    void record_vp(uint32_t w, uint32_t h) {
        const uint64_t area = static_cast<uint64_t>(w) * h;
        const uint64_t cur = static_cast<uint64_t>(vp_w.load(std::memory_order_relaxed)) *
                             vp_h.load(std::memory_order_relaxed);
        if (area > cur) {
            vp_w.store(w, std::memory_order_relaxed);
            vp_h.store(h, std::memory_order_relaxed);
        }
    }
} g_me1_tune_res;
} // namespace

extern "C" void me1_tune_get_frame_resolution(uint32_t* rt_w, uint32_t* rt_h, uint32_t* vp_w, uint32_t* vp_h) {
    if (rt_w) *rt_w = g_me1_tune_res.rt_w.exchange(0, std::memory_order_relaxed);
    if (rt_h) *rt_h = g_me1_tune_res.rt_h.exchange(0, std::memory_order_relaxed);
    if (vp_w) *vp_w = g_me1_tune_res.vp_w.exchange(0, std::memory_order_relaxed);
    if (vp_h) *vp_h = g_me1_tune_res.vp_h.exchange(0, std::memory_order_relaxed);
}
#endif

#include "t3018_profile.h"
#include "video_core/renderer_vulkan/renderer_object_diagnostics.h"
#include "common/elf_info.h"
#include "video_core/renderer_vulkan/submit_draw_config.h"
#include "candidate115.h"
#include "t1285_snapshot.h"
#include "t633_resolution_measure.h"
#include <cstdint>
#include "barrier115.h"
#include "capture116.h"
#if defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS
#include <cstdio>
#include <cstddef>
#include <functional>
#include <memory>
#include "ue3_native_depth_pass.h"
extern "C" __attribute__((weak)) void lift_session_log_line(const char* line);
#endif
#if defined(ME1_DEPTH_TO_R32_PASS) && ME1_DEPTH_TO_R32_PASS
#include "me1_depth_to_r32_pass.h"
#endif
#include "commands116.h"
namespace Vulkan { class Scheduler; void T577Mark(Scheduler&, uint64_t, uint64_t); void T577Draw(Scheduler&,uint64_t); }
#include "t8_diag_switches.h"
extern "C" void t537_work(int);
#include "t487_gpu_passes.h"
#include "t8_frame_profile.h"
#include "t8_cp_scope_prof.h"
#include <atomic>
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <tuple>
#include "shader_recompiler/info.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/texture_cache/image_view.h"
#elif defined(ME1_ORBIS_RHI_P1B_BINDTEX_MEMO)
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include "shader_recompiler/info.h"
#include "video_core/texture_cache/image_view.h"
#endif
#ifdef T8_OCCLUSION_QUERY
#include "../10/t8_occlusion_query.h"
#endif
#ifdef ME1_ORBIS_RHI_P1B_STAGES_MEMO
extern "C" void orbis_rhi_p1b_stg_bump_epoch() noexcept;
#endif

namespace {
std::atomic<u64> g_t8_draws{0};
} // namespace

#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
#include <memory>
#include "video_core/renderer_vulkan/vk_occlusion.h"
namespace Vulkan {
static std::unique_ptr<OcclusionCounter> s_occlusion;
} // namespace Vulkan
namespace {
constexpr u32 DbCountControl = 0xA001;
} // namespace
#endif

extern "C" u64 t8_take_draw_count(void) {
    return g_t8_draws.exchange(0, std::memory_order_relaxed);
}

#ifdef ME1_ORBIS_RHI_P1B_MEASURE
namespace {
struct P1bRastKey128 {
    std::uint64_t lo{};
    std::uint64_t hi{};
    bool operator==(const P1bRastKey128&) const = default;
};

struct P1bRastHash128 {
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

    [[nodiscard]] P1bRastKey128 Finish() const noexcept {
        return {lo ^ (lo >> 33), hi ^ (hi >> 29)};
    }
};

struct P1bRastCache64 {
    enum class Result : std::uint8_t { Miss, Hit1, Hit64, EpochMiss };
    struct Entry {
        P1bRastKey128 key{};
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

    Result Lookup(const P1bRastKey128& key, std::uint64_t epoch) noexcept {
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

struct P1bRastStats {
    std::atomic<std::uint64_t> calls{0};
    std::atomic<std::uint64_t> eligible{0};
    std::atomic<std::uint64_t> hit1{0};
    std::atomic<std::uint64_t> hit64{0};
    std::atomic<std::uint64_t> epoch_miss{0};
    std::atomic<std::uint64_t> ticks_total{0};
    std::atomic<std::uint64_t> ticks_hit64{0};
    std::atomic<std::uint64_t> ticks_key{0};
};

std::atomic<std::uint64_t> g_p1b_bc_epoch{1};
P1bRastStats g_p1b_buf_stats{};
P1bRastCache64 g_p1b_buf_cache{};

P1bRastStats g_p1b_tex_stats{};
std::atomic<std::uint64_t> g_p1b_tsharp_hit64{0};
std::atomic<std::uint64_t> g_p1b_ssharp_hit64{0};
P1bRastCache64 g_p1b_tex_cache{};
P1bRastCache64 g_p1b_tsharp_cache{};
P1bRastCache64 g_p1b_ssharp_cache{};

void P1bBumpBcEpoch() noexcept {
    g_p1b_bc_epoch.fetch_add(1, std::memory_order_relaxed);
}

void P1bRecordLookup(P1bRastStats& stats, P1bRastCache64::Result res,
                     std::uint64_t ticks_body) noexcept {
    switch (res) {
    case P1bRastCache64::Result::Hit1:
        stats.hit1.fetch_add(1, std::memory_order_relaxed);
        [[fallthrough]];
    case P1bRastCache64::Result::Hit64:
        stats.hit64.fetch_add(1, std::memory_order_relaxed);
        stats.ticks_hit64.fetch_add(ticks_body, std::memory_order_relaxed);
        break;
    case P1bRastCache64::Result::EpochMiss:
        stats.epoch_miss.fetch_add(1, std::memory_order_relaxed);
        break;
    case P1bRastCache64::Result::Miss:
        break;
    }
}

void P1bTakeStats(P1bRastStats& stats, std::uint64_t* calls, std::uint64_t* eligible,
                  std::uint64_t* hit1, std::uint64_t* hit64, std::uint64_t* epoch_miss,
                  std::uint64_t* ns_total, std::uint64_t* ns_hit64,
                  std::uint64_t* ns_key) noexcept {
    *calls = stats.calls.exchange(0, std::memory_order_relaxed);
    *eligible = stats.eligible.exchange(0, std::memory_order_relaxed);
    *hit1 = stats.hit1.exchange(0, std::memory_order_relaxed);
    *hit64 = stats.hit64.exchange(0, std::memory_order_relaxed);
    *epoch_miss = stats.epoch_miss.exchange(0, std::memory_order_relaxed);
    *ns_total = T8::CpProf::TicksToNs(stats.ticks_total.exchange(0, std::memory_order_relaxed));
    *ns_hit64 = T8::CpProf::TicksToNs(stats.ticks_hit64.exchange(0, std::memory_order_relaxed));
    *ns_key = T8::CpProf::TicksToNs(stats.ticks_key.exchange(0, std::memory_order_relaxed));
}

template <typename StageT, typename RegsT, typename BindingsT>
void P1bMeasureBindBuffers(const StageT& stage, const RegsT& regs, const BindingsT& buffer_bindings,
                           std::uint64_t ticks_body) noexcept {
    g_p1b_buf_stats.calls.fetch_add(1, std::memory_order_relaxed);
    g_p1b_buf_stats.ticks_total.fetch_add(ticks_body, std::memory_order_relaxed);

    bool eligible = true;
    for (const auto& desc : stage.buffers) {
        if (desc.is_written || desc.buffer_type == Shader::BufferType::SharedMemory) {
            eligible = false;
            break;
        }
    }
    if (!eligible) {
        g_p1b_buf_cache.ResetHit1();
        return;
    }

    g_p1b_buf_stats.eligible.fetch_add(1, std::memory_order_relaxed);

    const std::uint64_t tk0 = T8::CpProf::ReadTicks();
    P1bRastHash128 h;
    h.MixU64(stage.pgm_hash);
    h.MixU32(static_cast<std::uint32_t>(stage.buffers.size()));
    bool has_flatbuf = false;
    bool has_clip_planes = false;
    for (std::size_t i = 0; i < stage.buffers.size(); ++i) {
        const auto& desc = stage.buffers[i];
        const auto vsharp = desc.GetSharp(stage);
        h.MixBytes(&vsharp, sizeof(vsharp));
        const std::uint64_t sz = (i < buffer_bindings.size())
                                     ? static_cast<std::uint64_t>(std::get<2>(buffer_bindings[i]))
                                     : static_cast<std::uint64_t>(vsharp.GetSize());
        h.MixU64(sz);
        h.MixU32(static_cast<std::uint32_t>(desc.buffer_type) | (desc.is_written ? 0x100u : 0u) |
                 (desc.is_formatted ? 0x200u : 0u) | (desc.IsSpecial() ? 0x400u : 0u));
        if (desc.buffer_type == Shader::BufferType::Flatbuf) {
            has_flatbuf = true;
        } else if (desc.buffer_type == Shader::BufferType::ClipPlanes) {
            has_clip_planes = true;
        }
    }
    if (has_flatbuf) {
        const auto flat = stage.FlatUserData();
        h.MixU32(static_cast<std::uint32_t>(flat.size()));
        if (!flat.empty()) {
            h.MixBytes(flat.data(), flat.size() * sizeof(std::uint32_t));
        }
    }
    if (has_clip_planes) {
        const std::uint32_t clip_en = regs.clipper_control.user_clip_plane_enable;
        h.MixU32(clip_en);
        if (clip_en != 0) {
            for (std::size_t i = 0; i < AmdGpu::NUM_CLIP_PLANES; ++i) {
                const auto& plane = regs.clip_user_data[i];
                h.MixU32(plane.data_x);
                h.MixU32(plane.data_y);
                h.MixU32(plane.data_z);
                h.MixU32(plane.data_w);
            }
        }
    }
    const std::uint64_t epoch = g_p1b_bc_epoch.load(std::memory_order_relaxed);
    const auto res = g_p1b_buf_cache.Lookup(h.Finish(), epoch);
    const std::uint64_t tk1 = T8::CpProf::ReadTicks();
    g_p1b_buf_stats.ticks_key.fetch_add(tk1 - tk0, std::memory_order_relaxed);
    P1bRecordLookup(g_p1b_buf_stats, res, ticks_body);
}

template <typename StageT, typename BindingsT, typename TexCacheT>
void P1bMeasureBindTextures(const StageT& stage, std::uint64_t ta_bc_addr,
                            const BindingsT& image_bindings, TexCacheT& texture_cache,
                            std::uint64_t ticks_body) noexcept {
    g_p1b_tex_stats.calls.fetch_add(1, std::memory_order_relaxed);
    g_p1b_tex_stats.ticks_total.fetch_add(ticks_body, std::memory_order_relaxed);

    bool eligible = true;
    for (const auto& image_desc : stage.images) {
        if (image_desc.is_written) {
            eligible = false;
            break;
        }
    }
    if (eligible) {
        for (const auto& b : image_bindings) {
            if (!b.image_id) {
                continue;
            }
            const auto& img = texture_cache.GetImage(b.image_id);
            if (img.binding.is_target || img.binding.needs_rebind) {
                eligible = false;
                break;
            }
        }
    }
    if (!eligible) {
        g_p1b_tex_cache.ResetHit1();
        g_p1b_tsharp_cache.ResetHit1();
        g_p1b_ssharp_cache.ResetHit1();
        return;
    }

    g_p1b_tex_stats.eligible.fetch_add(1, std::memory_order_relaxed);
    const std::uint64_t tc_epoch = texture_cache.GetEpoch();

    const std::uint64_t tk0 = T8::CpProf::ReadTicks();
    P1bRastHash128 h_t;
    P1bRastHash128 h_s;
    P1bRastHash128 h_full;
    h_full.MixU64(stage.pgm_hash);
    h_full.MixU32(static_cast<std::uint32_t>(stage.images.size()));
    h_full.MixU32(static_cast<std::uint32_t>(stage.samplers.size()));

    for (const auto& image_desc : stage.images) {
        const auto tsharp = image_desc.GetSharp(stage);
        // Full T# image descriptor: 32 bytes (8 dwords / 4 x u64), never truncated
        const auto tsharp_words = std::bit_cast<std::array<std::uint64_t, 4>>(tsharp);
        static_assert(sizeof(tsharp) == 32 && sizeof(tsharp_words) == 32);
        const VideoCore::ImageViewInfo view_info{tsharp, image_desc};
        h_t.MixBytes(tsharp_words.data(), 32);
        h_t.MixU32(static_cast<std::uint32_t>(image_desc.mip_fallback_mode));
        h_t.MixU32(image_desc.is_written ? 1u : 0u);
        h_t.MixU32(static_cast<std::uint32_t>(view_info.type));
        h_t.MixU32(static_cast<std::uint32_t>(view_info.format));
        h_t.MixU64(static_cast<std::uint64_t>(view_info.range.base.level) |
                   (static_cast<std::uint64_t>(view_info.range.extent.levels) << 16) |
                   (static_cast<std::uint64_t>(view_info.range.base.layer) << 32) |
                   (static_cast<std::uint64_t>(view_info.range.extent.layers) << 48));
        h_t.MixU32(view_info.is_storage ? 1u : 0u);
    }

    for (const auto& sampler : stage.samplers) {
        auto ssharp = sampler.GetSharp(stage);
        if (sampler.associated_image < stage.images.size()) {
            const auto sampled_image = stage.images[sampler.associated_image].GetSharp(stage);
            const auto sampled_format = sampled_image.GetNumberFmt();
            if (sampled_format == AmdGpu::NumberFormat::Uint ||
                sampled_format == AmdGpu::NumberFormat::Sint) {
                ssharp.xy_mag_filter.Assign(AmdGpu::Filter::Point);
                ssharp.xy_min_filter.Assign(AmdGpu::Filter::Point);
                ssharp.mip_filter.Assign(AmdGpu::MipFilter::Point);
                ssharp.max_aniso.Assign(AmdGpu::AnisoRatio::One);
            }
            if (sampler.disable_aniso && sampled_image.base_level == 0 &&
                sampled_image.last_level == 0) {
                ssharp.max_aniso.Assign(AmdGpu::AnisoRatio::One);
            }
        }
        // Full S# sampler descriptor: 16 bytes (4 dwords / 2 x u64), never truncated
        const auto ssharp_words = std::bit_cast<std::array<std::uint64_t, 2>>(ssharp);
        static_assert(sizeof(ssharp) == 16 && sizeof(ssharp_words) == 16);
        h_s.MixBytes(ssharp_words.data(), 16);
        h_s.MixU64(ta_bc_addr);
    }

    const P1bRastKey128 t_key = h_t.Finish();
    const P1bRastKey128 s_key = h_s.Finish();
    h_full.MixU64(t_key.lo);
    h_full.MixU64(t_key.hi);
    h_full.MixU64(s_key.lo);
    h_full.MixU64(s_key.hi);
    const auto res = g_p1b_tex_cache.Lookup(h_full.Finish(), tc_epoch);
    const std::uint64_t tk1 = T8::CpProf::ReadTicks();
    g_p1b_tex_stats.ticks_key.fetch_add(tk1 - tk0, std::memory_order_relaxed);
    P1bRecordLookup(g_p1b_tex_stats, res, ticks_body);

    if (!stage.images.empty()) {
        const auto tres = g_p1b_tsharp_cache.Lookup(t_key, tc_epoch);
        if (tres == P1bRastCache64::Result::Hit1 || tres == P1bRastCache64::Result::Hit64) {
            g_p1b_tsharp_hit64.fetch_add(1, std::memory_order_relaxed);
        }
    }
    if (!stage.samplers.empty()) {
        const auto sres = g_p1b_ssharp_cache.Lookup(s_key, tc_epoch);
        if (sres == P1bRastCache64::Result::Hit1 || sres == P1bRastCache64::Result::Hit64) {
            g_p1b_ssharp_hit64.fetch_add(1, std::memory_order_relaxed);
        }
    }
}
} // namespace

extern "C" void orbis_rhi_p1b_take_tex(std::uint64_t* calls, std::uint64_t* eligible,
                                       std::uint64_t* hit1, std::uint64_t* hit64,
                                       std::uint64_t* epoch_miss, std::uint64_t* tsharp_hit64,
                                       std::uint64_t* ssharp_hit64, std::uint64_t* ns_total,
                                       std::uint64_t* ns_hit64,
                                       std::uint64_t* ns_key) noexcept {
    P1bTakeStats(g_p1b_tex_stats, calls, eligible, hit1, hit64, epoch_miss, ns_total, ns_hit64,
                 ns_key);
    *tsharp_hit64 = g_p1b_tsharp_hit64.exchange(0, std::memory_order_relaxed);
    *ssharp_hit64 = g_p1b_ssharp_hit64.exchange(0, std::memory_order_relaxed);
}

extern "C" void orbis_rhi_p1b_take_buf(std::uint64_t* calls, std::uint64_t* eligible,
                                       std::uint64_t* hit1, std::uint64_t* hit64,
                                       std::uint64_t* epoch_miss, std::uint64_t* ns_total,
                                       std::uint64_t* ns_hit64,
                                       std::uint64_t* ns_key) noexcept {
    P1bTakeStats(g_p1b_buf_stats, calls, eligible, hit1, hit64, epoch_miss, ns_total, ns_hit64,
                 ns_key);
}
#endif
#ifdef T8_DRAW_PIPE
#include <cstring>
#define T8_REGS() (Regs())
#define T8_LAST_CB_EXTENT(cb) (LastCbExtent(cb))
#define T8_LAST_DB_EXTENT() (LastDbExtent())
#define T8_RT_GEN() (RenderTargetGen())
#define T8_DRAIN_DRAW_PIPE(...) DrainDrawPipe(__VA_ARGS__)
#else
#define T8_REGS() (liverpool->regs)
#define T8_LAST_CB_EXTENT(cb) (liverpool->last_cb_extent[cb])
#define T8_LAST_DB_EXTENT() (liverpool->last_db_extent)
#define T8_RT_GEN() (liverpool->GetRenderTargetGen())
#define T8_DRAIN_DRAW_PIPE(...) ((void)0)
#endif
#ifdef LIFT_PC_SAMPLER
#include <array>
#include <cinttypes>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

extern "C" int lift_session_path(char* out, size_t cap, const char* name);

namespace VideoCore {
void ReadRepeatCounters(std::uint64_t (&values)[6]);
}
namespace AmdGpu {
void ReadRegisterRepeatCounters(std::uint64_t (&values)[4]);
}
namespace Vulkan {
void ReadPipelineRepeatCounters(std::uint64_t (&values)[6]);
class GraphicsPipeline;
namespace {
constexpr std::uint64_t RepeatHashSeed = 14695981039346656037ull;
void RepeatHashWord(std::uint64_t& hash, std::uint64_t word) {
    hash = (hash ^ word) * 1099511628211ull;
}

struct DrawRepeatSample {
    const GraphicsPipeline* pipeline{};
    void SampleStages() const;
    ~DrawRepeatSample();
};

std::atomic<std::uint64_t> tex_calls{}, tex_same{};
std::atomic<std::uint64_t> tex_l1_hit{}, tex_l1_miss{}, tex_rebind{};
std::uint64_t texture_bind_sequence{};
} // namespace
} // namespace Vulkan
#endif

#if ME1_ORBIS_RHI_B1_SHADOW
#include <cstdint>
extern "C" {
__attribute__((weak)) void me1_orbis_b1_on_submit_ticket(uint64_t dcb_guest_base, uint64_t ticket);
__attribute__((weak)) void me1_orbis_b1_cp_begin(uint64_t dcb_guest_base, uint64_t ticket, uint64_t completed_gpu_tick);
__attribute__((weak)) void me1_orbis_b1_cp_pm4_draw(uint32_t packet_dw, uint32_t ib_nesting, uint32_t pred_active, uint32_t query_state);
__attribute__((weak)) void me1_orbis_b1_cp_validate_draw(uint64_t ib_addr, uint32_t index_count, uint32_t index_width, uint32_t prim_type, uint32_t num_instances, uint32_t prim_restart, uint32_t vb_count, uint64_t vb0_addr, uint32_t vb0_stride, int32_t vtx_offset, uint32_t inst_offset, uint32_t aliasing_or_gpu_mod, uint64_t current_gpu_tick);
__attribute__((weak)) void me1_orbis_b1_cp_set_extra(uint64_t vb_min_addr, uint64_t vb_max_end, uint32_t dbcc_active);
__attribute__((weak)) void me1_orbis_b1_cp_end(uint64_t dcb_guest_base, uint64_t ticket, uint64_t last_gpu_tick);
__attribute__((weak)) void me1_orbis_b1_update_gpu_tick(uint64_t completed_gpu_tick);
#if ME1_ORBIS_RHI_B1_ACTIVE
#ifndef ME1_ORBIS_B1_PROFILE
#define ME1_ORBIS_B1_PROFILE 2u
#endif
__attribute__((weak)) uint32_t me1_orbis_b1_cp_try_active(
    uint32_t profile, uint32_t prim_type, uint32_t num_instances, uint32_t prim_restart,
    uint32_t vb_count, uint64_t vb0_addr, uint32_t vb0_stride, uint64_t vb_min_addr,
    uint64_t vb_max_end, int32_t vtx_offset, uint32_t inst_offset, uint32_t dbcc_active,
    uint32_t aliasing_or_gpu_mod, uint64_t* out_ib_addr, uint32_t* out_index_count,
    uint32_t* out_index_width);
__attribute__((weak)) void me1_orbis_b1_cp_finish_active(uint32_t ib_ali);
__attribute__((weak)) uint32_t me1_orbis_b1_cp_query_state(void);
__attribute__((weak)) uint32_t me1_orbis_b1_cp_last_matched(void);
__attribute__((weak)) int lift_session_append_profile(const char* data, unsigned long size, int final);
extern "C" void me1_orbis_b2_quota_on_close(void);
#endif
}
#endif
#ifdef ME1_CP_B2_BINDRES_SHADOW
extern "C" uint64_t me1_bc_handle_epoch(void);
#if !ME1_ORBIS_RHI_B1_ACTIVE
extern "C" __attribute__((weak)) int lift_session_append_profile(const char* data, unsigned long size, int final);
#endif
#endif
#if ME1_PASS_MAP
#include <cstdint>
extern "C" void me1_pass_map_set_formats(uint32_t rt_fmt, uint32_t ds_fmt);
extern "C" void me1_pass_map_on_draw(uint32_t query_active);
#endif
#ifdef __SWITCH__
// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/debug.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "core/memory.h"
#include "shader_recompiler/runtime_info.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include <vk_mem_alloc.h>
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_hle.h"
#include "video_core/texture_cache/image_view.h"
#include "video_core/texture_cache/texture_cache.h"

#ifdef MemoryBarrier
#undef MemoryBarrier
#endif

#include "barrier115.h"
#include "capture116.h"
#if defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS
#include <cstdio>
#include <cstddef>
#include <functional>
#include <memory>
#include "ue3_native_depth_pass.h"
extern "C" __attribute__((weak)) void lift_session_log_line(const char* line);
#endif
#if defined(ME1_DEPTH_TO_R32_PASS) && ME1_DEPTH_TO_R32_PASS
#include "me1_depth_to_r32_pass.h"
#endif
#if (ME1_NATIVE_PASS_SHADOW || ME1_NATIVE_PASS_P1_ACTIVE || ME1_NATIVE_PASS_DCB_TOKEN) && NATIVE_PASS_CORE_ENABLED
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include "native_pass_core.h"
#include "native_pass_vk_backend.h"
#include "native_pass_vk_resolver.h"
extern "C" __attribute__((weak)) void lift_session_log_line(const char* line);
#endif
#if defined(ME1_CP_DIFF_BENCH) || defined(ME1_CP_B2_BINDRES_SHADOW)
#include <atomic>
#include <cstdio>
#include <cstring>
#include <vector>
#endif
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
#include <cstdio>
#include <cstring>
#include "ue3_bp_shadow_state.h"
extern "C" {
__attribute__((weak)) void lift_session_log_line(const char* line);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_skip_dcb(void);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_ring_full(void);
__attribute__((weak)) const me1::Ue3BpShadowSlot* ue3_bp_shadow_acquire_slot(uint32_t slot_idx);
__attribute__((weak)) void ue3_bp_shadow_release_slot(uint32_t slot_idx);
__attribute__((weak)) const uint8_t* ue3_bp_shadow_get_cb_blob(void);
}
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
#include <cstdio>
#include <cstring>
#include <vector>
#include "ue3_bp_shadow_state.h"
extern "C" {
__attribute__((weak)) void lift_session_log_line(const char* line);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_ring_full(void);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_fallback_draws(void);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_suppressed(void);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_ldr_suppressed(void);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_dyn_bad_ptr(void);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_dyn_nested(void);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_dyn_seen(uint32_t list_id);
__attribute__((weak)) uint32_t ue3_bp_shadow_get_dyn_mask(void);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_dyn_suppressed(uint32_t list_id);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_dyn_rej_geom(uint32_t list_id);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_dyn_rej_cb_sz(uint32_t list_id);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_dyn_rej_cb_val(uint32_t list_id);
__attribute__((weak)) uint64_t ue3_bp_shadow_get_dyn_rej_unlearned(uint32_t list_id);
__attribute__((weak)) uint32_t ue3_bp_shadow_get_dyn_max_cb_bytes(uint32_t list_id);
__attribute__((weak)) const uint8_t* ue3_bp_shadow_get_cb_blob(void);
__attribute__((weak)) void ue3_bp_shadow_get_blob_stats(uint64_t* wraps, uint64_t* full,
                                                        uint64_t* bytes_total);
__attribute__((weak)) void ue3_bp_shadow_mark_learned(uint32_t list_id, uint64_t policy_ptr,
                                                        uint64_t bss_ptr, uint32_t vb_mask,
                                                        uint32_t cb_vs_mask, uint32_t cb_ps_mask);
__attribute__((weak)) void ue3_bp_shadow_mark_learned_sz(uint32_t list_id, uint64_t policy_ptr,
                                                           uint64_t bss_ptr, uint32_t vb_mask,
                                                           uint32_t cb_vs_mask, uint32_t cb_ps_mask,
                                                           uint64_t cb_vs_min_sz,
                                                           uint64_t cb_ps_min_sz);
__attribute__((weak)) void ue3_bp_shadow_unmark_learned(uint32_t list_id, uint64_t policy_ptr,
                                                          uint64_t bss_ptr);
__attribute__((weak)) void ue3_bp_shadow_quarantine_learned(uint32_t list_id, uint64_t policy_ptr,
                                                              uint64_t bss_ptr);
__attribute__((weak)) void ue3_bp_shadow_invalidate_learned(void);
__attribute__((weak)) const me1::Ue3BpShadowSlot* ue3_bp_shadow_acquire_slot(uint32_t slot_idx);
__attribute__((weak)) void ue3_bp_shadow_release_slot(uint32_t slot_idx);
}
#endif
#ifdef ME1_ISMAPPED_FLAT
#include <atomic>
#include <cstdio>
extern "C" __attribute__((weak)) void lift_session_log_line(const char* line);
#endif
namespace Vulkan {

#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
namespace {
me1::Ue3BpShadowState g_ue3_bp_shadow{};
uint64_t g_ue3_bp_shadow_submits = 0ULL;
bool g_ue3_bp_diag_vb_logged = false;
bool g_ue3_bp_diag_cbvs_logged = false;
bool g_ue3_bp_diag_cbps_logged = false;

inline void Ue3BpFnvU32(uint64_t& h, uint32_t v) noexcept {
    h ^= static_cast<uint64_t>(v);
    h *= 1099511628211ULL;
}

inline void Ue3BpFnvU64(uint64_t& h, uint64_t v) noexcept {
    h ^= v;
    h *= 1099511628211ULL;
}

inline uint32_t Ue3BpFloatBits(float f) noexcept {
    uint32_t v = 0u;
    std::memcpy(&v, &f, sizeof(v));
    return v;
}

me1::Ue3BpShadowKey Ue3BpShadowBuildKey(const GraphicsPipeline* pipeline,
                                        const AmdGpu::Regs& regs,
                                        const Pipeline::DescriptorWrites& set_writes) noexcept {
    constexpr uint64_t kFnvSeed = 14695981039346656037ULL;
    me1::Ue3BpShadowKey out{};
    out.pipe_key = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(pipeline));

    uint64_t rt_ds = kFnvSeed;
    Ue3BpFnvU32(rt_ds,
                static_cast<uint32_t>(regs.color_control.disable_dual_quad) |
                    (static_cast<uint32_t>(regs.color_control.degamma_enable) << 3) |
                    (static_cast<uint32_t>(regs.color_control.mode) << 4) |
                    (static_cast<uint32_t>(regs.color_control.rop3) << 16));
    for (u32 i = 0; i < AmdGpu::NUM_COLOR_BUFFERS; ++i) {
        const auto& cb = regs.color_buffers[i];
        Ue3BpFnvU32(rt_ds, cb.base_address);
        Ue3BpFnvU32(rt_ds, static_cast<uint32_t>(cb.pitch.tile_max) |
                               (static_cast<uint32_t>(cb.pitch.fmask_tile_max) << 16));
        Ue3BpFnvU32(rt_ds, cb.info.raw);
    }
    Ue3BpFnvU32(rt_ds, regs.depth_buffer.z_read_base);
    Ue3BpFnvU32(rt_ds, regs.depth_buffer.z_write_base);
    Ue3BpFnvU32(rt_ds, regs.depth_buffer.stencil_read_base);
    Ue3BpFnvU32(rt_ds, regs.depth_buffer.stencil_write_base);
    Ue3BpFnvU32(rt_ds, static_cast<uint32_t>(regs.depth_buffer.z_info.format));
    Ue3BpFnvU32(rt_ds, static_cast<uint32_t>(regs.depth_buffer.stencil_info.format));
    out.rt_ds_hash = rt_ds;

    uint64_t vp_sc = kFnvSeed;
    const auto& vp0 = regs.viewports[0];
    Ue3BpFnvU32(vp_sc, Ue3BpFloatBits(vp0.xscale));
    Ue3BpFnvU32(vp_sc, Ue3BpFloatBits(vp0.xoffset));
    Ue3BpFnvU32(vp_sc, Ue3BpFloatBits(vp0.yscale));
    Ue3BpFnvU32(vp_sc, Ue3BpFloatBits(vp0.yoffset));
    Ue3BpFnvU32(vp_sc, Ue3BpFloatBits(vp0.zscale));
    Ue3BpFnvU32(vp_sc, Ue3BpFloatBits(vp0.zoffset));
    const auto& vd0 = regs.viewport_depths[0];
    Ue3BpFnvU32(vp_sc, Ue3BpFloatBits(vd0.zmin));
    Ue3BpFnvU32(vp_sc, Ue3BpFloatBits(vd0.zmax));
    Ue3BpFnvU32(vp_sc,
                static_cast<uint32_t>(static_cast<uint16_t>(regs.screen_scissor.top_left_x)) |
                    (static_cast<uint32_t>(static_cast<uint16_t>(regs.screen_scissor.top_left_y))
                     << 16));
    Ue3BpFnvU32(
        vp_sc,
        static_cast<uint32_t>(static_cast<uint16_t>(regs.screen_scissor.bottom_right_x)) |
            (static_cast<uint32_t>(static_cast<uint16_t>(regs.screen_scissor.bottom_right_y))
             << 16));
    Ue3BpFnvU32(vp_sc, static_cast<uint32_t>(regs.window_scissor.top_left_x) |
                           (static_cast<uint32_t>(regs.window_scissor.top_left_y) << 15) |
                           (static_cast<uint32_t>(regs.window_scissor.window_offset_disable) << 30));
    Ue3BpFnvU32(vp_sc, static_cast<uint32_t>(regs.window_scissor.bottom_right_x) |
                           (static_cast<uint32_t>(regs.window_scissor.bottom_right_y) << 16));
    Ue3BpFnvU32(vp_sc, static_cast<uint32_t>(regs.generic_scissor.top_left_x) |
                           (static_cast<uint32_t>(regs.generic_scissor.top_left_y) << 15) |
                           (static_cast<uint32_t>(regs.generic_scissor.window_offset_disable) << 30));
    Ue3BpFnvU32(vp_sc, static_cast<uint32_t>(regs.generic_scissor.bottom_right_x) |
                           (static_cast<uint32_t>(regs.generic_scissor.bottom_right_y) << 16));
    out.vp_sc_hash = vp_sc;

    out.cull_key = (static_cast<uint32_t>(regs.polygon_control.cull_front) & 1u) |
                   ((static_cast<uint32_t>(regs.polygon_control.cull_back) & 1u) << 1) |
                   ((static_cast<uint32_t>(regs.polygon_control.front_face) & 1u) << 2);

    uint64_t dyn = kFnvSeed;
    Ue3BpFnvU32(dyn,
                static_cast<uint32_t>(regs.depth_control.stencil_enable) |
                    (static_cast<uint32_t>(regs.depth_control.depth_enable) << 1) |
                    (static_cast<uint32_t>(regs.depth_control.depth_write_enable) << 2) |
                    (static_cast<uint32_t>(regs.depth_control.depth_bounds_enable) << 3) |
                    (static_cast<uint32_t>(regs.depth_control.depth_func) << 4) |
                    (static_cast<uint32_t>(regs.depth_control.backface_enable) << 7) |
                    (static_cast<uint32_t>(regs.depth_control.stencil_ref_func) << 8) |
                    (static_cast<uint32_t>(regs.depth_control.stencil_bf_func) << 11));
    Ue3BpFnvU32(dyn,
                static_cast<uint32_t>(regs.stencil_control.stencil_fail_front) |
                    (static_cast<uint32_t>(regs.stencil_control.stencil_zpass_front) << 4) |
                    (static_cast<uint32_t>(regs.stencil_control.stencil_zfail_front) << 8) |
                    (static_cast<uint32_t>(regs.stencil_control.stencil_fail_back) << 12) |
                    (static_cast<uint32_t>(regs.stencil_control.stencil_zpass_back) << 16) |
                    (static_cast<uint32_t>(regs.stencil_control.stencil_zfail_back) << 20));
    Ue3BpFnvU32(dyn,
                static_cast<uint32_t>(regs.stencil_ref_front.stencil_test_val) |
                    (static_cast<uint32_t>(regs.stencil_ref_front.stencil_mask) << 8) |
                    (static_cast<uint32_t>(regs.stencil_ref_front.stencil_write_mask) << 16) |
                    (static_cast<uint32_t>(regs.stencil_ref_front.stencil_op_val) << 24));
    Ue3BpFnvU32(dyn,
                static_cast<uint32_t>(regs.stencil_ref_back.stencil_test_val) |
                    (static_cast<uint32_t>(regs.stencil_ref_back.stencil_mask) << 8) |
                    (static_cast<uint32_t>(regs.stencil_ref_back.stencil_write_mask) << 16) |
                    (static_cast<uint32_t>(regs.stencil_ref_back.stencil_op_val) << 24));
    for (u32 i = 0; i < AmdGpu::NUM_COLOR_BUFFERS; ++i) {
        const auto& bc = regs.blend_control[i];
        Ue3BpFnvU32(dyn,
                    static_cast<uint32_t>(bc.enable) |
                        (static_cast<uint32_t>(bc.separate_alpha_blend) << 1) |
                        (static_cast<uint32_t>(bc.color_src_factor) << 2) |
                        (static_cast<uint32_t>(bc.color_func) << 7) |
                        (static_cast<uint32_t>(bc.color_dst_factor) << 10) |
                        (static_cast<uint32_t>(bc.alpha_src_factor) << 15) |
                        (static_cast<uint32_t>(bc.alpha_func) << 20) |
                        (static_cast<uint32_t>(bc.alpha_dst_factor) << 23));
    }
    out.dyn_hash = dyn;

    uint64_t tex = kFnvSeed;
    for (const auto& w : set_writes) {
        if (w.pImageInfo == nullptr) {
            continue;
        }
        Ue3BpFnvU32(tex, w.dstBinding);
        Ue3BpFnvU32(tex, w.dstArrayElement);
        Ue3BpFnvU32(tex, static_cast<uint32_t>(w.descriptorType));
        Ue3BpFnvU32(tex, w.descriptorCount);
        for (u32 k = 0; k < w.descriptorCount; ++k) {
            const auto& im = w.pImageInfo[k];
            Ue3BpFnvU64(tex, reinterpret_cast<uint64_t>(static_cast<VkSampler>(im.sampler)));
            Ue3BpFnvU64(tex, reinterpret_cast<uint64_t>(static_cast<VkImageView>(im.imageView)));
            Ue3BpFnvU32(tex, static_cast<uint32_t>(im.imageLayout));
        }
    }
    out.tex_samp_hash = tex;
    return out;
}

me1::Ue3BpShadowCpDraw Ue3BpShadowBuildCpDraw(const GraphicsPipeline* pipeline,
                                              const AmdGpu::Regs& regs,
                                              Core::MemoryManager* memory,
                                              bool is_indexed, u32 index_offset) noexcept {
    me1::Ue3BpShadowCpDraw out{};
    out.is_indexed = is_indexed;
    const bool is_index16 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16;
    const bool is_index32 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index32;
    out.idx_width = is_index16 ? 2u : (is_index32 ? 4u : 0u);
    out.ib_effective_addr =
        regs.index_base_address.Address<VAddr>() + static_cast<u64>(index_offset) * out.idx_width;
    out.index_count = regs.num_indices;
    out.num_instances = regs.num_instances.NumInstances();

    if (pipeline) {
        Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> attrs;
        Vulkan::VertexInputs<vk::VertexInputBindingDescription2EXT> bindings;
        Vulkan::VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors;
        Vulkan::VertexInputs<AmdGpu::Buffer> guest_buffers;
        pipeline->GetVertexInputs(attrs, bindings, divisors, guest_buffers,
                                  regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1);
        for (const auto& gb : guest_buffers) {
            if (out.vb_count >= me1::Ue3BpShadowCpDraw::kMaxCpVbs) {
                break;
            }
            out.vbs[out.vb_count].addr = gb.base_address;
            out.vbs[out.vb_count].stride = static_cast<uint32_t>(gb.GetStride());
            ++out.vb_count;
        }

        auto collect_cbs = [&](Shader::LogicalStage lstage, me1::Ue3BpShadowCpCb* dst,
                               uint32_t& count_out) {
            const auto* stage = pipeline->GetStages()[u32(lstage)];
            if (!stage || !memory) {
                return;
            }
            for (const auto& desc : stage->buffers) {
                if (count_out >= me1::Ue3BpShadowCpDraw::kMaxCpCbs) {
                    break;
                }
                if (desc.IsSpecial() || desc.is_written || desc.is_formatted) {
                    continue;
                }
                const auto vsharp = desc.GetSharp(*stage);
                if (vsharp.base_address == 0 || vsharp.GetSize() == 0) {
                    continue;
                }
                const u64 clamped = memory->ClampRangeSize(vsharp.base_address, vsharp.GetSize());
                if (clamped == 0) {
                    continue;
                }
#ifdef __SWITCH__
                dst[count_out].data = T8::GuestCast<const uint8_t*>(vsharp.base_address);
#else
                dst[count_out].data =
                    reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(vsharp.base_address));
#endif
                dst[count_out].size =
                    (clamped > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(clamped);
                ++count_out;
            }
        };
        collect_cbs(Shader::LogicalStage::Vertex, out.cb_vs, out.cb_vs_count);
        collect_cbs(Shader::LogicalStage::Fragment, out.cb_ps, out.cb_ps_count);
    }
    return out;
}

void Ue3BpShadowLogDiagCb(const char* tag, uint32_t arr_num,
                          const me1::Ue3BpShadowCb prod[me1::kUe3BpMaxCbs],
                          const me1::Ue3BpShadowCpCb* cp_cbs, uint32_t cp_n) noexcept {
    uint32_t valid_mask = 0u;
    for (uint32_t i = 0u; i < me1::kUe3BpMaxCbs; ++i) {
        if (prod[i].valid != 0u) {
            valid_mask |= (1u << i);
        }
    }
    const uint32_t n =
        (cp_n < me1::Ue3BpShadowCpDraw::kMaxCpCbs) ? cp_n : me1::Ue3BpShadowCpDraw::kMaxCpCbs;
    uint32_t fail_i = 0u;
    int match_slot = -1;
    const uint8_t* cb_blob = ue3_bp_shadow_get_cb_blob ? ue3_bp_shadow_get_cb_blob() : nullptr;
    for (uint32_t i = 0u; i < n; ++i) {
        const uint32_t sz = cp_cbs[i].size;
        if (sz == 0u) {
            continue;
        }
        int found = -1;
        if (cb_blob != nullptr && cp_cbs[i].data != nullptr && sz <= me1::kUe3BpCbMaxBytes) {
            for (uint32_t s = 0u; s < me1::kUe3BpMaxCbs; ++s) {
                if (prod[s].valid != 0u && prod[s].copied_bytes >= sz &&
                    prod[s].blob_off <= me1::kUe3BpCbBlobBytes &&
                    sz <= (me1::kUe3BpCbBlobBytes - prod[s].blob_off) &&
                    std::memcmp(cp_cbs[i].data, cb_blob + prod[s].blob_off, sz) == 0) {
                    found = static_cast<int>(s);
                    break;
                }
            }
        }
        if (found < 0) {
            fail_i = i;
            match_slot = -1;
            break;
        }
        match_slot = found;
    }
    const uint32_t cp_sz = (n > 0u) ? cp_cbs[fail_i].size : 0u;
    const uint32_t ref_s = (fail_i < me1::kUe3BpMaxCbs) ? fail_i : 0u;
    int first_off = -1;
    uint32_t cp_dw = 0u;
    uint32_t prod_dw = 0u;
    if (cb_blob != nullptr && n > 0u && cp_cbs[fail_i].data != nullptr && prod[ref_s].valid != 0u &&
        prod[ref_s].blob_off <= me1::kUe3BpCbBlobBytes) {
        const uint32_t avail = me1::kUe3BpCbBlobBytes - prod[ref_s].blob_off;
        const uint32_t prod_bytes =
            (prod[ref_s].copied_bytes < avail) ? prod[ref_s].copied_bytes : avail;
        const uint32_t lim = (cp_sz < prod_bytes) ? cp_sz : prod_bytes;
        const uint8_t* prod_ptr = cb_blob + prod[ref_s].blob_off;
        for (uint32_t off = 0u; off + 4u <= lim; off += 4u) {
            uint32_t cd = 0u;
            uint32_t pd = 0u;
            std::memcpy(&cd, cp_cbs[fail_i].data + off, 4u);
            std::memcpy(&pd, prod_ptr + off, 4u);
            if (cd != pd) {
                first_off = static_cast<int>(off);
                cp_dw = cd;
                prod_dw = pd;
                break;
            }
        }
        if (first_off < 0) {
            for (uint32_t off = (lim & ~3u); off < lim; ++off) {
                if (cp_cbs[fail_i].data[off] != prod_ptr[off]) {
                    first_off = static_cast<int>(off);
                    cp_dw = cp_cbs[fail_i].data[off];
                    prod_dw = prod_ptr[off];
                    break;
                }
            }
        }
        if (first_off < 0 && cp_sz > prod[ref_s].copied_bytes) {
            first_off = static_cast<int>(prod[ref_s].copied_bytes);
        }
    }
    char buf[256];
    std::snprintf(buf, sizeof(buf),
                  "[%s] arr_num=%u valid_mask=%x cp_n=%u fail_i=%u cp_sz=%u "
                  "prod_dirty=%u/%u first_off=%d cp_dw=%08x prod_dw=%08x match_slot=%d",
                  tag, static_cast<unsigned>(arr_num), static_cast<unsigned>(valid_mask),
                  static_cast<unsigned>(cp_n), static_cast<unsigned>(fail_i),
                  static_cast<unsigned>(cp_sz), static_cast<unsigned>(prod[ref_s].dirty),
                  static_cast<unsigned>(prod[ref_s].dirty_bytes), first_off,
                  static_cast<unsigned>(cp_dw), static_cast<unsigned>(prod_dw), match_slot);
    lift_session_log_line(buf);
}

void Ue3BpShadowLogDiagIfNeeded(const me1::Ue3BpShadowSlot* slot,
                                const me1::Ue3BpShadowCpDraw& cp, uint64_t prev_vb_mis,
                                uint64_t prev_cb_vs_mis, uint64_t prev_cb_ps_mis) noexcept {
    if (slot == nullptr || !lift_session_log_line) {
        return;
    }
    if (!g_ue3_bp_diag_vb_logged && g_ue3_bp_shadow.vb_mis > prev_vb_mis) {
        g_ue3_bp_diag_vb_logged = true;
        char buf[256];
        std::snprintf(
            buf, sizeof(buf),
            "[UE3_BP_DIAG_VB] cp_n=%u cp0=%llx/%u cp1=%llx/%u "
            "p0=%llx/%u/%u p1=%llx/%u/%u p2=%llx/%u/%u p3=%llx/%u/%u m=%x",
            static_cast<unsigned>(cp.vb_count),
            static_cast<unsigned long long>(cp.vb_count > 0u ? cp.vbs[0].addr : 0ULL),
            static_cast<unsigned>(cp.vb_count > 0u ? cp.vbs[0].stride : 0u),
            static_cast<unsigned long long>(cp.vb_count > 1u ? cp.vbs[1].addr : 0ULL),
            static_cast<unsigned>(cp.vb_count > 1u ? cp.vbs[1].stride : 0u),
            static_cast<unsigned long long>(slot->vb[0].addr),
            static_cast<unsigned>(slot->vb[0].size), static_cast<unsigned>(slot->vb[0].stride),
            static_cast<unsigned long long>(slot->vb[1].addr),
            static_cast<unsigned>(slot->vb[1].size), static_cast<unsigned>(slot->vb[1].stride),
            static_cast<unsigned long long>(slot->vb[2].addr),
            static_cast<unsigned>(slot->vb[2].size), static_cast<unsigned>(slot->vb[2].stride),
            static_cast<unsigned long long>(slot->vb[3].addr),
            static_cast<unsigned>(slot->vb[3].size), static_cast<unsigned>(slot->vb[3].stride),
            static_cast<unsigned>(slot->vb_valid_mask));
        lift_session_log_line(buf);
    }
    if (!g_ue3_bp_diag_cbvs_logged && g_ue3_bp_shadow.cb_vs_mis > prev_cb_vs_mis) {
        g_ue3_bp_diag_cbvs_logged = true;
        Ue3BpShadowLogDiagCb("UE3_BP_DIAG_CBVS", slot->cb_vs_arr_num, slot->cb_vs, cp.cb_vs,
                             cp.cb_vs_count);
    }
    if (!g_ue3_bp_diag_cbps_logged && g_ue3_bp_shadow.cb_ps_mis > prev_cb_ps_mis) {
        g_ue3_bp_diag_cbps_logged = true;
        Ue3BpShadowLogDiagCb("UE3_BP_DIAG_CBPS", slot->cb_ps_arr_num, slot->cb_ps, cp.cb_ps,
                             cp.cb_ps_count);
    }
}

void Ue3BpShadowOnSubmit() noexcept {
    if ((++g_ue3_bp_shadow_submits % 300ULL) != 0ULL || !lift_session_log_line) {
        return;
    }
    const uint64_t skip_dcb = ue3_bp_shadow_get_skip_dcb ? ue3_bp_shadow_get_skip_dcb() : 0ULL;
    const uint64_t ring_full = ue3_bp_shadow_get_ring_full ? ue3_bp_shadow_get_ring_full() : 0ULL;
    char buf[512];
    std::snprintf(
        buf, sizeof(buf),
        "[UE3_BP_SHADOW] leaders=%llu followers=%llu elig_exact=%llu elig_cull=%llu "
        "rej_pipe=%llu rej_tex=%llu rej_rtds=%llu rej_vpsc=%llu rej_dyn=%llu "
        "rej_bar=%llu rej_mis=%llu skip_dcb=%llu",
        static_cast<unsigned long long>(g_ue3_bp_shadow.leaders),
        static_cast<unsigned long long>(g_ue3_bp_shadow.followers),
        static_cast<unsigned long long>(g_ue3_bp_shadow.elig_exact),
        static_cast<unsigned long long>(g_ue3_bp_shadow.elig_cull),
        static_cast<unsigned long long>(g_ue3_bp_shadow.rej_pipe),
        static_cast<unsigned long long>(g_ue3_bp_shadow.rej_tex),
        static_cast<unsigned long long>(g_ue3_bp_shadow.rej_rtds),
        static_cast<unsigned long long>(g_ue3_bp_shadow.rej_vpsc),
        static_cast<unsigned long long>(g_ue3_bp_shadow.rej_dyn),
        static_cast<unsigned long long>(g_ue3_bp_shadow.rej_bar),
        static_cast<unsigned long long>(g_ue3_bp_shadow.rej_mis),
        static_cast<unsigned long long>(skip_dcb));
    lift_session_log_line(buf);

    std::snprintf(
        buf, sizeof(buf),
        "[UE3_BP_SHADOW_1B] followers=%llu geom_ok=%llu geom_mis=%llu vb_ok=%llu vb_mis=%llu "
        "cb_vs_ok=%llu cb_vs_mis=%llu cb_ps_ok=%llu cb_ps_mis=%llu "
        "cb_vs_max=%u cb_ps_max=%u ring_full=%llu ring_mis=%llu",
        static_cast<unsigned long long>(g_ue3_bp_shadow.followers),
        static_cast<unsigned long long>(g_ue3_bp_shadow.geom_ok),
        static_cast<unsigned long long>(g_ue3_bp_shadow.geom_mis),
        static_cast<unsigned long long>(g_ue3_bp_shadow.vb_ok),
        static_cast<unsigned long long>(g_ue3_bp_shadow.vb_mis),
        static_cast<unsigned long long>(g_ue3_bp_shadow.cb_vs_ok),
        static_cast<unsigned long long>(g_ue3_bp_shadow.cb_vs_mis),
        static_cast<unsigned long long>(g_ue3_bp_shadow.cb_ps_ok),
        static_cast<unsigned long long>(g_ue3_bp_shadow.cb_ps_mis),
        static_cast<unsigned int>(g_ue3_bp_shadow.cb_vs_max),
        static_cast<unsigned int>(g_ue3_bp_shadow.cb_ps_max),
        static_cast<unsigned long long>(ring_full),
        static_cast<unsigned long long>(g_ue3_bp_shadow.ring_mis));
    lift_session_log_line(buf);

    std::snprintf(
        buf, sizeof(buf),
        "[UE3_BP_SHADOW_LDR] ldr_same_exact=%llu ldr_same_cull=%llu ldr_diff=%llu "
        "eff_r1=%llu eff_r2_4=%llu eff_r5_9=%llu eff_r10p=%llu",
        static_cast<unsigned long long>(g_ue3_bp_shadow.ldr_same_exact),
        static_cast<unsigned long long>(g_ue3_bp_shadow.ldr_same_cull),
        static_cast<unsigned long long>(g_ue3_bp_shadow.ldr_diff),
        static_cast<unsigned long long>(g_ue3_bp_shadow.eff_r1),
        static_cast<unsigned long long>(g_ue3_bp_shadow.eff_r2_4),
        static_cast<unsigned long long>(g_ue3_bp_shadow.eff_r5_9),
        static_cast<unsigned long long>(g_ue3_bp_shadow.eff_r10p));
    lift_session_log_line(buf);
}
} // namespace

extern "C" void me1_ue3_bp_shadow_on_token(uint32_t pass_seq, uint32_t group_id,
                                           uint32_t ordinal, uint32_t slot_idx) {
    if (g_ue3_bp_shadow.HasPendingToken() &&
        g_ue3_bp_shadow.pending_slot_idx != me1::Ue3BpShadowState::kSlotNone &&
        ue3_bp_shadow_release_slot) {
        ue3_bp_shadow_release_slot(g_ue3_bp_shadow.pending_slot_idx);
    }
    g_ue3_bp_shadow.OnToken(pass_seq, group_id, ordinal, slot_idx);
}

extern "C" void me1_ue3_bp_shadow_on_barrier(void) {
    g_ue3_bp_shadow.OnBarrier();
}
#endif

#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
static Shader::PushData MakeUserData(const AmdGpu::Regs& regs);
#ifdef ME1_F1_DYN_DIRTY
void Me1F1DynDirtyMarkAll() noexcept;
#endif
namespace {
struct Ue3BpCachedImgRef {
    VideoCore::ImageId image_id{};
    u64 image_uid = 0ULL;
    vk::ImageLayout expected_layout = vk::ImageLayout::eUndefined;
    VAddr guest_addr = 0ULL;
    u64 guest_size = 0ULL;
};

bool Ue3BpIsValidSampleCount(u32 n) noexcept {
    return n == 1u || n == 2u || n == 4u || n == 8u || n == 16u;
}

bool Ue3BpSameRenderStateIgnoringClear(const RenderState& a, const RenderState& b) noexcept {
    if (a.width != b.width || a.height != b.height || a.num_layers != b.num_layers ||
        a.num_color_attachments != b.num_color_attachments) {
        return false;
    }
    const auto& da = a.depth_stencil_attachment;
    const auto& db = b.depth_stencil_attachment;
    if (da.image_view != db.image_view || da.image_layout != db.image_layout) {
        return false;
    }
    for (u32 i = 0u; i < a.num_color_attachments; ++i) {
        const auto& ca = a.color_attachments[i];
        const auto& cb = b.color_attachments[i];
        if (ca.image_view != cb.image_view || ca.image_layout != cb.image_layout) {
            return false;
        }
    }
    return true;
}

struct Ue3BpB2Entry {
    static constexpr uint32_t kMaxImgs = 16u;

    bool valid = false;
    bool has_render_state = false;
    bool has_rt_addrs = false;
    bool rt_has_depth = false;
    bool rt_has_stencil = false;
    RenderState render_state{};
    std::array<VAddr, AmdGpu::NUM_COLOR_BUFFERS> rt_cb_addrs{};
    VAddr rt_db_addr = 0ULL;
    VAddr rt_stencil_addr = 0ULL;
    me1::Ue3BpActiveState::LdrB1Key key{};
    me1::Ue3BpActiveLeader ldr{};
    const GraphicsPipeline* pipeline = nullptr;
    u64 gfx_cache_epoch = 0ULL;
    u64 sampler_epoch = 0ULL;
    vk::PipelineLayout layout{};
    Pipeline::DescriptorWrites set_writes;
    std::vector<vk::DescriptorBufferInfo> buf_infos;
    std::vector<vk::DescriptorImageInfo> img_infos;
    std::vector<vk::BufferView> texel_views;
    std::vector<uint32_t> cb_buf_info_indices;
    Ue3BpCachedImgRef imgs[kMaxImgs]{};
    uint32_t img_count = 0u;
    bool has_dyn_vi = false;
    std::vector<vk::VertexInputBindingDescription2EXT> vi_bindings;
    std::vector<vk::VertexInputAttributeDescription2EXT> vi_attrs;

    void Clear() noexcept {
        valid = false;
        has_render_state = false;
        has_rt_addrs = false;
        rt_has_depth = false;
        rt_has_stencil = false;
        render_state = {};
        rt_cb_addrs.fill(0ULL);
        rt_db_addr = 0ULL;
        rt_stencil_addr = 0ULL;
        pipeline = nullptr;
        sampler_epoch = 0ULL;
        img_count = 0u;
        has_dyn_vi = false;
    }

    void RebasePointers() noexcept {
        uint32_t bi = 0u;
        uint32_t ii = 0u;
        uint32_t ti = 0u;
        for (auto& w : set_writes) {
            if (w.pBufferInfo) {
                w.pBufferInfo = &buf_infos[bi++];
            } else if (w.pImageInfo) {
                w.pImageInfo = &img_infos[ii++];
            } else if (w.pTexelBufferView) {
                w.pTexelBufferView = &texel_views[ti++];
            }
        }
    }
};

void Ue3BpCaptureRtAddrs(const AmdGpu::Regs& regs, u32 mrt_mask, Ue3BpB2Entry& entry) noexcept {
    entry.rt_cb_addrs.fill(0ULL);
    for (u32 cb = 0u; cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
        if ((mrt_mask & (1u << cb)) == 0u) {
            continue;
        }
        const auto& col_buf = regs.color_buffers[cb];
        const u32 target_mask = regs.color_target_mask.GetMask(cb);
        if (col_buf && target_mask) {
            entry.rt_cb_addrs[cb] = col_buf.Address();
        }
    }
    entry.rt_has_depth = regs.depth_buffer.DepthValid();
    entry.rt_db_addr = entry.rt_has_depth ? regs.depth_buffer.DepthAddress() : 0ULL;
    entry.rt_has_stencil = regs.depth_buffer.StencilValid();
    entry.rt_stencil_addr = entry.rt_has_stencil ? regs.depth_buffer.StencilAddress() : 0ULL;
    entry.has_rt_addrs = true;
}

bool Ue3BpMatchRtAddrs(const AmdGpu::Regs& regs, u32 mrt_mask, const Ue3BpB2Entry& entry) noexcept {
    if (!entry.has_rt_addrs) {
        return false;
    }
    for (u32 cb = 0u; cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
        if ((mrt_mask & (1u << cb)) == 0u) {
            continue;
        }
        const auto& col_buf = regs.color_buffers[cb];
        const u32 target_mask = regs.color_target_mask.GetMask(cb);
        const VAddr live_addr = (col_buf && target_mask) ? col_buf.Address() : 0ULL;
        if (live_addr != entry.rt_cb_addrs[cb]) {
            return false;
        }
    }
    const bool live_has_depth = regs.depth_buffer.DepthValid();
    if (live_has_depth != entry.rt_has_depth) {
        return false;
    }
    if (live_has_depth && regs.depth_buffer.DepthAddress() != entry.rt_db_addr) {
        return false;
    }
    const bool live_has_stencil = regs.depth_buffer.StencilValid();
    if (live_has_stencil != entry.rt_has_stencil) {
        return false;
    }
    if (live_has_stencil && regs.depth_buffer.StencilAddress() != entry.rt_stencil_addr) {
        return false;
    }
    return true;
}

struct Ue3BpActiveCtx {
    Rasterizer* rasterizer = nullptr;
    void (*prepare_render_state_fn)(Rasterizer*, const GraphicsPipeline*) = nullptr;
    void (*reset_bindings_fn)(Rasterizer*) = nullptr;
    RenderState (*begin_rendering_fn)(Rasterizer*, const GraphicsPipeline*) = nullptr;
    void (*update_dynamic_state_fn)(Rasterizer*, const GraphicsPipeline*, bool) = nullptr;
    const Instance* instance = nullptr;
    Scheduler* scheduler = nullptr;
    VideoCore::BufferCache* buffer_cache = nullptr;
    VideoCore::TextureCache* texture_cache = nullptr;
    PipelineCache* pipeline_cache = nullptr;
    AmdGpu::Liverpool* liverpool = nullptr;
    Core::MemoryManager* memory = nullptr;
    u64 last_gfx_cache_epoch = 0ULL;
    u64 last_sampler_epoch = 0ULL;

    vk::CommandBuffer leader_cmdbuf{};
    vk::PipelineLayout leader_layout{};
    Pipeline::DescriptorWrites leader_set_writes;
    std::vector<vk::DescriptorBufferInfo> leader_buf_infos;
    std::vector<vk::DescriptorImageInfo> leader_img_infos;
    std::vector<vk::BufferView> leader_texel_views;
    std::vector<uint32_t> cb_buf_info_indices;
    Shader::PushData leader_push_data{};
    Shader::PushData follower_push_data{};
    bool push_data_needs_update = false;
    bool push_data_updated = false;

    // Fase B3: borrowed B2 entry pointer (points into fixed-size g_ue3_bp_b2_table)
    // and last-B2-leader state for same-RP deduplication.
    Ue3BpB2Entry* active_b2_entry = nullptr;
    u64 last_b2_rp_gen = 0ULL;
    vk::CommandBuffer last_b2_cmdbuf{};
    const GraphicsPipeline* last_b2_pipeline = nullptr;
    Ue3BpB2Entry* last_b2_entry = nullptr;
    Shader::PushData last_b2_push_data{};
    bool last_b2_valid = false;

    void ClearB2State() noexcept {
        active_b2_entry = nullptr;
        last_b2_rp_gen = 0ULL;
        last_b2_cmdbuf = vk::CommandBuffer{};
        last_b2_pipeline = nullptr;
        last_b2_entry = nullptr;
        last_b2_valid = false;
    }
};

me1::Ue3BpActiveState g_ue3_bp_active{};
Ue3BpActiveCtx g_ue3_bp_active_ctx{};
Ue3BpB2Entry g_ue3_bp_b2_table[me1::Ue3BpActiveState::kLdrB1Sets]
                              [me1::Ue3BpActiveState::kLdrB1Ways]{};
Ue3BpB2Entry g_ue3_bp_dyn_b2_table[me1::Ue3BpDynB1State::kDynB1Sets]
                                  [me1::Ue3BpDynB1State::kDynB1Ways]{};
uint64_t g_ue3_bp_active_submits = 0ULL;

void Ue3BpActiveInvalidate() noexcept {
    g_ue3_bp_active_ctx.ClearB2State();
    g_ue3_bp_active.Invalidate();
}

void Ue3BpB2InvalidateAll() noexcept {
    g_ue3_bp_active_ctx.ClearB2State();
    for (uint32_t s = 0u; s < me1::Ue3BpActiveState::kLdrB1Sets; ++s) {
        for (uint32_t w = 0u; w < me1::Ue3BpActiveState::kLdrB1Ways; ++w) {
            g_ue3_bp_b2_table[s][w].Clear();
        }
    }
    for (uint32_t s = 0u; s < me1::Ue3BpDynB1State::kDynB1Sets; ++s) {
        for (uint32_t w = 0u; w < me1::Ue3BpDynB1State::kDynB1Ways; ++w) {
            g_ue3_bp_dyn_b2_table[s][w].Clear();
        }
    }
    if (ue3_bp_shadow_invalidate_learned) {
        ue3_bp_shadow_invalidate_learned();
    }
    ++g_ue3_bp_active.ldr_cached_inv_gen;
}

void Ue3BpB2SyncGfxEpoch() noexcept {
    bool invalidate = false;
    if (g_ue3_bp_active_ctx.pipeline_cache) {
        const u64 cur_epoch = g_ue3_bp_active_ctx.pipeline_cache->GetGraphicsCacheEpoch();
        if (g_ue3_bp_active_ctx.last_gfx_cache_epoch == 0ULL) {
            g_ue3_bp_active_ctx.last_gfx_cache_epoch = cur_epoch;
        } else if (cur_epoch != g_ue3_bp_active_ctx.last_gfx_cache_epoch) {
            g_ue3_bp_active_ctx.last_gfx_cache_epoch = cur_epoch;
            invalidate = true;
        }
    }
    if (g_ue3_bp_active_ctx.texture_cache) {
        const u64 cur_smp_epoch = g_ue3_bp_active_ctx.texture_cache->GetSamplerEpoch();
        if (g_ue3_bp_active_ctx.last_sampler_epoch == 0ULL) {
            g_ue3_bp_active_ctx.last_sampler_epoch = cur_smp_epoch;
        } else if (cur_smp_epoch != g_ue3_bp_active_ctx.last_sampler_epoch) {
            g_ue3_bp_active_ctx.last_sampler_epoch = cur_smp_epoch;
            invalidate = true;
        }
    }
    if (invalidate) {
        Ue3BpB2InvalidateAll();
    }
}

void Ue3BpB2UnmarkEntry(uint32_t list_id, uint64_t policy_ptr, uint64_t bss_ptr) noexcept {
    if (list_id >= me1::kUe3BpDynFirstList &&
        list_id < (me1::kUe3BpDynFirstList + me1::kUe3BpDynNumLists)) {
        const uint32_t set_idx = me1::Ue3BpDynB1State::HashSet(policy_ptr, bss_ptr, list_id);
        for (uint32_t w = 0u; w < me1::Ue3BpDynB1State::kDynB1Ways; ++w) {
            auto& e = g_ue3_bp_dyn_b2_table[set_idx][w];
            if (e.valid && e.key.list_id == list_id && e.key.policy_ptr == policy_ptr &&
                e.key.bss_ptr == bss_ptr) {
                if (g_ue3_bp_active_ctx.active_b2_entry == &e ||
                    g_ue3_bp_active_ctx.last_b2_entry == &e) {
                    g_ue3_bp_active_ctx.ClearB2State();
                }
                e.Clear();
            }
        }
    } else {
        const uint32_t set_idx = me1::Ue3BpActiveState::HashLdrB1Set(policy_ptr, bss_ptr, list_id);
        for (uint32_t w = 0u; w < me1::Ue3BpActiveState::kLdrB1Ways; ++w) {
            auto& e = g_ue3_bp_b2_table[set_idx][w];
            if (e.valid && e.key.list_id == list_id && e.key.policy_ptr == policy_ptr &&
                e.key.bss_ptr == bss_ptr) {
                if (g_ue3_bp_active_ctx.active_b2_entry == &e ||
                    g_ue3_bp_active_ctx.last_b2_entry == &e) {
                    g_ue3_bp_active_ctx.ClearB2State();
                }
                e.Clear();
            }
        }
    }
    if (ue3_bp_shadow_unmark_learned) {
        ue3_bp_shadow_unmark_learned(list_id, policy_ptr, bss_ptr);
    }
}

void Ue3BpActiveAttach(Rasterizer* rasterizer, const Instance& instance, Scheduler& scheduler,
                       VideoCore::BufferCache& buffer_cache, VideoCore::TextureCache& texture_cache,
                       PipelineCache& pipeline_cache, AmdGpu::Liverpool* liverpool,
                       Core::MemoryManager* memory,
                       void (*prepare_render_state_fn)(Rasterizer*, const GraphicsPipeline*),
                       void (*reset_bindings_fn)(Rasterizer*),
                       RenderState (*begin_rendering_fn)(Rasterizer*, const GraphicsPipeline*),
                       void (*update_dynamic_state_fn)(Rasterizer*, const GraphicsPipeline*,
                                                       bool)) noexcept {
    g_ue3_bp_active_ctx.rasterizer = rasterizer;
    g_ue3_bp_active_ctx.prepare_render_state_fn = prepare_render_state_fn;
    g_ue3_bp_active_ctx.reset_bindings_fn = reset_bindings_fn;
    g_ue3_bp_active_ctx.begin_rendering_fn = begin_rendering_fn;
    g_ue3_bp_active_ctx.update_dynamic_state_fn = update_dynamic_state_fn;
    g_ue3_bp_active_ctx.instance = &instance;
    g_ue3_bp_active_ctx.scheduler = &scheduler;
    g_ue3_bp_active_ctx.buffer_cache = &buffer_cache;
    g_ue3_bp_active_ctx.texture_cache = &texture_cache;
    g_ue3_bp_active_ctx.pipeline_cache = &pipeline_cache;
    g_ue3_bp_active_ctx.liverpool = liverpool;
    g_ue3_bp_active_ctx.memory = memory;
    g_ue3_bp_active_ctx.last_gfx_cache_epoch = pipeline_cache.GetGraphicsCacheEpoch();
    g_ue3_bp_active_ctx.last_sampler_epoch = texture_cache.GetSamplerEpoch();
}

void Ue3BpActiveReleasePendingSlot() noexcept {
    if (g_ue3_bp_active.pending_leader &&
        g_ue3_bp_active.pending_slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_release_slot) {
        ue3_bp_shadow_release_slot(g_ue3_bp_active.pending_slot_idx);
    }
    g_ue3_bp_active.pending_leader = false;
    g_ue3_bp_active.pending_slot_idx = me1::kUe3BpSlotNone;
}

me1::Ue3BpDynB1State g_ue3_bp_dyn_b1{};

void Ue3BpDynShadowReleasePendingSlot() noexcept {
    if (g_ue3_bp_dyn_b1.pending_shadow &&
        g_ue3_bp_dyn_b1.pending_slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_release_slot) {
        ue3_bp_shadow_release_slot(g_ue3_bp_dyn_b1.pending_slot_idx);
    }
    g_ue3_bp_dyn_b1.ClearPending();
}

void Ue3BpDynShadowOnDraw(const GraphicsPipeline* pipeline, const AmdGpu::Regs& regs,
                          const Pipeline::DescriptorWrites& set_writes, bool is_indexed,
                          bool attachment_feedback_loop, u32 index_offset, s32 vertex_offset,
                          u32 instance_offset, const VideoCore::ImageId* bound_imgs,
                          uint32_t bound_img_count) noexcept {
    if (!g_ue3_bp_dyn_b1.pending_shadow) {
        return;
    }
    const uint32_t pass_seq = g_ue3_bp_dyn_b1.pending_pass_seq;
    const uint32_t slot_idx = g_ue3_bp_dyn_b1.pending_slot_idx;
    g_ue3_bp_dyn_b1.ClearPending();

    const me1::Ue3BpShadowSlot* slot =
        (slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_acquire_slot)
            ? ue3_bp_shadow_acquire_slot(slot_idx)
            : nullptr;
    auto release_slot = [&]() noexcept {
        if (slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_release_slot) {
            ue3_bp_shadow_release_slot(slot_idx);
        }
    };

    auto& ctx = g_ue3_bp_active_ctx;
    if (!slot || slot->list_id < me1::kUe3BpDynFirstList ||
        slot->list_id >= (me1::kUe3BpDynFirstList + me1::kUe3BpDynNumLists)) {
        release_slot();
        return;
    }
    if (!pipeline || !is_indexed || !ctx.memory || !ctx.instance || !ctx.texture_cache ||
        !ctx.pipeline_cache || slot->pass_seq != pass_seq) {
        if (ue3_bp_shadow_unmark_learned && slot->policy_ptr != 0ULL && slot->bss_ptr != 0ULL) {
            ue3_bp_shadow_unmark_learned(slot->list_id, slot->policy_ptr, slot->bss_ptr);
        }
        release_slot();
        return;
    }

    Ue3BpB2SyncGfxEpoch();

    me1::Ue3BpActiveLeader ldr{};
    ldr.pipeline_ptr = reinterpret_cast<uintptr_t>(pipeline);
    ldr.uses_push_descriptors = set_writes.size() < ctx.instance->MaxPushDescriptors();
    ldr.base_vertex = vertex_offset;
    ldr.instance_offset = instance_offset;

    // 1. Strict VB mapping (required for B2 replay).
    Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> attrs;
    Vulkan::VertexInputs<vk::VertexInputBindingDescription2EXT> bindings;
    Vulkan::VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors;
    Vulkan::VertexInputs<AmdGpu::Buffer> guest_buffers;
    pipeline->GetVertexInputs(attrs, bindings, divisors, guest_buffers,
                              regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1);
    const uint32_t vb_n = static_cast<uint32_t>(guest_buffers.size());
    bool vb_ok = false;
    if (vb_n > 0u && vb_n <= me1::Ue3BpActiveLeader::kMaxVbMaps) {
        me1::Ue3BpShadowCpVb cp_vbs[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
        uint32_t cp_vb_sizes[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
        for (uint32_t i = 0u; i < vb_n; ++i) {
            cp_vbs[i].addr = guest_buffers[i].base_address;
            cp_vbs[i].stride = static_cast<uint32_t>(guest_buffers[i].GetStride());
            const u64 raw_sz = guest_buffers[i].GetSize();
            cp_vb_sizes[i] =
                (raw_sz > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(raw_sz);
        }
        vb_ok = me1::Ue3BpActiveState::MapLeaderVbs(*slot, cp_vbs, cp_vb_sizes, vb_n, ldr.vbs,
                                                    ldr.vb_count);
    }

    // 2. Strict CB mapping (required for B2 replay: no written SSBOs, exact SBO count, <=512B).
    std::vector<uint32_t> sbo_indices;
    sbo_indices.reserve(16);
    for (uint32_t wi = 0u; wi < static_cast<uint32_t>(set_writes.size()); ++wi) {
        if (set_writes[wi].descriptorType == vk::DescriptorType::eStorageBuffer) {
            sbo_indices.push_back(wi);
        }
    }
    uint32_t total_stage_bufs = 0u;
    bool has_written_ssbo = false;
    for (const auto* stage : pipeline->GetStages()) {
        if (!stage) {
            continue;
        }
        total_stage_bufs += static_cast<uint32_t>(stage->buffers.size());
        for (const auto& desc : stage->buffers) {
            if (!desc.IsSpecial() && desc.is_written) {
                has_written_ssbo = true;
            }
        }
    }

    bool cb_ok = !has_written_ssbo && (total_stage_bufs == static_cast<uint32_t>(sbo_indices.size()));
    uint32_t cb_sw_indices[me1::Ue3BpActiveLeader::kMaxCbMaps]{};
    uint32_t k = 0u;
    uint32_t vs_pref = 0u;
    uint32_t ps_pref = 0u;
    static uint32_t s_cb_skip_logs = 0u;
    auto log_cb_skip = [&](const char* reason, const auto& stage_ref, u64 val) noexcept {
        if (s_cb_skip_logs < 12u) {
            ++s_cb_skip_logs;
            char lbuf[160];
            std::snprintf(lbuf, sizeof(lbuf),
                          "[UE3_BP_DYN_CB_SKIP] list=%u reason=%s stage=%u val=0x%llx",
                          slot->list_id, reason, static_cast<unsigned>(stage_ref.l_stage),
                          static_cast<unsigned long long>(val));
#ifdef __SWITCH__
            if (lift_session_log_line) {
                lift_session_log_line(lbuf);
            }
#endif
        }
    };
    for (const auto* stage : pipeline->GetStages()) {
        if (!stage || !cb_ok) {
            continue;
        }
        if (stage->ud_mask.mask != 0u) {
            log_cb_skip("ud_mask", *stage, stage->ud_mask.mask);
            cb_ok = false;
            break;
        }
        const bool is_vs = (stage->l_stage == Shader::LogicalStage::Vertex);
        const bool is_ps = (stage->l_stage == Shader::LogicalStage::Fragment);
        for (const auto& desc : stage->buffers) {
            if (is_vs && desc.buffer_type == Shader::BufferType::ClipPlanes) {
                if (ldr.cb_count >= me1::Ue3BpActiveLeader::kMaxCbMaps) {
                    log_cb_skip("clip_max", *stage, 0);
                    cb_ok = false;
                    break;
                }
                const uint32_t sw_idx = sbo_indices[k];
                auto& cmap = ldr.cbs[ldr.cb_count];
                cmap.dst_binding = set_writes[sw_idx].dstBinding;
                cmap.buf_idx = k;
                cmap.prod_slot = 0u;
                cmap.size = static_cast<uint32_t>(sizeof(float) * 4u * AmdGpu::NUM_CLIP_PLANES);
                cmap.is_ps = 2u; // live ClipPlanes
                cb_sw_indices[ldr.cb_count] = sw_idx;
                ++ldr.cb_count;
                ++k;
                continue;
            }
            if (!((is_vs || is_ps) && !desc.IsSpecial() && !desc.is_written)) {
                log_cb_skip(desc.IsSpecial() ? "special_buf"
                                             : (desc.is_written ? "written_buf" : "non_vs_ps"),
                            *stage, static_cast<u64>(desc.buffer_type));
                cb_ok = false;
                break;
            }
            const auto vsharp = desc.GetSharp(*stage);
            if (vsharp.base_address == 0 || vsharp.GetSize() == 0) {
                log_cb_skip("zero_vsharp", *stage, vsharp.base_address);
                cb_ok = false;
                break;
            }
            const u64 clamped = ctx.memory->ClampRangeSize(vsharp.base_address, vsharp.GetSize());
            if (clamped == 0 || clamped > me1::kUe3BpCbMaxBytes ||
                ldr.cb_count >= me1::Ue3BpActiveLeader::kMaxCbMaps) {
                log_cb_skip("clamped_or_max", *stage, clamped);
                cb_ok = false;
                break;
            }
#ifdef __SWITCH__
            const uint8_t* cp_ptr = T8::GuestCast<const uint8_t*>(vsharp.base_address);
#else
            const uint8_t* cp_ptr =
                reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(vsharp.base_address));
#endif
            const uint32_t cp_sz = static_cast<uint32_t>(clamped);
            uint32_t prod_slot = 0u;
            const uint32_t pref = is_ps ? ps_pref++ : vs_pref++;
            const auto* prod_arr = is_ps ? slot->cb_ps : slot->cb_vs;
            const uint8_t* cb_blob =
                ue3_bp_shadow_get_cb_blob ? ue3_bp_shadow_get_cb_blob() : nullptr;
            if (!me1::Ue3BpActiveState::MatchStageCbSlot(prod_arr, cp_ptr, cp_sz, pref, prod_slot,
                                                         cb_blob)) {
                cb_ok = false;
                break;
            }
            const uint32_t sw_idx = sbo_indices[k];
            auto& cmap = ldr.cbs[ldr.cb_count];
            cmap.dst_binding = set_writes[sw_idx].dstBinding;
            cmap.buf_idx = k;
            cmap.prod_slot = prod_slot;
            cmap.size = cp_sz;
            cmap.is_ps = is_ps ? 1u : 0u;
            cb_sw_indices[ldr.cb_count] = sw_idx;
            ++ldr.cb_count;
            ++k;
        }
    }

    // Sorted image/sampler descriptors
    me1::Ue3BpActiveState::LdrMatImgDesc mat_imgs[me1::Ue3BpActiveState::kLdrB1MaxImgs]{};
    uint32_t mat_img_n = 0u;
    for (const auto& w : set_writes) {
        if (w.pImageInfo) {
            const uint32_t cnt = (w.descriptorCount > 0u) ? w.descriptorCount : 1u;
            for (uint32_t d = 0u; d < cnt && mat_img_n < me1::Ue3BpActiveState::kLdrB1MaxImgs;
                 ++d) {
                const auto& info = w.pImageInfo[d];
                mat_imgs[mat_img_n].binding = w.dstBinding;
                mat_imgs[mat_img_n].image_view = static_cast<uint64_t>(
                    reinterpret_cast<uintptr_t>(static_cast<VkImageView>(info.imageView)));
                mat_imgs[mat_img_n].sampler = static_cast<uint64_t>(
                    reinterpret_cast<uintptr_t>(static_cast<VkSampler>(info.sampler)));
                ++mat_img_n;
            }
        }
    }
    (void)me1::Ue3BpActiveState::ComputeLeaderMatHash(ldr.pipeline_ptr, mat_imgs, mat_img_n);

    const auto& gkey = pipeline->GetGraphicsKey();
    uint64_t color_samples_packed = 0ULL;
    std::memcpy(&color_samples_packed, gkey.color_samples.data(), sizeof(color_samples_packed));
    me1::Ue3BpActiveState::LdrB1Key b1_key{};
    b1_key.policy_ptr = slot->policy_ptr;
    b1_key.bss_ptr = slot->bss_ptr;
    b1_key.color_samples = color_samples_packed;
    b1_key.list_id = slot->list_id;
    b1_key.mrt_mask = gkey.mrt_mask;

    uint32_t img_uids[me1::Ue3BpActiveState::kLdrB1MaxUids]{};
    const uint32_t uid_n = (bound_imgs != nullptr)
                               ? ((bound_img_count < me1::Ue3BpActiveState::kLdrB1MaxUids)
                                      ? bound_img_count
                                      : me1::Ue3BpActiveState::kLdrB1MaxUids)
                               : 0u;
    for (uint32_t u = 0u; u < uid_n; ++u) {
        img_uids[u] = bound_imgs[u].index;
    }

    const auto store_res = g_ue3_bp_dyn_b1.RecordDynShadow(slot->list_id, b1_key, ldr, mat_imgs,
                                                           mat_img_n, img_uids, uid_n);
    if (store_res.mis_vbcb_reason != nullptr) {
        static uint32_t s_mis_vbcb_logs = 0u;
        if (s_mis_vbcb_logs < 8u && lift_session_log_line) {
            ++s_mis_vbcb_logs;
            char buf[256];
            std::snprintf(
                buf, sizeof(buf),
                "[UE3_BP_DYN_MIS_VBCB] list=%u reason=%s idx=%u old=%llu new=%llu",
                static_cast<unsigned>(slot->list_id), store_res.mis_vbcb_reason,
                static_cast<unsigned>(store_res.mis_vbcb_idx),
                static_cast<unsigned long long>(store_res.mis_vbcb_old),
                static_cast<unsigned long long>(store_res.mis_vbcb_new));
            lift_session_log_line(buf);
        }
    }
    if (store_res.evicted) {
        auto& ev = g_ue3_bp_dyn_b2_table[store_res.set_idx][store_res.way];
        if (ctx.active_b2_entry == &ev || ctx.last_b2_entry == &ev) {
            ctx.ClearB2State();
        }
        ev.Clear();
        if (ue3_bp_shadow_unmark_learned) {
            ue3_bp_shadow_unmark_learned(store_res.evicted_key.list_id,
                                         store_res.evicted_key.policy_ptr,
                                         store_res.evicted_key.bss_ptr);
        }
    }

    const uint32_t prod_idx_w = (slot->ib_fmt == 1u || slot->ib_fmt == 4u) ? 4u : 2u;
    const uint64_t prod_ib_eff =
        slot->ib_guest_addr + static_cast<uint64_t>(slot->first_index) * prod_idx_w;
    const uint32_t cp_idx_w =
        (regs.index_buffer_type.index_type == AmdGpu::IndexType::Index32) ? 4u : 2u;
    const uint64_t cp_ib_eff =
        regs.index_base_address.Address<VAddr>() + static_cast<uint64_t>(index_offset) * cp_idx_w;
    const bool geom_ok =
        slot->geom_valid != 0u &&
        regs.primitive_type == AmdGpu::PrimitiveType::TriangleList &&
        cp_idx_w == prod_idx_w &&
        cp_ib_eff == prod_ib_eff &&
        regs.num_indices == slot->num_prims * 3u &&
        regs.num_instances.NumInstances() == 1u &&
        vertex_offset == 0 && instance_offset == 0;
    if (!geom_ok) {
        static uint32_t s_geom_mis_logs = 0u;
        if (s_geom_mis_logs < 8u && lift_session_log_line) {
            ++s_geom_mis_logs;
            char buf[256];
            std::snprintf(
                buf, sizeof(buf),
                "[UE3_BP_DYN_GEOM_MIS] list=%u prim=%u cp_idx=%u prod_idx=%u cp_w=%u prod_w=%u "
                "ib_eq=%u voff=%d ioff=%u inst=%u",
                static_cast<unsigned>(slot->list_id),
                static_cast<unsigned>(regs.primitive_type),
                static_cast<unsigned>(regs.num_indices),
                static_cast<unsigned>(slot->num_prims * 3u),
                static_cast<unsigned>(cp_idx_w),
                static_cast<unsigned>(prod_idx_w),
                (cp_ib_eff == prod_ib_eff) ? 1u : 0u,
                static_cast<int>(vertex_offset),
                static_cast<unsigned>(instance_offset),
                static_cast<unsigned>(regs.num_instances.NumInstances()));
            lift_session_log_line(buf);
        }
    }

    // B2 cacheability guards (identical to static BasePass).
    const bool dyn_quarantined =
        ((slot->list_id == 5u || slot->list_id == 7u) && store_res.mis_desc_or_img);
    if (dyn_quarantined && ue3_bp_shadow_quarantine_learned) {
        ue3_bp_shadow_quarantine_learned(slot->list_id, slot->policy_ptr, slot->bss_ptr);
    }
    bool b2_ok = vb_ok && cb_ok && geom_ok && !dyn_quarantined && !attachment_feedback_loop &&
                 slot->policy_ptr != 0ULL && slot->bss_ptr != 0ULL &&
                 ldr.vb_count <= me1::Ue3BpActiveLeader::kMaxVbMaps &&
                 ldr.cb_count <= me1::Ue3BpActiveLeader::kMaxCbMaps;
    if (b2_ok) {
        for (const auto& w : set_writes) {
            if (w.descriptorCount != 1u) {
                b2_ok = false;
                break;
            }
        }
    }
    Ue3BpCachedImgRef cached_imgs[Ue3BpB2Entry::kMaxImgs]{};
    uint32_t cached_img_n = 0u;
    if (b2_ok && bound_imgs != nullptr) {
        for (uint32_t u = 0u; u < bound_img_count; ++u) {
            const auto iid = bound_imgs[u];
            auto* img_ptr = ctx.texture_cache->TryGetRegisteredImageNoTouch(iid);
            if (!img_ptr) {
                b2_ok = false;
                break;
            }
            const auto& img = *img_ptr;
            if (img.binding.is_target != 0u) {
                continue;
            }
            if (img.binding.needs_rebind != 0u || img.binding.force_general != 0u ||
                img.backing == nullptr || cached_img_n >= Ue3BpB2Entry::kMaxImgs) {
                b2_ok = false;
                break;
            }
            cached_imgs[cached_img_n].image_id = iid;
            cached_imgs[cached_img_n].image_uid = img.image_uid;
            cached_imgs[cached_img_n].expected_layout = img.backing->state.layout;
            cached_imgs[cached_img_n].guest_addr = img.info.guest_address;
            cached_imgs[cached_img_n].guest_size = img.info.guest_size;
            ++cached_img_n;
        }
    }

    auto& b2e = g_ue3_bp_dyn_b2_table[store_res.set_idx][store_res.way];
    if (ctx.active_b2_entry == &b2e || ctx.last_b2_entry == &b2e) {
        ctx.ClearB2State();
    }
    if (b2_ok) {
        b2e.valid = true;
        if (ctx.scheduler && ctx.scheduler->IsRendering()) {
            b2e.render_state = ctx.scheduler->GetRenderState();
            for (u32 cb = 0u; cb < b2e.render_state.num_color_attachments; ++cb) {
                b2e.render_state.color_attachments[cb].is_clear = false;
            }
            b2e.render_state.depth_stencil_attachment.depth_clear = false;
            b2e.render_state.depth_stencil_attachment.stencil_clear = false;
            b2e.has_render_state = true;
        } else {
            b2e.render_state = {};
            b2e.has_render_state = false;
        }
        Ue3BpCaptureRtAddrs(regs, gkey.mrt_mask, b2e);
        b2e.key = b1_key;
        b2e.ldr = ldr;
        b2e.pipeline = pipeline;
        b2e.gfx_cache_epoch = ctx.pipeline_cache->GetGraphicsCacheEpoch();
        b2e.sampler_epoch = ctx.texture_cache->GetSamplerEpoch();
        b2e.layout = pipeline->GetLayout();
        b2e.set_writes = set_writes;
        b2e.buf_infos.clear();
        b2e.img_infos.clear();
        b2e.texel_views.clear();
        b2e.buf_infos.reserve(set_writes.size());
        b2e.img_infos.reserve(set_writes.size());
        b2e.texel_views.reserve(set_writes.size());
        b2e.cb_buf_info_indices.assign(ldr.cb_count, 0u);
        for (uint32_t wi = 0u; wi < static_cast<uint32_t>(set_writes.size()); ++wi) {
            auto& w = b2e.set_writes[wi];
            if (w.pBufferInfo) {
                const uint32_t bi = static_cast<uint32_t>(b2e.buf_infos.size());
                b2e.buf_infos.push_back(*w.pBufferInfo);
                for (uint32_t ci = 0u; ci < ldr.cb_count; ++ci) {
                    if (cb_sw_indices[ci] == wi) {
                        b2e.cb_buf_info_indices[ci] = bi;
                    }
                }
            } else if (w.pImageInfo) {
                b2e.img_infos.push_back(*w.pImageInfo);
            } else if (w.pTexelBufferView) {
                b2e.texel_views.push_back(*w.pTexelBufferView);
            }
        }
        b2e.RebasePointers();
        b2e.img_count = cached_img_n;
        for (uint32_t u = 0u; u < cached_img_n; ++u) {
            b2e.imgs[u] = cached_imgs[u];
        }
        b2e.has_dyn_vi = ctx.instance->IsVertexInputDynamicState();
        if (b2e.has_dyn_vi) {
            b2e.vi_bindings.assign(bindings.begin(), bindings.end());
            b2e.vi_attrs.assign(attrs.begin(), attrs.end());
        } else {
            b2e.vi_bindings.clear();
            b2e.vi_attrs.clear();
        }
        if (ue3_bp_shadow_mark_learned_sz || ue3_bp_shadow_mark_learned) {
            uint32_t req_vb_mask = 0u;
            uint32_t req_cb_vs_mask = 0u;
            uint32_t req_cb_ps_mask = 0u;
            uint64_t req_cb_vs_min_sz = 0ULL;
            uint64_t req_cb_ps_min_sz = 0ULL;
            for (uint32_t i = 0u; i < ldr.vb_count; ++i) {
                if (ldr.vbs[i].stream_s < me1::kUe3BpMaxVbs) {
                    req_vb_mask |= (1u << ldr.vbs[i].stream_s);
                }
            }
            for (uint32_t i = 0u; i < ldr.cb_count; ++i) {
                if (ldr.cbs[i].is_ps == 2u) {
                    continue; // live ClipPlanes do not depend on captured CB slots
                }
                if (ldr.cbs[i].prod_slot < me1::kUe3BpMaxCbs) {
                    const uint32_t ps = ldr.cbs[i].prod_slot;
                    const uint64_t sz = (ldr.cbs[i].size > 0xffffu) ? 0xffffULL : ldr.cbs[i].size;
                    if (ldr.cbs[i].is_ps == 1u) {
                        req_cb_ps_mask |= (1u << ps);
                        const uint64_t prev = (req_cb_ps_min_sz >> (ps * 16u)) & 0xffffULL;
                        if (sz > prev) {
                            req_cb_ps_min_sz = (req_cb_ps_min_sz & ~(0xffffULL << (ps * 16u))) |
                                               (sz << (ps * 16u));
                        }
                    } else {
                        req_cb_vs_mask |= (1u << ps);
                        const uint64_t prev = (req_cb_vs_min_sz >> (ps * 16u)) & 0xffffULL;
                        if (sz > prev) {
                            req_cb_vs_min_sz = (req_cb_vs_min_sz & ~(0xffffULL << (ps * 16u))) |
                                               (sz << (ps * 16u));
                        }
                    }
                }
            }
            if (ue3_bp_shadow_mark_learned_sz) {
                ue3_bp_shadow_mark_learned_sz(b1_key.list_id, b1_key.policy_ptr, b1_key.bss_ptr,
                                              req_vb_mask, req_cb_vs_mask, req_cb_ps_mask,
                                              req_cb_vs_min_sz, req_cb_ps_min_sz);
            } else {
                ue3_bp_shadow_mark_learned(b1_key.list_id, b1_key.policy_ptr, b1_key.bss_ptr,
                                           req_vb_mask, req_cb_vs_mask, req_cb_ps_mask);
            }
        }
    } else {
        b2e.Clear();
        if (ue3_bp_shadow_unmark_learned) {
            ue3_bp_shadow_unmark_learned(b1_key.list_id, b1_key.policy_ptr, b1_key.bss_ptr);
        }
    }
    release_slot();
}

void Ue3BpActiveOnLeaderDraw(const GraphicsPipeline* pipeline, const AmdGpu::Regs& regs,
                             const Pipeline::DescriptorWrites& set_writes,
                             const Shader::PushData& push_data, bool is_indexed,
                             bool attachment_feedback_loop, s32 vertex_offset,
                             u32 instance_offset, const VideoCore::ImageId* bound_imgs,
                             uint32_t bound_img_count) noexcept {
    g_ue3_bp_active_ctx.ClearB2State();
    if (!g_ue3_bp_active.pending_leader) {
        Ue3BpActiveInvalidate();
        return;
    }

    const uint32_t pass_seq = g_ue3_bp_active.pending_pass_seq;
    const uint32_t group_id = g_ue3_bp_active.pending_group_id;
    const uint32_t slot_idx = g_ue3_bp_active.pending_slot_idx;
    const uint64_t dcb_base = g_ue3_bp_active.pending_dcb_base;
    g_ue3_bp_active.pending_leader = false;
    g_ue3_bp_active.pending_slot_idx = me1::kUe3BpSlotNone;

    const me1::Ue3BpShadowSlot* slot =
        (slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_acquire_slot)
            ? ue3_bp_shadow_acquire_slot(slot_idx)
            : nullptr;
    auto release_slot = [&]() noexcept {
        if (slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_release_slot) {
            ue3_bp_shadow_release_slot(slot_idx);
        }
    };

    auto& ctx = g_ue3_bp_active_ctx;
    if (!is_indexed || !pipeline || !slot || attachment_feedback_loop || !ctx.rasterizer ||
        !ctx.begin_rendering_fn || !ctx.update_dynamic_state_fn || !ctx.instance ||
        !ctx.scheduler || !ctx.buffer_cache || !ctx.liverpool || !ctx.memory) {
        ++g_ue3_bp_active.ldr_rej_null;
        g_ue3_bp_active.Invalidate();
        release_slot();
        return;
    }

    me1::Ue3BpActiveLeader ldr{};

    // 1. Map leader VBs from CP guest_buffers to producer streams 0..3.
    Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> attrs;
    Vulkan::VertexInputs<vk::VertexInputBindingDescription2EXT> bindings;
    Vulkan::VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors;
    Vulkan::VertexInputs<AmdGpu::Buffer> guest_buffers;
    pipeline->GetVertexInputs(attrs, bindings, divisors, guest_buffers,
                              regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1);
    const uint32_t vb_n = static_cast<uint32_t>(guest_buffers.size());
    if (vb_n == 0u || vb_n > me1::Ue3BpActiveLeader::kMaxVbMaps) {
        ++g_ue3_bp_active.ldr_rej_vb;
        g_ue3_bp_active.Invalidate();
        release_slot();
        return;
    }
    me1::Ue3BpShadowCpVb cp_vbs[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
    uint32_t cp_vb_sizes[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
    for (uint32_t i = 0u; i < vb_n; ++i) {
        cp_vbs[i].addr = guest_buffers[i].base_address;
        cp_vbs[i].stride = static_cast<uint32_t>(guest_buffers[i].GetStride());
        const u64 raw_sz = guest_buffers[i].GetSize();
        cp_vb_sizes[i] = (raw_sz > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(raw_sz);
    }
    if (!me1::Ue3BpActiveState::MapLeaderVbs(*slot, cp_vbs, cp_vb_sizes, vb_n, ldr.vbs,
                                           ldr.vb_count)) {
        ++g_ue3_bp_active.ldr_rej_vb;
        g_ue3_bp_active.Invalidate();
        release_slot();
        return;
    }

    // 2. Map leader VS/PS read-only CBs to unified dstBinding + PushData buf_idx + producer slot.
    std::vector<uint32_t> sbo_write_indices;
    sbo_write_indices.reserve(16);
    for (uint32_t wi = 0u; wi < static_cast<uint32_t>(set_writes.size()); ++wi) {
        if (set_writes[wi].descriptorType == vk::DescriptorType::eStorageBuffer) {
            sbo_write_indices.push_back(wi);
        }
    }
    uint32_t total_stage_bufs = 0u;
    for (const auto* stage : pipeline->GetStages()) {
        if (stage) {
            total_stage_bufs += static_cast<uint32_t>(stage->buffers.size());
        }
    }
    if (total_stage_bufs != static_cast<uint32_t>(sbo_write_indices.size())) {
        ++g_ue3_bp_active.ldr_rej_sbo;
        g_ue3_bp_active.Invalidate();
        release_slot();
        return;
    }

    uint32_t cb_sw_indices[me1::Ue3BpActiveLeader::kMaxCbMaps]{};
    uint32_t k = 0u;
    uint32_t vs_pref = 0u;
    uint32_t ps_pref = 0u;
    for (const auto* stage : pipeline->GetStages()) {
        if (!stage) {
            continue;
        }
        const bool is_vs = (stage->l_stage == Shader::LogicalStage::Vertex);
        const bool is_ps = (stage->l_stage == Shader::LogicalStage::Fragment);
        for (const auto& desc : stage->buffers) {
            if ((is_vs || is_ps) && !desc.IsSpecial() && !desc.is_written && !desc.is_formatted) {
                const auto vsharp = desc.GetSharp(*stage);
                if (vsharp.base_address != 0 && vsharp.GetSize() > 0) {
                    const u64 clamped =
                        ctx.memory->ClampRangeSize(vsharp.base_address, vsharp.GetSize());
                    if (clamped > 0) {
                        if (clamped > me1::kUe3BpCbMaxBytes ||
                            ldr.cb_count >= me1::Ue3BpActiveLeader::kMaxCbMaps) {
                            ++g_ue3_bp_active.ldr_rej_sz;
                            g_ue3_bp_active.Invalidate();
                            release_slot();
                            return;
                        }
#ifdef __SWITCH__
                        const uint8_t* cp_ptr = T8::GuestCast<const uint8_t*>(vsharp.base_address);
#else
                        const uint8_t* cp_ptr = reinterpret_cast<const uint8_t*>(
                            static_cast<uintptr_t>(vsharp.base_address));
#endif
                        const uint32_t cp_sz = static_cast<uint32_t>(clamped);
                        uint32_t prod_slot = 0u;
                        const uint32_t pref = is_ps ? ps_pref++ : vs_pref++;
                        const auto* prod_arr = is_ps ? slot->cb_ps : slot->cb_vs;
                        const uint8_t* cb_blob =
                            ue3_bp_shadow_get_cb_blob ? ue3_bp_shadow_get_cb_blob() : nullptr;
                        if (!me1::Ue3BpActiveState::MatchStageCbSlot(prod_arr, cp_ptr, cp_sz, pref,
                                                                     prod_slot, cb_blob)) {
                            ++g_ue3_bp_active.ldr_rej_cb;
                            g_ue3_bp_active.Invalidate();
                            release_slot();
                            return;
                        }
                        const uint32_t sw_idx = sbo_write_indices[k];
                        auto& cmap = ldr.cbs[ldr.cb_count];
                        cmap.dst_binding = set_writes[sw_idx].dstBinding;
                        cmap.buf_idx = k;
                        cmap.prod_slot = prod_slot;
                        cmap.size = cp_sz;
                        cmap.is_ps = is_ps ? 1u : 0u;
                        cb_sw_indices[ldr.cb_count] = sw_idx;
                        ++ldr.cb_count;
                    }
                }
            }
            ++k;
        }
    }

    // 3. Save leader pipeline/RP/dynamic state, full descriptor writes, and push_data delta.
    const auto cur_cmdbuf = ctx.scheduler->CommandBuffer();
    ldr.pass_seq = pass_seq;
    ldr.group_id = group_id;
    ldr.dcb_base = dcb_base;
    ldr.rp_gen = ctx.scheduler->GetRenderPassGen();
    ldr.rp_dirty = false;
    ldr.cmdbuf_handle = static_cast<uint64_t>(
        reinterpret_cast<uintptr_t>(static_cast<VkCommandBuffer>(cur_cmdbuf)));
    ldr.pipeline_ptr = reinterpret_cast<uintptr_t>(pipeline);
    ldr.uses_push_descriptors = set_writes.size() < ctx.instance->MaxPushDescriptors();
    ldr.base_vertex = vertex_offset;
    ldr.instance_offset = instance_offset;
    const auto cull = LiverpoolToVK::IsPrimitiveCulled(regs.primitive_type)
                          ? LiverpoolToVK::CullMode(regs.polygon_control.CullingMode())
                          : vk::CullModeFlagBits::eNone;
    const auto ff = LiverpoolToVK::FrontFace(regs.polygon_control.front_face);
    ldr.last_cull_mode = static_cast<uint32_t>(cull);
    ldr.last_front_face = static_cast<uint32_t>(ff);
    ldr.valid = true;

    ctx.leader_cmdbuf = cur_cmdbuf;
    ctx.leader_layout = pipeline->GetLayout();
    ctx.leader_push_data = push_data;
    ctx.follower_push_data = push_data;
    for (uint32_t i = 0u; i < ldr.cb_count; ++i) {
        ctx.follower_push_data.AddOffset(ldr.cbs[i].buf_idx, 0u);
    }
    ctx.push_data_needs_update =
        (std::memcmp(&ctx.leader_push_data, &ctx.follower_push_data, sizeof(Shader::PushData)) !=
         0);
    ctx.push_data_updated = false;

    // Always capture full descriptor writes so the recovery path can rebind everything
    // (including textures/samplers/SSBOs) after EndRendering / Flush / cmdbuf change.
    ctx.leader_set_writes = set_writes;
    ctx.leader_buf_infos.clear();
    ctx.leader_img_infos.clear();
    ctx.leader_texel_views.clear();
    ctx.leader_buf_infos.reserve(set_writes.size());
    ctx.leader_img_infos.reserve(set_writes.size());
    ctx.leader_texel_views.reserve(set_writes.size());
    ctx.cb_buf_info_indices.assign(ldr.cb_count, 0u);
    for (uint32_t wi = 0u; wi < static_cast<uint32_t>(set_writes.size()); ++wi) {
        auto& w = ctx.leader_set_writes[wi];
        if (w.pBufferInfo) {
            const uint32_t bi = static_cast<uint32_t>(ctx.leader_buf_infos.size());
            ctx.leader_buf_infos.push_back(*w.pBufferInfo);
            for (uint32_t ci = 0u; ci < ldr.cb_count; ++ci) {
                if (cb_sw_indices[ci] == wi) {
                    ctx.cb_buf_info_indices[ci] = bi;
                }
            }
        } else if (w.pImageInfo) {
            ctx.leader_img_infos.push_back(*w.pImageInfo);
        } else if (w.pTexelBufferView) {
            ctx.leader_texel_views.push_back(*w.pTexelBufferView);
        }
    }
    uint32_t bi = 0u;
    uint32_t ii = 0u;
    uint32_t ti = 0u;
    for (auto& w : ctx.leader_set_writes) {
        if (w.pBufferInfo) {
            w.pBufferInfo = &ctx.leader_buf_infos[bi++];
        } else if (w.pImageInfo) {
            w.pImageInfo = &ctx.leader_img_infos[ii++];
        } else if (w.pTexelBufferView) {
            w.pTexelBufferView = &ctx.leader_texel_views[ti++];
        }
    }

    // Shadow leader material/resource reuse hash (pipeline + sorted image/sampler descriptors).
    {
        me1::Ue3BpActiveState::LdrMatImgDesc mat_imgs[64]{};
        uint32_t mat_img_n = 0u;
        for (const auto& w : set_writes) {
            if (w.pImageInfo) {
                const uint32_t cnt = (w.descriptorCount > 0u) ? w.descriptorCount : 1u;
                for (uint32_t d = 0u; d < cnt && mat_img_n < 64u; ++d) {
                    const auto& info = w.pImageInfo[d];
                    mat_imgs[mat_img_n].binding = w.dstBinding;
                    mat_imgs[mat_img_n].image_view = static_cast<uint64_t>(
                        reinterpret_cast<uintptr_t>(static_cast<VkImageView>(info.imageView)));
                    mat_imgs[mat_img_n].sampler = static_cast<uint64_t>(
                        reinterpret_cast<uintptr_t>(static_cast<VkSampler>(info.sampler)));
                    ++mat_img_n;
                }
            }
        }
        const uint64_t mat_hash =
            me1::Ue3BpActiveState::ComputeLeaderMatHash(ldr.pipeline_ptr, mat_imgs, mat_img_n);
        g_ue3_bp_active.RecordLeaderMat(mat_hash, pass_seq);

        // Carbon Fase B1/B2 leader cache store (keyed by list_id, policy_ptr, bss_ptr).
        Ue3BpB2SyncGfxEpoch();
        const auto& gkey = pipeline->GetGraphicsKey();
        uint64_t color_samples_packed = 0ULL;
        std::memcpy(&color_samples_packed, gkey.color_samples.data(),
                    sizeof(color_samples_packed));
        me1::Ue3BpActiveState::LdrB1Key b1_key{};
        b1_key.policy_ptr = slot->policy_ptr;
        b1_key.bss_ptr = slot->bss_ptr;
        b1_key.color_samples = color_samples_packed;
        b1_key.list_id = slot->list_id;
        b1_key.mrt_mask = gkey.mrt_mask;

        uint32_t img_uids[me1::Ue3BpActiveState::kLdrB1MaxUids]{};
        const uint32_t uid_n = (bound_imgs != nullptr)
                                   ? ((bound_img_count < me1::Ue3BpActiveState::kLdrB1MaxUids)
                                          ? bound_img_count
                                          : me1::Ue3BpActiveState::kLdrB1MaxUids)
                                   : 0u;
        for (uint32_t u = 0u; u < uid_n; ++u) {
            img_uids[u] = bound_imgs[u].index;
        }
        const auto store_res =
            g_ue3_bp_active.RecordLeaderB1(b1_key, ldr, mat_imgs, mat_img_n, img_uids, uid_n);
        if (store_res.evicted) {
            g_ue3_bp_b2_table[store_res.set_idx][store_res.way].Clear();
            if (ue3_bp_shadow_unmark_learned) {
                ue3_bp_shadow_unmark_learned(store_res.evicted_key.list_id,
                                             store_res.evicted_key.policy_ptr,
                                             store_res.evicted_key.bss_ptr);
            }
        }

        // B2 cacheability guards: reject non-CB SSBO writes, descriptorCount != 1,
        // >16 sampled images, or any sampled image needing rebind/force_general/null backing.
        bool b2_ok = (ctx.texture_cache != nullptr && ctx.pipeline_cache != nullptr &&
                      !attachment_feedback_loop && slot->policy_ptr != 0ULL &&
                      slot->bss_ptr != 0ULL && ldr.vb_count <= me1::Ue3BpActiveLeader::kMaxVbMaps &&
                      ldr.cb_count <= me1::Ue3BpActiveLeader::kMaxCbMaps);
        if (b2_ok) {
            for (const auto* stage : pipeline->GetStages()) {
                if (!stage) {
                    continue;
                }
                for (const auto& desc : stage->buffers) {
                    if (!desc.IsSpecial() && desc.is_written) {
                        b2_ok = false;
                        break;
                    }
                }
                if (!b2_ok) {
                    break;
                }
            }
        }
        if (b2_ok) {
            for (const auto& w : set_writes) {
                if (w.descriptorCount != 1u) {
                    b2_ok = false;
                    break;
                }
            }
        }
        Ue3BpCachedImgRef cached_imgs[Ue3BpB2Entry::kMaxImgs]{};
        uint32_t cached_img_n = 0u;
        if (b2_ok && bound_imgs != nullptr) {
            for (uint32_t u = 0u; u < bound_img_count; ++u) {
                const auto iid = bound_imgs[u];
                auto* img_ptr = ctx.texture_cache->TryGetRegisteredImageNoTouch(iid);
                if (!img_ptr) {
                    b2_ok = false;
                    break;
                }
                const auto& img = *img_ptr;
                if (img.binding.is_target != 0u) {
                    // Render targets / depth targets are bound & validated by BeginRendering.
                    continue;
                }
                if (img.binding.needs_rebind != 0u || img.binding.force_general != 0u ||
                    img.backing == nullptr || cached_img_n >= Ue3BpB2Entry::kMaxImgs) {
                    b2_ok = false;
                    break;
                }
                cached_imgs[cached_img_n].image_id = iid;
                cached_imgs[cached_img_n].image_uid = img.image_uid;
                cached_imgs[cached_img_n].expected_layout = img.backing->state.layout;
                cached_imgs[cached_img_n].guest_addr = img.info.guest_address;
                cached_imgs[cached_img_n].guest_size = img.info.guest_size;
                ++cached_img_n;
            }
        }
        auto& b2e = g_ue3_bp_b2_table[store_res.set_idx][store_res.way];
        if (b2_ok) {
            b2e.valid = true;
            if (ctx.scheduler && ctx.scheduler->IsRendering()) {
                b2e.render_state = ctx.scheduler->GetRenderState();
                for (u32 cb = 0u; cb < b2e.render_state.num_color_attachments; ++cb) {
                    b2e.render_state.color_attachments[cb].is_clear = false;
                }
                b2e.render_state.depth_stencil_attachment.depth_clear = false;
                b2e.render_state.depth_stencil_attachment.stencil_clear = false;
                b2e.has_render_state = true;
            } else {
                b2e.render_state = {};
                b2e.has_render_state = false;
            }
            Ue3BpCaptureRtAddrs(regs, gkey.mrt_mask, b2e);
            b2e.key = b1_key;
            b2e.ldr = ldr;
            b2e.pipeline = pipeline;
            b2e.gfx_cache_epoch = ctx.pipeline_cache->GetGraphicsCacheEpoch();
            b2e.sampler_epoch = ctx.texture_cache->GetSamplerEpoch();
            b2e.layout = ctx.leader_layout;
            b2e.set_writes = ctx.leader_set_writes;
            b2e.buf_infos = ctx.leader_buf_infos;
            b2e.img_infos = ctx.leader_img_infos;
            b2e.texel_views = ctx.leader_texel_views;
            b2e.cb_buf_info_indices = ctx.cb_buf_info_indices;
            b2e.RebasePointers();
            b2e.img_count = cached_img_n;
            for (uint32_t u = 0u; u < cached_img_n; ++u) {
                b2e.imgs[u] = cached_imgs[u];
            }
            b2e.has_dyn_vi = ctx.instance->IsVertexInputDynamicState();
            if (b2e.has_dyn_vi) {
                b2e.vi_bindings.assign(bindings.begin(), bindings.end());
                b2e.vi_attrs.assign(attrs.begin(), attrs.end());
            } else {
                b2e.vi_bindings.clear();
                b2e.vi_attrs.clear();
            }
            if (ue3_bp_shadow_mark_learned_sz || ue3_bp_shadow_mark_learned) {
                uint32_t req_vb_mask = 0u;
                uint32_t req_cb_vs_mask = 0u;
                uint32_t req_cb_ps_mask = 0u;
                uint64_t req_cb_vs_min_sz = 0ULL;
                uint64_t req_cb_ps_min_sz = 0ULL;
                for (uint32_t i = 0u; i < ldr.vb_count; ++i) {
                    if (ldr.vbs[i].stream_s < me1::kUe3BpMaxVbs) {
                        req_vb_mask |= (1u << ldr.vbs[i].stream_s);
                    }
                }
                for (uint32_t i = 0u; i < ldr.cb_count; ++i) {
                    if (ldr.cbs[i].is_ps == 2u) {
                        continue;
                    }
                    if (ldr.cbs[i].prod_slot < me1::kUe3BpMaxCbs) {
                        const uint32_t ps = ldr.cbs[i].prod_slot;
                        const uint64_t sz =
                            (ldr.cbs[i].size > 0xffffu) ? 0xffffULL : ldr.cbs[i].size;
                        if (ldr.cbs[i].is_ps == 1u) {
                            req_cb_ps_mask |= (1u << ps);
                            const uint64_t prev = (req_cb_ps_min_sz >> (ps * 16u)) & 0xffffULL;
                            if (sz > prev) {
                                req_cb_ps_min_sz =
                                    (req_cb_ps_min_sz & ~(0xffffULL << (ps * 16u))) |
                                    (sz << (ps * 16u));
                            }
                        } else {
                            req_cb_vs_mask |= (1u << ps);
                            const uint64_t prev = (req_cb_vs_min_sz >> (ps * 16u)) & 0xffffULL;
                            if (sz > prev) {
                                req_cb_vs_min_sz =
                                    (req_cb_vs_min_sz & ~(0xffffULL << (ps * 16u))) |
                                    (sz << (ps * 16u));
                            }
                        }
                    }
                }
                if (ue3_bp_shadow_mark_learned_sz) {
                    ue3_bp_shadow_mark_learned_sz(b1_key.list_id, b1_key.policy_ptr,
                                                  b1_key.bss_ptr, req_vb_mask, req_cb_vs_mask,
                                                  req_cb_ps_mask, req_cb_vs_min_sz,
                                                  req_cb_ps_min_sz);
                } else {
                    ue3_bp_shadow_mark_learned(b1_key.list_id, b1_key.policy_ptr, b1_key.bss_ptr,
                                               req_vb_mask, req_cb_vs_mask, req_cb_ps_mask);
                }
            }
        } else {
            b2e.Clear();
            if (ue3_bp_shadow_unmark_learned) {
                ue3_bp_shadow_unmark_learned(b1_key.list_id, b1_key.policy_ptr, b1_key.bss_ptr);
            }
        }
    }

    g_ue3_bp_active.leader = ldr;
    ++g_ue3_bp_active.leaders;
    release_slot();
}

void Ue3BpActiveExecuteFollower(uint32_t pass_seq, uint32_t group_id,
                                [[maybe_unused]] uint32_t ordinal, uint32_t slot_idx,
                                uint64_t dcb_base) noexcept {
    const me1::Ue3BpShadowSlot* slot =
        (slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_acquire_slot)
            ? ue3_bp_shadow_acquire_slot(slot_idx)
            : nullptr;
    auto release_slot = [&]() noexcept {
        if (slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_release_slot) {
            ue3_bp_shadow_release_slot(slot_idx);
        }
    };

    auto& ctx = g_ue3_bp_active_ctx;
    if (!ctx.rasterizer || !ctx.begin_rendering_fn || !ctx.update_dynamic_state_fn ||
        !ctx.instance || !ctx.scheduler || !ctx.buffer_cache || !ctx.liverpool) {
        ++g_ue3_bp_active.discard;
        release_slot();
        return;
    }

    if (!g_ue3_bp_active.ValidateFollower(pass_seq, group_id, dcb_base,
                                          ctx.scheduler->GetRenderPassGen(), slot)) {
        release_slot();
        return;
    }

    auto& ldr = g_ue3_bp_active.leader;

#if defined(ME1_UE3_BP_INJECT_RP_BREAK) && ME1_UE3_BP_INJECT_RP_BREAK
    static uint64_t s_rp_break_seen = 0ULL;
    static uint64_t s_rp_break_pending = 0ULL;
    static uint32_t s_rp_break_phase = 0u;
    static uint32_t s_rp_break_after_p1 = 0u;
    ++s_rp_break_seen;
    if ((s_rp_break_seen % 128ULL) == 0ULL) {
        ++s_rp_break_pending;
    }
    bool inject_rp_pre = false;
    bool inject_rp_post = false;
    if (s_rp_break_pending > 0ULL) {
        const uint32_t bucket = s_rp_break_phase % 3u;
        const bool ord_match = (bucket == 0u && ordinal == 1u) ||
                               (bucket == 1u && ordinal == 2u) ||
                               (bucket == 2u && ordinal >= 3u);
        if (ord_match || s_rp_break_pending > 2ULL) {
            --s_rp_break_pending;
            ++s_rp_break_phase;
            if ((s_rp_break_after_p1++ & 1u) == 0u) {
                inject_rp_pre = true;
            } else {
                inject_rp_post = true;
            }
        }
    }
    if (inject_rp_pre && ctx.scheduler->IsRendering()) {
        ctx.scheduler->EndRendering();
    }
#endif

    // Phase 1: Upload CBs into stream buffer and obtain all VBs + IB BEFORE committing draw.
    vk::Buffer stream_handle{};
    uint64_t cb_base_offset = 0ULL;
    uint32_t cb_rel_offsets[me1::Ue3BpActiveLeader::kMaxCbMaps]{};
    if (ldr.cb_count > 0u) {
        T8_CP_PROF_SCOPE(Ue3Bp_CbMapCopy);
        const uint32_t align = std::max<uint32_t>(ctx.instance->StorageMinAlignment(), 256u);
        uint32_t total_cb_bytes = 0u;
        for (uint32_t i = 0u; i < ldr.cb_count; ++i) {
            cb_rel_offsets[i] = total_cb_bytes;
            total_cb_bytes += Common::AlignUp(ldr.cbs[i].size, align);
        }
        auto& stream = ctx.buffer_cache->GetUtilityBuffer(VideoCore::MemoryUsage::Stream);
        const auto [dst_ptr, base_off] = stream.Map(total_cb_bytes, align);
        const uint8_t* cb_blob = ue3_bp_shadow_get_cb_blob ? ue3_bp_shadow_get_cb_blob() : nullptr;
        for (uint32_t i = 0u; i < ldr.cb_count; ++i) {
            const auto& cb = (ldr.cbs[i].is_ps != 0u) ? slot->cb_ps[ldr.cbs[i].prod_slot]
                                                      : slot->cb_vs[ldr.cbs[i].prod_slot];
            if (cb_blob != nullptr && cb.blob_off <= me1::kUe3BpCbBlobBytes &&
                ldr.cbs[i].size <= (me1::kUe3BpCbBlobBytes - cb.blob_off)) {
                std::memcpy(dst_ptr + cb_rel_offsets[i], cb_blob + cb.blob_off, ldr.cbs[i].size);
            } else {
                std::memset(dst_ptr + cb_rel_offsets[i], 0, ldr.cbs[i].size);
            }
        }
        stream.Commit();
        stream_handle = stream.Handle();
        cb_base_offset = base_off;
    }

    vk::Buffer vb_handles[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
    vk::DeviceSize vb_offsets[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
    vk::DeviceSize vb_sizes[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
    vk::DeviceSize vb_strides[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
    const uint32_t idx_count = slot->num_prims * 3u;
    const uint32_t idx_w = (slot->ib_fmt == 1u || slot->ib_fmt == 4u) ? 4u : 2u;
    const VAddr ib_eff = slot->ib_guest_addr + static_cast<uint64_t>(slot->first_index) * idx_w;
    const uint32_t ib_bytes = idx_count * idx_w;
    const vk::IndexType idx_type =
        (idx_w == 2u) ? vk::IndexType::eUint16 : vk::IndexType::eUint32;
    vk::Buffer ib_handle{};
    vk::DeviceSize ib_off = 0u;
    {
        T8_CP_PROF_SCOPE(Ue3Bp_VbIbObtain);
        for (uint32_t i = 0u; i < ldr.vb_count; ++i) {
            const uint32_t s = ldr.vbs[i].stream_s;
            const VAddr vb_addr = slot->vb[s].addr + ldr.vbs[i].attr_offset;
            const uint32_t vb_sz =
                me1::Ue3BpActiveState::ComputeFollowerVbSize(*slot, ldr.vbs[i]);
            const auto [vk_buf, off] = ctx.buffer_cache->ObtainBuffer(vb_addr, vb_sz, false);
            vb_handles[i] = vk_buf->Handle();
            vb_offsets[i] = off;
            vb_sizes[i] = vb_sz;
            vb_strides[i] = ldr.vbs[i].stride;
        }
        const auto [ib_buf, ib_o] = ctx.buffer_cache->ObtainBuffer(ib_eff, ib_bytes, false);
        ib_handle = ib_buf->Handle();
        ib_off = ib_o;
    }

    const auto& regs = ctx.liverpool->regs;
    AmdGpu::PolygonControl pc = regs.polygon_control;
    if (slot->poly_ctrl_valid != 0u) {
        static_assert(sizeof(pc) == sizeof(slot->poly_ctrl_raw));
        std::memcpy(&pc, &slot->poly_ctrl_raw, sizeof(pc));
    }
    const auto cur_cull = LiverpoolToVK::IsPrimitiveCulled(regs.primitive_type)
                              ? LiverpoolToVK::CullMode(pc.CullingMode())
                              : vk::CullModeFlagBits::eNone;
    const auto cur_ff = LiverpoolToVK::FrontFace(pc.front_face);
    const uint32_t num_inst = (slot->num_instances > 0u) ? slot->num_instances : 1u;

#if defined(ME1_UE3_BP_INJECT_RP_BREAK) && ME1_UE3_BP_INJECT_RP_BREAK
    if (inject_rp_post && ctx.scheduler->IsRendering()) {
        ctx.scheduler->EndRendering();
    }
#endif

    // Phase 2: Execute fast path if RP & cmdbuf are intact, or recover (never discard).
    const auto cmdbuf = ctx.scheduler->CommandBuffer();
    const uint64_t cur_cmdbuf_h = static_cast<uint64_t>(
        reinterpret_cast<uintptr_t>(static_cast<VkCommandBuffer>(cmdbuf)));
    const uint64_t cur_rp_gen = ctx.scheduler->GetRenderPassGen();

    if (!g_ue3_bp_active.NeedsRecovery(cur_rp_gen, cur_cmdbuf_h) && cmdbuf == ctx.leader_cmdbuf) {
        {
            T8_CP_PROF_SCOPE(Ue3Bp_DescPush);
            if (static_cast<uint32_t>(cur_cull) != ldr.last_cull_mode ||
                static_cast<uint32_t>(cur_ff) != ldr.last_front_face) {
                auto& ds = ctx.scheduler->GetDynamicState();
                if (static_cast<uint32_t>(cur_cull) != ldr.last_cull_mode) {
                    cmdbuf.setCullMode(cur_cull);
                    ds.cull_mode = cur_cull;
                    ds.dirty_state.cull_mode = false;
                    ldr.last_cull_mode = static_cast<uint32_t>(cur_cull);
                }
                if (static_cast<uint32_t>(cur_ff) != ldr.last_front_face) {
                    cmdbuf.setFrontFace(cur_ff);
                    ds.front_face = cur_ff;
                    ds.dirty_state.front_face = false;
                    ldr.last_front_face = static_cast<uint32_t>(cur_ff);
                }
#ifdef ME1_F1_DYN_DIRTY
                Me1F1DynDirtyMarkAll();
#endif
                ++g_ue3_bp_active.cull_upd;
            }

            if (ldr.cb_count > 0u) {
                if (ldr.uses_push_descriptors) {
                    vk::DescriptorBufferInfo cb_infos[me1::Ue3BpActiveLeader::kMaxCbMaps]{};
                    vk::WriteDescriptorSet cb_writes[me1::Ue3BpActiveLeader::kMaxCbMaps]{};
                    for (uint32_t i = 0u; i < ldr.cb_count; ++i) {
                        cb_infos[i] = vk::DescriptorBufferInfo{
                            .buffer = stream_handle,
                            .offset = cb_base_offset + cb_rel_offsets[i],
                            .range = ldr.cbs[i].size,
                        };
                        cb_writes[i] = vk::WriteDescriptorSet{
                            .dstSet = VK_NULL_HANDLE,
                            .dstBinding = ldr.cbs[i].dst_binding,
                            .dstArrayElement = 0u,
                            .descriptorCount = 1u,
                            .descriptorType = vk::DescriptorType::eStorageBuffer,
                            .pBufferInfo = &cb_infos[i],
                        };
                    }
                    Pipeline::InvalidateDescriptorSetCache();
                    cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eGraphics, ctx.leader_layout,
                                                0u, ldr.cb_count, cb_writes);
                    if (ctx.push_data_needs_update && !ctx.push_data_updated) {
                        cmdbuf.pushConstants(ctx.leader_layout, AllGraphicsStageBits, 0u,
                                             sizeof(Shader::PushData), &ctx.follower_push_data);
                        ctx.push_data_updated = true;
                    }
                } else {
                    for (uint32_t i = 0u; i < ldr.cb_count; ++i) {
                        ctx.leader_buf_infos[ctx.cb_buf_info_indices[i]] = vk::DescriptorBufferInfo{
                            .buffer = stream_handle,
                            .offset = cb_base_offset + cb_rel_offsets[i],
                            .range = ldr.cbs[i].size,
                        };
                    }
                    static const Pipeline::BufferBarriers kEmptyBarriers{};
                    reinterpret_cast<const GraphicsPipeline*>(ldr.pipeline_ptr)
                        ->BindResources(ctx.leader_set_writes, kEmptyBarriers,
                                        ctx.follower_push_data);
                }
            }
        }

        {
            T8_CP_PROF_SCOPE(Ue3Bp_BindDraw);
            if (ctx.instance->IsVertexInputDynamicState()) {
                cmdbuf.bindVertexBuffers(0u, ldr.vb_count, vb_handles, vb_offsets);
            } else {
                cmdbuf.bindVertexBuffers2(0u, ldr.vb_count, vb_handles, vb_offsets, vb_sizes,
                                          vb_strides);
            }
            ctx.buffer_cache->InvalidateVertexBufferCache();
            cmdbuf.bindIndexBuffer(ib_handle, ib_off, idx_type);
            cmdbuf.drawIndexed(idx_count, num_inst, 0u, ldr.base_vertex, ldr.instance_offset);
        }
        ++g_ue3_bp_active.active_draws;
    } else {
        // Safe recovery path: reopen render pass with LOAD, rebind pipeline, dynamic state,
        // full descriptor set + pushConstants, VBs/IB, and draw.
        T8_CP_PROF_SCOPE(Ue3Bp_Recover);
        const auto* pipeline = reinterpret_cast<const GraphicsPipeline*>(ldr.pipeline_ptr);
        if (ctx.scheduler->IsRendering()) {
            ctx.scheduler->EndRendering();
        }
        auto state = ctx.begin_rendering_fn(ctx.rasterizer, pipeline);
        for (u32 cb = 0u; cb < state.num_color_attachments; ++cb) {
            state.color_attachments[cb].is_clear = false;
        }
        state.depth_stencil_attachment.depth_clear = false;
        state.depth_stencil_attachment.stencil_clear = false;
        ctx.scheduler->BeginRendering(state);

        const auto rec_cmdbuf = ctx.scheduler->CommandBuffer();
        ctx.scheduler->BindGraphicsPipeline(pipeline->Handle());
        Pipeline::InvalidateDescriptorSetCache();
        rec_cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline->Handle());
        ctx.update_dynamic_state_fn(ctx.rasterizer, pipeline, false);

        auto& ds = ctx.scheduler->GetDynamicState();
        if (cur_cull != ds.cull_mode || cur_ff != ds.front_face) {
            if (cur_cull != ds.cull_mode) {
                rec_cmdbuf.setCullMode(cur_cull);
                ds.cull_mode = cur_cull;
                ds.dirty_state.cull_mode = false;
            }
            if (cur_ff != ds.front_face) {
                rec_cmdbuf.setFrontFace(cur_ff);
                ds.front_face = cur_ff;
                ds.dirty_state.front_face = false;
            }
#ifdef ME1_F1_DYN_DIRTY
            Me1F1DynDirtyMarkAll();
#endif
            ++g_ue3_bp_active.cull_upd;
        }
        ldr.last_cull_mode = static_cast<uint32_t>(cur_cull);
        ldr.last_front_face = static_cast<uint32_t>(cur_ff);

        auto& rec_set_writes =
            ctx.active_b2_entry ? ctx.active_b2_entry->set_writes : ctx.leader_set_writes;
        auto& rec_buf_infos =
            ctx.active_b2_entry ? ctx.active_b2_entry->buf_infos : ctx.leader_buf_infos;
        const auto& rec_cb_indices = ctx.active_b2_entry ? ctx.active_b2_entry->cb_buf_info_indices
                                                         : ctx.cb_buf_info_indices;
        for (uint32_t i = 0u; i < ldr.cb_count; ++i) {
            rec_buf_infos[rec_cb_indices[i]] = vk::DescriptorBufferInfo{
                .buffer = stream_handle,
                .offset = cb_base_offset + cb_rel_offsets[i],
                .range = ldr.cbs[i].size,
            };
        }
        if (ldr.uses_push_descriptors) {
            rec_cmdbuf.pushConstants(ctx.leader_layout, AllGraphicsStageBits, 0u,
                                     sizeof(Shader::PushData), &ctx.follower_push_data);
            if (!rec_set_writes.empty()) {
                Pipeline::InvalidateDescriptorSetCache();
                rec_cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eGraphics, ctx.leader_layout,
                                                0u, rec_set_writes);
            }
        } else {
            static const Pipeline::BufferBarriers kEmptyBarriers{};
            pipeline->BindResources(rec_set_writes, kEmptyBarriers, ctx.follower_push_data);
        }
        ctx.push_data_updated = true;
        ctx.last_b2_valid = false;

        if (ctx.instance->IsVertexInputDynamicState()) {
            rec_cmdbuf.bindVertexBuffers(0u, ldr.vb_count, vb_handles, vb_offsets);
        } else {
            rec_cmdbuf.bindVertexBuffers2(0u, ldr.vb_count, vb_handles, vb_offsets, vb_sizes,
                                          vb_strides);
        }
        ctx.buffer_cache->InvalidateVertexBufferCache();
        rec_cmdbuf.bindIndexBuffer(ib_handle, ib_off, idx_type);
        rec_cmdbuf.drawIndexed(idx_count, num_inst, 0u, ldr.base_vertex, ldr.instance_offset);

        ctx.leader_cmdbuf = rec_cmdbuf;
        g_ue3_bp_active.OnRecovered(
            ctx.scheduler->GetRenderPassGen(),
            static_cast<uint64_t>(
                reinterpret_cast<uintptr_t>(static_cast<VkCommandBuffer>(rec_cmdbuf))));
    }
    release_slot();
}

void Ue3BpActiveExecuteCachedLeader(uint32_t pass_seq, uint32_t group_id, uint32_t slot_idx,
                                    uint64_t dcb_base) noexcept {
    const me1::Ue3BpShadowSlot* slot =
        (slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_acquire_slot)
            ? ue3_bp_shadow_acquire_slot(slot_idx)
            : nullptr;
    auto release_slot = [&]() noexcept {
        if (slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_release_slot) {
            ue3_bp_shadow_release_slot(slot_idx);
        }
    };

    const bool is_dyn = slot && slot->list_id >= me1::kUe3BpDynFirstList &&
                        slot->list_id < (me1::kUe3BpDynFirstList + me1::kUe3BpDynNumLists);
    me1::Ue3BpDynB1State::ListStats* dst_st =
        is_dyn ? &g_ue3_bp_dyn_b1.stats[slot->list_id - me1::kUe3BpDynFirstList] : nullptr;

    auto& ctx = g_ue3_bp_active_ctx;
    if (!slot || !ctx.rasterizer || !ctx.begin_rendering_fn || !ctx.update_dynamic_state_fn ||
        !ctx.instance || !ctx.scheduler || !ctx.buffer_cache || !ctx.texture_cache ||
        !ctx.pipeline_cache || !ctx.liverpool) {
        if (dst_st) {
            ++dst_st->disc;
            ++dst_st->disc_ctx;
        } else {
            ++g_ue3_bp_active.ldr_cached_discard;
            ++g_ue3_bp_active.disc_ctx;
        }
        Ue3BpActiveInvalidate();
        release_slot();
        return;
    }

    Ue3BpB2SyncGfxEpoch();
    const u64 cur_epoch = ctx.pipeline_cache->GetGraphicsCacheEpoch();
    const u64 cur_smp_epoch = ctx.texture_cache->GetSamplerEpoch();
    const auto& regs = ctx.liverpool->regs;

    // Look up matching cached leader entry (isolated static 256x4 vs dynamic 1024x4 table).
    const uint32_t set_idx =
        is_dyn ? me1::Ue3BpDynB1State::HashSet(slot->policy_ptr, slot->bss_ptr, slot->list_id)
               : me1::Ue3BpActiveState::HashLdrB1Set(slot->policy_ptr, slot->bss_ptr, slot->list_id);
    const uint32_t ways =
        is_dyn ? me1::Ue3BpDynB1State::kDynB1Ways : me1::Ue3BpActiveState::kLdrB1Ways;
    Ue3BpB2Entry* row = is_dyn ? g_ue3_bp_dyn_b2_table[set_idx] : g_ue3_bp_b2_table[set_idx];
    Ue3BpB2Entry* entry = nullptr;
    for (uint32_t w = 0u; w < ways; ++w) {
        auto& cand = row[w];
        if (!cand.valid || cand.key.list_id != slot->list_id ||
            cand.key.policy_ptr != slot->policy_ptr || cand.key.bss_ptr != slot->bss_ptr) {
            continue;
        }
        // Verify live color sample counts match cached pipeline key for every MRT bit.
        std::array<u8, 8> expected_samples{};
        std::memcpy(expected_samples.data(), &cand.key.color_samples, sizeof(expected_samples));
        bool samples_ok = true;
        for (u32 cb = 0u; cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
            if ((cand.key.mrt_mask & (1u << cb)) == 0u) {
                continue;
            }
            const auto& col_buf = regs.color_buffers[cb];
            const u32 target_mask = regs.color_target_mask.GetMask(cb);
            if (!col_buf || !target_mask) {
                if (expected_samples[cb] != 0u) {
                    samples_ok = false;
                    break;
                }
                continue;
            }
            if (col_buf.NumSamples() != expected_samples[cb]) {
                samples_ok = false;
                break;
            }
        }
        if (samples_ok) {
            entry = &cand;
            break;
        }
    }
    if (!entry || !entry->pipeline || entry->gfx_cache_epoch != cur_epoch ||
        entry->sampler_epoch != cur_smp_epoch) {
        if (entry && (entry->gfx_cache_epoch != cur_epoch ||
                      entry->sampler_epoch != cur_smp_epoch)) {
            Ue3BpB2InvalidateAll();
        } else {
            Ue3BpB2UnmarkEntry(slot->list_id, slot->policy_ptr, slot->bss_ptr);
        }
        if (dst_st) {
            ++dst_st->disc;
            ++dst_st->disc_miss;
        } else {
            ++g_ue3_bp_active.ldr_cached_discard;
            ++g_ue3_bp_active.disc_miss;
            Ue3BpActiveInvalidate();
        }
        release_slot();
        return;
    }

    // Validate slot geometry/VBs/CBs before uploading.
    const auto& eldr = entry->ldr;
    if (slot->pass_seq != pass_seq || slot->geom_valid == 0u || slot->num_prims == 0u ||
        slot->ib_guest_addr == 0ULL || slot->vb_valid_mask == 0u || eldr.vb_count == 0u) {
        if (dst_st) {
            ++dst_st->disc;
            ++dst_st->disc_geom;
        } else {
            ++g_ue3_bp_active.ldr_cached_discard;
            ++g_ue3_bp_active.disc_geom;
            Ue3BpActiveInvalidate();
        }
        release_slot();
        return;
    }
    for (uint32_t i = 0u; i < eldr.vb_count; ++i) {
        const uint32_t s = eldr.vbs[i].stream_s;
        if (s >= me1::kUe3BpMaxVbs || ((slot->vb_valid_mask >> s) & 1u) == 0u ||
            slot->vb[s].stride != eldr.vbs[i].stride) {
            if (dst_st) {
                Ue3BpB2UnmarkEntry(slot->list_id, slot->policy_ptr, slot->bss_ptr);
                ++dst_st->disc;
                ++dst_st->disc_vb;
            } else {
                ++g_ue3_bp_active.ldr_cached_discard;
                ++g_ue3_bp_active.disc_vb;
                Ue3BpActiveInvalidate();
            }
            release_slot();
            return;
        }
    }
    const uint8_t* cb_blob = ue3_bp_shadow_get_cb_blob ? ue3_bp_shadow_get_cb_blob() : nullptr;
    uint32_t cb_sizes[me1::Ue3BpActiveLeader::kMaxCbMaps]{};
    for (uint32_t i = 0u; i < eldr.cb_count; ++i) {
        if (eldr.cbs[i].is_ps == 2u) {
            cb_sizes[i] = (regs.clipper_control.user_clip_plane_enable == 0)
                              ? 0u
                              : static_cast<uint32_t>(sizeof(float) * 4u * AmdGpu::NUM_CLIP_PLANES);
            continue;
        }
        const uint32_t s = eldr.cbs[i].prod_slot;
        if (s >= me1::kUe3BpMaxCbs) {
            if (dst_st) {
                Ue3BpB2UnmarkEntry(slot->list_id, slot->policy_ptr, slot->bss_ptr);
                ++dst_st->disc;
                ++dst_st->disc_cb;
            } else {
                ++g_ue3_bp_active.ldr_cached_discard;
                ++g_ue3_bp_active.disc_cb;
                Ue3BpActiveInvalidate();
            }
            release_slot();
            return;
        }
        const auto& cb = (eldr.cbs[i].is_ps != 0u) ? slot->cb_ps[s] : slot->cb_vs[s];
        const uint32_t eff_sz = std::max<uint32_t>(eldr.cbs[i].size, cb.copied_bytes);
        if (cb_blob == nullptr || cb.valid == 0u || cb.copied_bytes < eldr.cbs[i].size ||
            eff_sz > me1::kUe3BpCbMaxBytes || cb.blob_off > me1::kUe3BpCbBlobBytes ||
            eff_sz > (me1::kUe3BpCbBlobBytes - cb.blob_off)) {
            if (dst_st) {
                Ue3BpB2UnmarkEntry(slot->list_id, slot->policy_ptr, slot->bss_ptr);
                ++dst_st->disc;
                ++dst_st->disc_cb;
            } else {
                ++g_ue3_bp_active.ldr_cached_discard;
                ++g_ue3_bp_active.disc_cb;
                Ue3BpActiveInvalidate();
            }
            release_slot();
            return;
        }
        cb_sizes[i] = eff_sz;
    }

    // Phase 1: Upload CBs to stream buffer and obtain VBs + IB.
    vk::Buffer stream_handle{};
    uint64_t cb_base_offset = 0ULL;
    uint32_t cb_rel_offsets[me1::Ue3BpActiveLeader::kMaxCbMaps]{};
    if (eldr.cb_count > 0u) {
        T8_CP_PROF_SCOPE(Ue3Bp_CbMapCopy);
        const uint32_t align = std::max<uint32_t>(ctx.instance->StorageMinAlignment(), 256u);
        uint32_t total_cb_bytes = 0u;
        for (uint32_t i = 0u; i < eldr.cb_count; ++i) {
            cb_rel_offsets[i] = total_cb_bytes;
            if (cb_sizes[i] > 0u) {
                total_cb_bytes += Common::AlignUp(cb_sizes[i], align);
            }
        }
        if (total_cb_bytes > 0u) {
            auto& stream = ctx.buffer_cache->GetUtilityBuffer(VideoCore::MemoryUsage::Stream);
            const auto [dst_ptr, base_off] = stream.Map(total_cb_bytes, align);
            for (uint32_t i = 0u; i < eldr.cb_count; ++i) {
                if (cb_sizes[i] == 0u) {
                    continue;
                }
                if (eldr.cbs[i].is_ps == 2u) {
                    std::array<float, AmdGpu::NUM_CLIP_PLANES * 4> planes{};
                    for (u32 p = 0u; p < AmdGpu::NUM_CLIP_PLANES; ++p) {
                        const auto& plane = regs.clip_user_data[p];
                        planes[p * 4 + 0] = std::bit_cast<float>(plane.data_x);
                        planes[p * 4 + 1] = std::bit_cast<float>(plane.data_y);
                        planes[p * 4 + 2] = std::bit_cast<float>(plane.data_z);
                        planes[p * 4 + 3] = std::bit_cast<float>(plane.data_w);
                    }
                    std::memcpy(dst_ptr + cb_rel_offsets[i], planes.data(), sizeof(planes));
                } else {
                    const auto& cb = (eldr.cbs[i].is_ps != 0u)
                                         ? slot->cb_ps[eldr.cbs[i].prod_slot]
                                         : slot->cb_vs[eldr.cbs[i].prod_slot];
                    std::memcpy(dst_ptr + cb_rel_offsets[i], cb_blob + cb.blob_off, cb_sizes[i]);
                }
            }
            stream.Commit();
            stream_handle = stream.Handle();
            cb_base_offset = base_off;
        }
    }

    vk::Buffer vb_handles[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
    vk::DeviceSize vb_offsets[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
    vk::DeviceSize vb_sizes[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
    vk::DeviceSize vb_strides[me1::Ue3BpActiveLeader::kMaxVbMaps]{};
    const uint32_t idx_count = slot->num_prims * 3u;
    const uint32_t idx_w = (slot->ib_fmt == 1u || slot->ib_fmt == 4u) ? 4u : 2u;
    const VAddr ib_eff = slot->ib_guest_addr + static_cast<uint64_t>(slot->first_index) * idx_w;
    const uint32_t ib_bytes = idx_count * idx_w;
    const vk::IndexType idx_type =
        (idx_w == 2u) ? vk::IndexType::eUint16 : vk::IndexType::eUint32;
    vk::Buffer ib_handle{};
    vk::DeviceSize ib_off = 0u;
    {
        T8_CP_PROF_SCOPE(Ue3Bp_VbIbObtain);
        for (uint32_t i = 0u; i < eldr.vb_count; ++i) {
            const uint32_t s = eldr.vbs[i].stream_s;
            const VAddr vb_addr = slot->vb[s].addr + eldr.vbs[i].attr_offset;
            const uint32_t vb_sz =
                me1::Ue3BpActiveState::ComputeFollowerVbSize(*slot, eldr.vbs[i]);
            const auto [vk_buf, off] = ctx.buffer_cache->ObtainBuffer(vb_addr, vb_sz, false);
            vb_handles[i] = vk_buf->Handle();
            vb_offsets[i] = off;
            vb_sizes[i] = vb_sz;
            vb_strides[i] = eldr.vbs[i].stride;
        }
        const auto [ib_buf, ib_o] = ctx.buffer_cache->ObtainBuffer(ib_eff, ib_bytes, false);
        ib_handle = ib_buf->Handle();
        ib_off = ib_o;
    }

    // Phase 2: Reuse matching active render pass; only call PrepareRenderState + BeginRendering
    // when opening/reopening the RP is actually required (never call BeginRendering on stale
    // cb_descs/db_desc, which can pass color_samples==0 into SetBackingSamples -> RawNumSamples).
    const auto* pipeline = entry->pipeline;
    const auto& gkey = pipeline->GetGraphicsKey();
    {
        bool samples_valid = true;
        u32 bad_cb = 0u;
        u32 bad_samples = 0u;
        const u32 num_cbs = std::bit_width(gkey.mrt_mask);
        for (u32 cb = 0u; cb < num_cbs && cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
            if ((gkey.mrt_mask & (1u << cb)) == 0u) {
                continue;
            }
            const auto& col_buf = regs.color_buffers[cb];
            const u32 target_mask = regs.color_target_mask.GetMask(cb);
            if (!col_buf || !target_mask) {
                continue;
            }
            if (!Ue3BpIsValidSampleCount(gkey.color_samples[cb]) ||
                !Ue3BpIsValidSampleCount(col_buf.NumSamples())) {
                samples_valid = false;
                bad_cb = cb;
                bad_samples = gkey.color_samples[cb];
                break;
            }
        }
        if (samples_valid && regs.depth_buffer.DepthValid() && gkey.depth_samples != 0u &&
            !Ue3BpIsValidSampleCount(gkey.depth_samples)) {
            samples_valid = false;
            bad_cb = 0xFFu;
            bad_samples = gkey.depth_samples;
        }
        if (!samples_valid) {
            static bool s_logged_bad_samples = false;
            if (!s_logged_bad_samples && lift_session_log_line) {
                s_logged_bad_samples = true;
                char msg[192];
                std::snprintf(msg, sizeof(msg),
                              "[UE3_BP_B2] invalid sample count cb=%u samples=%u mrt_mask=0x%x; "
                              "discard",
                              bad_cb, bad_samples, gkey.mrt_mask);
                lift_session_log_line(msg);
            }
            Ue3BpB2UnmarkEntry(slot->list_id, slot->policy_ptr, slot->bss_ptr);
            if (dst_st) {
                ++dst_st->disc;
                ++dst_st->disc_samp;
            } else {
                ++g_ue3_bp_active.ldr_cached_discard;
                ++g_ue3_bp_active.disc_samp;
                Ue3BpActiveInvalidate();
            }
            release_slot();
            return;
        }
    }
    bool prepared_rp = false;
    struct ResetBindingsGuard {
        const Ue3BpActiveCtx& ctx;
        bool& active;
        ~ResetBindingsGuard() noexcept {
            if (active && ctx.reset_bindings_fn && ctx.rasterizer) {
                ctx.reset_bindings_fn(ctx.rasterizer);
                active = false;
            }
        }
    } reset_guard{ctx, prepared_rp};
    auto rp_matches_active = [&]() noexcept -> bool {
        return entry->has_render_state && ctx.scheduler->IsRendering() &&
               Ue3BpMatchRtAddrs(regs, gkey.mrt_mask, *entry) &&
               Ue3BpSameRenderStateIgnoringClear(ctx.scheduler->GetRenderState(),
                                                 entry->render_state);
    };
    bool had_rp_color_clear[8]{};
    u32 had_rp_color_count = 0u;
    bool had_rp_depth_clear = false;
    bool had_rp_stencil_clear = false;
    auto begin_rp_load = [&](bool preserve_clears) noexcept {
        if (ctx.scheduler->IsRendering()) {
            ctx.scheduler->EndRendering();
        }
        if (prepared_rp && ctx.reset_bindings_fn && ctx.rasterizer) {
            ctx.reset_bindings_fn(ctx.rasterizer);
            prepared_rp = false;
        }
        if (ctx.prepare_render_state_fn) {
            ctx.prepare_render_state_fn(ctx.rasterizer, pipeline);
            prepared_rp = true;
        }
        auto state = ctx.begin_rendering_fn(ctx.rasterizer, pipeline);
        if (preserve_clears) {
            // Preserve HTILE/CMASK fast-clears consumed by BeginRendering/TouchMeta.
            had_rp_color_count = state.num_color_attachments;
            for (u32 cb = 0u; cb < state.num_color_attachments && cb < 8u; ++cb) {
                had_rp_color_clear[cb] = state.color_attachments[cb].is_clear;
            }
            had_rp_depth_clear = state.depth_stencil_attachment.depth_clear;
            had_rp_stencil_clear = state.depth_stencil_attachment.stencil_clear;
        } else {
            for (u32 cb = 0u; cb < state.num_color_attachments; ++cb) {
                state.color_attachments[cb].is_clear =
                    (cb < had_rp_color_count) ? had_rp_color_clear[cb] : false;
            }
            state.depth_stencil_attachment.depth_clear = had_rp_depth_clear;
            state.depth_stencil_attachment.stencil_clear = had_rp_stencil_clear;
        }
        ctx.scheduler->BeginRendering(state);
    };
    const bool did_reopen_rp = !rp_matches_active();
    if (did_reopen_rp) {
        if (dst_st) {
            ++dst_st->rp_reopen;
        } else {
            ++g_ue3_bp_active.rp_reopen;
        }
        begin_rp_load(true);
    } else {
        if (dst_st) {
            ++dst_st->rp_reuse;
        } else {
            ++g_ue3_bp_active.rp_reuse;
        }
    }

    // Check allocated+Registered+UID WITHOUT touching LRU before validating.
    bool did_transit = false;
    for (uint32_t i = 0u; i < entry->img_count; ++i) {
        const auto& ri = entry->imgs[i];
        auto* img_ptr = ctx.texture_cache->TryGetRegisteredImageNoTouch(ri.image_id);
        if (!img_ptr) {
            Ue3BpB2UnmarkEntry(slot->list_id, slot->policy_ptr, slot->bss_ptr);
            if (dst_st) {
                ++dst_st->disc;
                ++dst_st->disc_img_alloc;
            } else {
                ++g_ue3_bp_active.ldr_cached_discard;
                ++g_ue3_bp_active.disc_img_alloc;
                Ue3BpActiveInvalidate();
            }
            release_slot();
            return;
        }
        auto& img = *img_ptr;
        if (img.image_uid != ri.image_uid || img.info.guest_address != ri.guest_addr ||
            img.info.guest_size != ri.guest_size) {
            Ue3BpB2UnmarkEntry(slot->list_id, slot->policy_ptr, slot->bss_ptr);
            if (dst_st) {
                ++dst_st->disc;
                ++dst_st->disc_img_uid;
            } else {
                ++g_ue3_bp_active.ldr_cached_discard;
                ++g_ue3_bp_active.disc_img_uid;
                Ue3BpActiveInvalidate();
            }
            release_slot();
            return;
        }
        (void)ctx.texture_cache->GetImage(ri.image_id);
        if (!ctx.texture_cache->IsUpToDate(ri.image_id)) {
            ctx.texture_cache->UpdateImage(ri.image_id);
        }
        if (img.binding.is_target != 0u || img.binding.needs_rebind != 0u ||
            img.binding.force_general != 0u || img.backing == nullptr) {
            Ue3BpB2UnmarkEntry(slot->list_id, slot->policy_ptr, slot->bss_ptr);
            if (dst_st) {
                ++dst_st->disc;
                ++dst_st->disc_img_flag;
            } else {
                ++g_ue3_bp_active.ldr_cached_discard;
                ++g_ue3_bp_active.disc_img_flag;
                Ue3BpActiveInvalidate();
            }
            release_slot();
            return;
        }
        img.tick_accessed_last = ctx.scheduler->CurrentTick();
        if (img.backing->state.layout != ri.expected_layout) {
            if (ctx.scheduler->IsRendering()) {
                ctx.scheduler->EndRendering();
            }
            img.Transit(ri.expected_layout, vk::AccessFlagBits2::eShaderRead, std::nullopt);
            if (dst_st) {
                ++dst_st->transit;
            } else {
                ++g_ue3_bp_active.ldr_cached_transit;
            }
            did_transit = true;
        }
    }
    if (did_transit) {
        begin_rp_load(false);
    }

    const auto rec_cmdbuf = ctx.scheduler->CommandBuffer();
    const u64 cur_rp_gen = ctx.scheduler->GetRenderPassGen();
    // Fase B3: Deduplicate pipeline bind when staying inside the same open RP,
    // but always run the dirty-aware dynamic state updater so changed scissor/stencil/blend apply.
    const bool same_b2_rp_pipe =
        ctx.last_b2_valid && !did_reopen_rp && !did_transit &&
        cur_rp_gen == ctx.last_b2_rp_gen && rec_cmdbuf == ctx.last_b2_cmdbuf &&
        pipeline == ctx.last_b2_pipeline;
    if (!same_b2_rp_pipe) {
        ctx.scheduler->BindGraphicsPipeline(pipeline->Handle());
        Pipeline::InvalidateDescriptorSetCache();
        rec_cmdbuf.bindPipeline(vk::PipelineBindPoint::eGraphics, pipeline->Handle());
    }
    ctx.update_dynamic_state_fn(ctx.rasterizer, pipeline, true);

    AmdGpu::PolygonControl pc = regs.polygon_control;
    if (slot->poly_ctrl_valid != 0u) {
        static_assert(sizeof(pc) == sizeof(slot->poly_ctrl_raw));
        std::memcpy(&pc, &slot->poly_ctrl_raw, sizeof(pc));
    }
    const auto cur_cull = LiverpoolToVK::IsPrimitiveCulled(regs.primitive_type)
                              ? LiverpoolToVK::CullMode(pc.CullingMode())
                              : vk::CullModeFlagBits::eNone;
    const auto cur_ff = LiverpoolToVK::FrontFace(pc.front_face);
    auto& ds = ctx.scheduler->GetDynamicState();
    if (cur_cull != ds.cull_mode || cur_ff != ds.front_face) {
        if (cur_cull != ds.cull_mode) {
            rec_cmdbuf.setCullMode(cur_cull);
            ds.cull_mode = cur_cull;
            ds.dirty_state.cull_mode = false;
        }
        if (cur_ff != ds.front_face) {
            rec_cmdbuf.setFrontFace(cur_ff);
            ds.front_face = cur_ff;
            ds.dirty_state.front_face = false;
        }
#ifdef ME1_F1_DYN_DIRTY
        Me1F1DynDirtyMarkAll();
#endif
        ++g_ue3_bp_active.cull_upd;
    }

    // Astra P1 #2: Rebuild live push constants from regs + per-stage user data, with CB offsets zeroed.
    Shader::PushData live_push = MakeUserData(regs);
    Shader::Backend::Bindings push_binding{};
    for (const auto* stage : pipeline->GetStages()) {
        if (stage) {
            stage->PushUd(push_binding, live_push);
        }
    }
    for (uint32_t i = 0u; i < eldr.cb_count; ++i) {
        live_push.AddOffset(eldr.cbs[i].buf_idx, 0u);
    }

    for (uint32_t i = 0u; i < eldr.cb_count; ++i) {
        if (eldr.cbs[i].is_ps == 2u && cb_sizes[i] == 0u) {
            entry->buf_infos[entry->cb_buf_info_indices[i]] = vk::DescriptorBufferInfo{
                .buffer = VK_NULL_HANDLE,
                .offset = 0u,
                .range = VK_WHOLE_SIZE,
            };
        } else {
            entry->buf_infos[entry->cb_buf_info_indices[i]] = vk::DescriptorBufferInfo{
                .buffer = stream_handle,
                .offset = cb_base_offset + cb_rel_offsets[i],
                .range = cb_sizes[i],
            };
        }
    }
    if (eldr.uses_push_descriptors) {
        const bool same_push =
            same_b2_rp_pipe &&
            std::memcmp(&live_push, &ctx.last_b2_push_data, sizeof(Shader::PushData)) == 0;
        if (!same_push) {
            rec_cmdbuf.pushConstants(entry->layout, AllGraphicsStageBits, 0u,
                                     sizeof(Shader::PushData), &live_push);
        }
        if (!entry->set_writes.empty()) {
            Pipeline::InvalidateDescriptorSetCache();
            rec_cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eGraphics, entry->layout, 0u,
                                            entry->set_writes);
        }
    } else {
        static const Pipeline::BufferBarriers kEmptyBarriers{};
        pipeline->BindResources(entry->set_writes, kEmptyBarriers, live_push);
    }

    // Astra P1 #4: Restore dynamic vertex input state when VK_EXT_vertex_input_dynamic_state is on.
    // Fase B3: Skip redundant setVertexInputEXT when matching the previous B2 leader in the same RP.
    if (ctx.instance->IsVertexInputDynamicState()) {
        if (entry->has_dyn_vi) {
            const bool same_vi =
                same_b2_rp_pipe && ctx.last_b2_entry != nullptr &&
                ctx.last_b2_entry->has_dyn_vi &&
                (ctx.last_b2_entry == entry ||
                 (ctx.last_b2_entry->vi_bindings == entry->vi_bindings &&
                  ctx.last_b2_entry->vi_attrs == entry->vi_attrs));
            if (!same_vi) {
                rec_cmdbuf.setVertexInputEXT(entry->vi_bindings, entry->vi_attrs);
            }
        }
        rec_cmdbuf.bindVertexBuffers(0u, eldr.vb_count, vb_handles, vb_offsets);
    } else {
        rec_cmdbuf.bindVertexBuffers2(0u, eldr.vb_count, vb_handles, vb_offsets, vb_sizes,
                                      vb_strides);
    }
    ctx.buffer_cache->InvalidateVertexBufferCache();
    rec_cmdbuf.bindIndexBuffer(ib_handle, ib_off, idx_type);
    const uint32_t num_inst = (slot->num_instances > 0u) ? slot->num_instances : 1u;
    rec_cmdbuf.drawIndexed(idx_count, num_inst, 0u, eldr.base_vertex, eldr.instance_offset);

    // Clone into active leader context so all following draws continue on the fast path.
    me1::Ue3BpActiveLeader active_ldr = eldr;
    active_ldr.pass_seq = pass_seq;
    active_ldr.group_id = group_id;
    active_ldr.dcb_base = dcb_base;
    active_ldr.rp_gen = cur_rp_gen;
    active_ldr.rp_dirty = false;
    active_ldr.cmdbuf_handle = static_cast<uint64_t>(
        reinterpret_cast<uintptr_t>(static_cast<VkCommandBuffer>(rec_cmdbuf)));
    active_ldr.last_cull_mode = static_cast<uint32_t>(cur_cull);
    active_ldr.last_front_face = static_cast<uint32_t>(cur_ff);
    active_ldr.valid = true;

    ctx.leader_cmdbuf = rec_cmdbuf;
    ctx.leader_layout = entry->layout;
    ctx.leader_push_data = live_push;
    ctx.follower_push_data = live_push;
    ctx.push_data_needs_update = false;
    ctx.push_data_updated = true;

    // Fase B3: For push-descriptor leaders (100% of BasePass), borrow entry vectors directly
    // instead of cloning 5 std::vectors and rebasing pointers on every cached leader.
    if (eldr.uses_push_descriptors) {
        ctx.active_b2_entry = entry;
    } else {
        ctx.active_b2_entry = nullptr;
        ctx.leader_set_writes = entry->set_writes;
        ctx.leader_buf_infos = entry->buf_infos;
        ctx.leader_img_infos = entry->img_infos;
        ctx.leader_texel_views = entry->texel_views;
        ctx.cb_buf_info_indices = entry->cb_buf_info_indices;
        uint32_t bi = 0u;
        uint32_t ii = 0u;
        uint32_t ti = 0u;
        for (auto& w : ctx.leader_set_writes) {
            if (w.pBufferInfo) {
                w.pBufferInfo = &ctx.leader_buf_infos[bi++];
            } else if (w.pImageInfo) {
                w.pImageInfo = &ctx.leader_img_infos[ii++];
            } else if (w.pTexelBufferView) {
                w.pTexelBufferView = &ctx.leader_texel_views[ti++];
            }
        }
    }

    ctx.last_b2_rp_gen = cur_rp_gen;
    ctx.last_b2_cmdbuf = rec_cmdbuf;
    ctx.last_b2_pipeline = pipeline;
    ctx.last_b2_entry = entry;
    ctx.last_b2_push_data = live_push;
    ctx.last_b2_valid = true;

    // Do NOT set is_bound = 1u outside bound_images / ResetBindings() (Astra P2).
    if (dst_st) {
        // Dynamic L5/L6/L7 are always 1-draw groups: never overwrite static leader state.
        Ue3BpActiveInvalidate();
        ctx.active_b2_entry = nullptr;
        ++dst_st->exec;
    } else {
        g_ue3_bp_active.leader = active_ldr;
        ++g_ue3_bp_active.leaders;
        ++g_ue3_bp_active.ldr_cached_exec;
    }
    release_slot();
}

void Ue3BpActiveOnSubmit() noexcept {
    Ue3BpActiveReleasePendingSlot();
    Ue3BpDynShadowReleasePendingSlot();
    Ue3BpActiveInvalidate();
    ++g_ue3_bp_active_submits;
    if ((g_ue3_bp_active_submits % 300ULL) != 0ULL) {
        return;
    }
    if (!lift_session_log_line) {
        return;
    }
    const uint64_t fb = ue3_bp_shadow_get_fallback_draws ? ue3_bp_shadow_get_fallback_draws() : 0ULL;
    const uint64_t rf = ue3_bp_shadow_get_ring_full ? ue3_bp_shadow_get_ring_full() : 0ULL;
    const uint64_t ps = ue3_bp_shadow_get_suppressed ? ue3_bp_shadow_get_suppressed() : 0ULL;
    const uint64_t lps =
        ue3_bp_shadow_get_ldr_suppressed ? ue3_bp_shadow_get_ldr_suppressed() : 0ULL;
    char buf[768];
    std::snprintf(buf, sizeof(buf),
                  "[UE3_BP_ACTIVE] leaders=%llu active_draws=%llu recovered=%llu prod_sup=%llu "
                  "fallback_draws=%llu cull_upd=%llu discard=%llu ring_full=%llu "
                  "dis_ldr=%llu dis_rp_pre=%llu dis_rp_post=%llu dis_vb_cb=%llu dis_bar=%llu "
                  "ldr_rej_null=%llu ldr_rej_sbo=%llu ldr_rej_vb=%llu ldr_rej_cb=%llu ldr_rej_sz=%llu "
                  "ldr_exec=%llu ldr_psup=%llu ldr_disc=%llu ldr_transit=%llu ldr_inv_gen=%llu",
                  static_cast<unsigned long long>(g_ue3_bp_active.leaders),
                  static_cast<unsigned long long>(g_ue3_bp_active.active_draws),
                  static_cast<unsigned long long>(g_ue3_bp_active.recovered_draws),
                  static_cast<unsigned long long>(ps),
                  static_cast<unsigned long long>(fb),
                  static_cast<unsigned long long>(g_ue3_bp_active.cull_upd),
                  static_cast<unsigned long long>(g_ue3_bp_active.discard),
                  static_cast<unsigned long long>(rf),
                  static_cast<unsigned long long>(g_ue3_bp_active.dis_ldr),
                  static_cast<unsigned long long>(g_ue3_bp_active.dis_rp_pre),
                  static_cast<unsigned long long>(g_ue3_bp_active.dis_rp_post),
                  static_cast<unsigned long long>(g_ue3_bp_active.dis_vb_cb),
                  static_cast<unsigned long long>(g_ue3_bp_active.dis_bar),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_rej_null),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_rej_sbo),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_rej_vb),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_rej_cb),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_rej_sz),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_cached_exec),
                  static_cast<unsigned long long>(lps),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_cached_discard),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_cached_transit),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_cached_inv_gen));
    lift_session_log_line(buf);
    std::snprintf(buf, sizeof(buf),
                  "[UE3_BP_B2_DISC] ctx=%llu miss=%llu geom=%llu vb=%llu cb=%llu samp=%llu "
                  "img_a=%llu img_u=%llu img_f=%llu rp_re=%llu rp_ok=%llu",
                  static_cast<unsigned long long>(g_ue3_bp_active.disc_ctx),
                  static_cast<unsigned long long>(g_ue3_bp_active.disc_miss),
                  static_cast<unsigned long long>(g_ue3_bp_active.disc_geom),
                  static_cast<unsigned long long>(g_ue3_bp_active.disc_vb),
                  static_cast<unsigned long long>(g_ue3_bp_active.disc_cb),
                  static_cast<unsigned long long>(g_ue3_bp_active.disc_samp),
                  static_cast<unsigned long long>(g_ue3_bp_active.disc_img_alloc),
                  static_cast<unsigned long long>(g_ue3_bp_active.disc_img_uid),
                  static_cast<unsigned long long>(g_ue3_bp_active.disc_img_flag),
                  static_cast<unsigned long long>(g_ue3_bp_active.rp_reopen),
                  static_cast<unsigned long long>(g_ue3_bp_active.rp_reuse));
    lift_session_log_line(buf);
    std::snprintf(buf, sizeof(buf),
                  "[UE3_BP_LDR_CACHE] hit=%llu miss=%llu mis_pipe=%llu mis_desc=%llu "
                  "mis_vbcb=%llu mis_img=%llu evict=%llu",
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_b1_hit),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_b1_miss),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_b1_mis_pipe),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_b1_mis_desc),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_b1_mis_vbcb),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_b1_mis_img),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_b1_evict));
    lift_session_log_line(buf);
    std::snprintf(buf, sizeof(buf),
                  "[UE3_BP_LDR_MAT] total=%llu same_pass=%llu prev_pass=%llu new=%llu",
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_mat_total),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_mat_same_pass),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_mat_prev_pass),
                  static_cast<unsigned long long>(g_ue3_bp_active.ldr_mat_new));
    lift_session_log_line(buf);
    {
        const auto& s5 = g_ue3_bp_dyn_b1.stats[0];
        const auto& s6 = g_ue3_bp_dyn_b1.stats[1];
        const auto& s7 = g_ue3_bp_dyn_b1.stats[2];
        const uint64_t bp = ue3_bp_shadow_get_dyn_bad_ptr ? ue3_bp_shadow_get_dyn_bad_ptr() : 0ULL;
        const uint64_t nst = ue3_bp_shadow_get_dyn_nested ? ue3_bp_shadow_get_dyn_nested() : 0ULL;
        const uint64_t p5 = ue3_bp_shadow_get_dyn_seen ? ue3_bp_shadow_get_dyn_seen(5u) : 0ULL;
        const uint64_t p6 = ue3_bp_shadow_get_dyn_seen ? ue3_bp_shadow_get_dyn_seen(6u) : 0ULL;
        const uint64_t p7 = ue3_bp_shadow_get_dyn_seen ? ue3_bp_shadow_get_dyn_seen(7u) : 0ULL;
        const uint64_t ps5 =
            ue3_bp_shadow_get_dyn_suppressed ? ue3_bp_shadow_get_dyn_suppressed(5u) : 0ULL;
        const uint64_t ps6 =
            ue3_bp_shadow_get_dyn_suppressed ? ue3_bp_shadow_get_dyn_suppressed(6u) : 0ULL;
        const uint64_t ps7 =
            ue3_bp_shadow_get_dyn_suppressed ? ue3_bp_shadow_get_dyn_suppressed(7u) : 0ULL;
        const uint64_t rg5 = ue3_bp_shadow_get_dyn_rej_geom ? ue3_bp_shadow_get_dyn_rej_geom(5u) : 0ULL;
        const uint64_t rg6 = ue3_bp_shadow_get_dyn_rej_geom ? ue3_bp_shadow_get_dyn_rej_geom(6u) : 0ULL;
        const uint64_t rg7 = ue3_bp_shadow_get_dyn_rej_geom ? ue3_bp_shadow_get_dyn_rej_geom(7u) : 0ULL;
        const uint64_t rs5 = ue3_bp_shadow_get_dyn_rej_cb_sz ? ue3_bp_shadow_get_dyn_rej_cb_sz(5u) : 0ULL;
        const uint64_t rs6 = ue3_bp_shadow_get_dyn_rej_cb_sz ? ue3_bp_shadow_get_dyn_rej_cb_sz(6u) : 0ULL;
        const uint64_t rs7 = ue3_bp_shadow_get_dyn_rej_cb_sz ? ue3_bp_shadow_get_dyn_rej_cb_sz(7u) : 0ULL;
        const uint64_t rv5 = ue3_bp_shadow_get_dyn_rej_cb_val ? ue3_bp_shadow_get_dyn_rej_cb_val(5u) : 0ULL;
        const uint64_t rv6 = ue3_bp_shadow_get_dyn_rej_cb_val ? ue3_bp_shadow_get_dyn_rej_cb_val(6u) : 0ULL;
        const uint64_t rv7 = ue3_bp_shadow_get_dyn_rej_cb_val ? ue3_bp_shadow_get_dyn_rej_cb_val(7u) : 0ULL;
        const uint64_t ru5 = ue3_bp_shadow_get_dyn_rej_unlearned ? ue3_bp_shadow_get_dyn_rej_unlearned(5u) : 0ULL;
        const uint64_t ru6 = ue3_bp_shadow_get_dyn_rej_unlearned ? ue3_bp_shadow_get_dyn_rej_unlearned(6u) : 0ULL;
        const uint64_t ru7 = ue3_bp_shadow_get_dyn_rej_unlearned ? ue3_bp_shadow_get_dyn_rej_unlearned(7u) : 0ULL;
        const uint32_t mc5 = ue3_bp_shadow_get_dyn_max_cb_bytes ? ue3_bp_shadow_get_dyn_max_cb_bytes(5u) : 0u;
        const uint32_t mc6 = ue3_bp_shadow_get_dyn_max_cb_bytes ? ue3_bp_shadow_get_dyn_max_cb_bytes(6u) : 0u;
        const uint32_t mc7 = ue3_bp_shadow_get_dyn_max_cb_bytes ? ue3_bp_shadow_get_dyn_max_cb_bytes(7u) : 0u;
        uint64_t blob_wraps = 0ULL;
        uint64_t blob_full = 0ULL;
        uint64_t blob_bytes_total = 0ULL;
        if (ue3_bp_shadow_get_blob_stats) {
            ue3_bp_shadow_get_blob_stats(&blob_wraps, &blob_full, &blob_bytes_total);
        }
        static uint64_t s_prev_blob_bytes = 0ULL;
        const uint64_t blob_delta =
            (blob_bytes_total >= s_prev_blob_bytes) ? (blob_bytes_total - s_prev_blob_bytes) : 0ULL;
        s_prev_blob_bytes = blob_bytes_total;
        const double blob_mb_f =
            static_cast<double>(blob_delta) / (300.0 * 1024.0 * 1024.0);
        std::snprintf(buf, sizeof(buf),
                      "[UE3_BP_DYN_B2] L5: exec=%llu psup=%llu disc=%llu miss=%llu evict=%llu "
                      "rp_re=%llu rp_ok=%llu | "
                      "L6: exec=%llu psup=%llu disc=%llu miss=%llu evict=%llu "
                      "rp_re=%llu rp_ok=%llu | "
                      "L7: exec=%llu psup=%llu disc=%llu miss=%llu evict=%llu "
                      "rp_re=%llu rp_ok=%llu | "
                      "prod_seen=%llu/%llu/%llu bad_ptr=%llu nested=%llu | "
                      "rej_geom=%llu/%llu/%llu rej_cbsz=%llu/%llu/%llu "
                      "rej_cbv=%llu/%llu/%llu rej_unl=%llu/%llu/%llu max_cb=%u/%u/%u | "
                      "blob_wraps=%llu blob_full=%llu blob_MB_f=%.2f",
                      static_cast<unsigned long long>(s5.exec),
                      static_cast<unsigned long long>(ps5),
                      static_cast<unsigned long long>(s5.disc),
                      static_cast<unsigned long long>(s5.miss),
                      static_cast<unsigned long long>(s5.evict),
                      static_cast<unsigned long long>(s5.rp_reopen),
                      static_cast<unsigned long long>(s5.rp_reuse),
                      static_cast<unsigned long long>(s6.exec),
                      static_cast<unsigned long long>(ps6),
                      static_cast<unsigned long long>(s6.disc),
                      static_cast<unsigned long long>(s6.miss),
                      static_cast<unsigned long long>(s6.evict),
                      static_cast<unsigned long long>(s6.rp_reopen),
                      static_cast<unsigned long long>(s6.rp_reuse),
                      static_cast<unsigned long long>(s7.exec),
                      static_cast<unsigned long long>(ps7),
                      static_cast<unsigned long long>(s7.disc),
                      static_cast<unsigned long long>(s7.miss),
                      static_cast<unsigned long long>(s7.evict),
                      static_cast<unsigned long long>(s7.rp_reopen),
                      static_cast<unsigned long long>(s7.rp_reuse),
                      static_cast<unsigned long long>(p5),
                      static_cast<unsigned long long>(p6),
                      static_cast<unsigned long long>(p7),
                      static_cast<unsigned long long>(bp),
                      static_cast<unsigned long long>(nst),
                      static_cast<unsigned long long>(rg5),
                      static_cast<unsigned long long>(rg6),
                      static_cast<unsigned long long>(rg7),
                      static_cast<unsigned long long>(rs5),
                      static_cast<unsigned long long>(rs6),
                      static_cast<unsigned long long>(rs7),
                      static_cast<unsigned long long>(rv5),
                      static_cast<unsigned long long>(rv6),
                      static_cast<unsigned long long>(rv7),
                      static_cast<unsigned long long>(ru5),
                      static_cast<unsigned long long>(ru6),
                      static_cast<unsigned long long>(ru7),
                      static_cast<unsigned>(mc5),
                      static_cast<unsigned>(mc6),
                      static_cast<unsigned>(mc7),
                      static_cast<unsigned long long>(blob_wraps),
                      static_cast<unsigned long long>(blob_full),
                      blob_mb_f);
        lift_session_log_line(buf);
        std::snprintf(buf, sizeof(buf),
                      "[UE3_BP_DYN_DISC] ctx=%llu miss=%llu geom=%llu vb=%llu cb=%llu samp=%llu "
                      "img_a=%llu img_u=%llu img_f=%llu transit=%llu | "
                      "mis_pipe=%llu/%llu/%llu mis_desc=%llu/%llu/%llu "
                      "mis_img=%llu/%llu/%llu mis_vbcb=%llu/%llu/%llu",
                      static_cast<unsigned long long>(s5.disc_ctx + s6.disc_ctx + s7.disc_ctx),
                      static_cast<unsigned long long>(s5.disc_miss + s6.disc_miss + s7.disc_miss),
                      static_cast<unsigned long long>(s5.disc_geom + s6.disc_geom + s7.disc_geom),
                      static_cast<unsigned long long>(s5.disc_vb + s6.disc_vb + s7.disc_vb),
                      static_cast<unsigned long long>(s5.disc_cb + s6.disc_cb + s7.disc_cb),
                      static_cast<unsigned long long>(s5.disc_samp + s6.disc_samp + s7.disc_samp),
                      static_cast<unsigned long long>(s5.disc_img_alloc + s6.disc_img_alloc +
                                                      s7.disc_img_alloc),
                      static_cast<unsigned long long>(s5.disc_img_uid + s6.disc_img_uid +
                                                      s7.disc_img_uid),
                      static_cast<unsigned long long>(s5.disc_img_flag + s6.disc_img_flag +
                                                      s7.disc_img_flag),
                      static_cast<unsigned long long>(s5.transit + s6.transit + s7.transit),
                      static_cast<unsigned long long>(s5.mis_pipe),
                      static_cast<unsigned long long>(s6.mis_pipe),
                      static_cast<unsigned long long>(s7.mis_pipe),
                      static_cast<unsigned long long>(s5.mis_desc),
                      static_cast<unsigned long long>(s6.mis_desc),
                      static_cast<unsigned long long>(s7.mis_desc),
                      static_cast<unsigned long long>(s5.mis_img),
                      static_cast<unsigned long long>(s6.mis_img),
                      static_cast<unsigned long long>(s7.mis_img),
                      static_cast<unsigned long long>(s5.mis_vbcb),
                      static_cast<unsigned long long>(s6.mis_vbcb),
                      static_cast<unsigned long long>(s7.mis_vbcb));
        lift_session_log_line(buf);
    }
}
} // namespace

extern "C" void me1_ue3_bp_active_on_token(uint32_t role, uint32_t pass_seq, uint32_t group_id,
                                           uint32_t ordinal, uint32_t slot_idx, uint64_t dcb_base) {
    if (role == me1::kUe3BpRoleLeader) {
        Ue3BpActiveReleasePendingSlot();
        g_ue3_bp_active_ctx.ClearB2State();
        g_ue3_bp_active.OnLeaderToken(pass_seq, group_id, slot_idx, dcb_base);
    } else if (role == me1::kUe3BpRoleLeaderCached) {
        Ue3BpActiveReleasePendingSlot();
        Ue3BpActiveExecuteCachedLeader(pass_seq, group_id, slot_idx, dcb_base);
    } else if (role == me1::kUe3BpRoleFollowerActive) {
        Ue3BpActiveExecuteFollower(pass_seq, group_id, ordinal, slot_idx, dcb_base);
    } else if (role == me1::kUe3BpRoleDynShadow) {
        Ue3BpDynShadowReleasePendingSlot();
        g_ue3_bp_dyn_b1.OnDynToken(pass_seq, slot_idx);
    } else {
        if (slot_idx != me1::kUe3BpSlotNone && ue3_bp_shadow_release_slot) {
            ue3_bp_shadow_release_slot(slot_idx);
        }
    }
}

extern "C" void me1_ue3_bp_active_on_barrier(void) {
    if (g_ue3_bp_active.leader.valid) {
        ++g_ue3_bp_active.dis_bar;
    }
    Ue3BpActiveReleasePendingSlot();
    Ue3BpDynShadowReleasePendingSlot();
    Ue3BpActiveInvalidate();
}
#endif

#if ME1_NATIVE_PASS_SHADOW && NATIVE_PASS_CORE_ENABLED
namespace {

class NativePassShadowTracker {
public:
    NativePassShadowTracker()
        : core_(native_pass::HostListMode::ShadowCompare, 64u * 1024u) {}

    void OnRasterizerDestroyed(const Rasterizer* rast) noexcept {
        if (owner_ != rast) {
            return;
        }
        EndActivePass();
        EmitSummaryIfNeeded(true);
        backend_.reset();
        resolver_.reset();
        owner_ = nullptr;
    }

    void CaptureVertexBuffers(const uint64_t* guest_addrs,
                              const uint64_t* vk_handles,
                              const uint64_t* offsets,
                              const uint64_t* sizes,
                              uint32_t count) noexcept {
        const u32 n = std::min<u32>(count, kMaxCapturedVbs);
        captured_vb_count_ = n;
        for (u32 i = 0; i < n; ++i) {
            captured_vbs_[i].guest_addr = guest_addrs[i];
            captured_vbs_[i].vk_handle = vk_handles[i];
            captured_vbs_[i].offset = offsets[i];
            captured_vbs_[i].size = sizes[i];
        }
    }

    void CaptureIndexBuffer(uint64_t guest_addr,
                            uint64_t vk_handle,
                            uint64_t offset,
                            uint64_t size) noexcept {
        captured_ib_.guest_addr = guest_addr;
        captured_ib_.vk_handle = vk_handle;
        captured_ib_.offset = offset;
        captured_ib_.size = size;
        captured_ib_valid_ = (guest_addr != 0 && vk_handle != 0);
    }

    void OnBarrier() noexcept {
        if (pass_open_ && active_is_p1_) {
            ++p1_split_bar_;
            EndActivePass();
        } else {
            pending_barrier_split_ = true;
        }
    }

    void OnFlushOrFinish() noexcept {
        if (pass_open_ && active_is_p1_) {
            ++p1_split_other_;
        }
        EndActivePass();
    }

    void OnDraw(const Rasterizer* rast,
                const Instance& instance,
                Scheduler& scheduler,
                VideoCore::TextureCache& texture_cache,
                VideoCore::BufferCache& buffer_cache,
                const RenderState& state,
                const std::array<VideoCore::ImageId, AmdGpu::NUM_COLOR_BUFFERS>& cb_ids,
                VideoCore::ImageId db_id,
                bool had_barriers,
                const AmdGpu::Regs& regs,
                const GraphicsPipeline* pipeline,
                bool is_indexed,
                u32 index_offset,
                u32 vertex_offset,
                u32 instance_offset) noexcept {
        const u32 rt_count = std::min<u32>(state.num_color_attachments, native_pass::kMaxColorTargets);
        u32 rt_fmt = 0u;
        for (u32 i = 0; i < rt_count; ++i) {
            if (cb_ids[i]) {
                rt_fmt = static_cast<u32>(texture_cache.GetImage(cb_ids[i]).info.pixel_format);
                break;
            }
        }
        const u32 ds_fmt = db_id
            ? static_cast<u32>(texture_cache.GetImage(db_id).info.pixel_format)
            : 0u;
        const bool is_p1 = (rt_fmt == native_pass::kPass1RtFormat &&
                            ds_fmt == native_pass::kPass1DsFormat &&
                            state.width == native_pass::kPass1Width &&
                            state.height == native_pass::kPass1Height);

        if (!pipeline) {
            ++rej_pipe_;
            if (is_p1) {
                ++p1_rej_pipe_;
            }
            return;
        }
        EnsureAttached(rast, instance, scheduler, texture_cache, buffer_cache);

        native_pass::BeginPassCmd begin_cmd{};
        begin_cmd.rt_count = rt_count;
        for (u32 i = 0; i < rt_count; ++i) {
            begin_cmd.rt_ids[i] = static_cast<u64>(
                reinterpret_cast<uintptr_t>(static_cast<VkImageView>(state.color_attachments[i].image_view)));
        }
        if (state.depth_stencil_attachment.image_view &&
            (state.depth_stencil_attachment.has_depth || state.depth_stencil_attachment.has_stencil)) {
            begin_cmd.ds_id = static_cast<u64>(
                reinterpret_cast<uintptr_t>(static_cast<VkImageView>(state.depth_stencil_attachment.image_view)));
        }
        begin_cmd.render_area.x = 0;
        begin_cmd.render_area.y = 0;
        begin_cmd.render_area.width = state.width;
        begin_cmd.render_area.height = state.height;

        const u64 rp_gen = scheduler.GetRenderPassGen();
        const u64 tc_epoch = texture_cache.GetEpoch();
        const bool rt_changed =
            begin_cmd.rt_count != active_begin_.rt_count ||
            begin_cmd.render_area.width != active_begin_.render_area.width ||
            begin_cmd.render_area.height != active_begin_.render_area.height ||
            std::memcmp(begin_cmd.rt_ids.data(), active_begin_.rt_ids.data(),
                        rt_count * sizeof(u64)) != 0;
        const bool ds_changed = (begin_cmd.ds_id != active_begin_.ds_id);
        const bool same_pass = pass_open_ && rp_gen == active_rp_gen_ && !rt_changed && !ds_changed;
        if (!same_pass) {
            if (pass_open_ && active_is_p1_) {
                if (rt_changed) {
                    ++p1_split_rt_;
                } else if (ds_changed) {
                    ++p1_split_ds_;
                } else if (had_barriers || tc_epoch != active_tc_epoch_ || pending_barrier_split_) {
                    ++p1_split_bar_;
                } else {
                    ++p1_split_other_;
                }
            }
            EndActivePass();
            StartPass(rp_gen, tc_epoch, is_p1, begin_cmd, state, cb_ids, db_id);
        }

        if (!pass_open_ || pass_aborted_) {
            return;
        }

        // Validate pipeline resolution in shadow resolver (read-only).
        native_pass::SetPipelineCmd pipe_cmd{};
        pipe_cmd.pipeline_id = static_cast<u64>(reinterpret_cast<uintptr_t>(pipeline));
        resolver_->RegisterPipeline(pipe_cmd.pipeline_id, pipeline);
        native_pass::ResolvedPipeline resolved_pipe{};
        if (!resolver_->ResolvePipeline(pipe_cmd, resolved_pipe)) {
            ++rej_pipe_;
            if (active_is_p1_) {
                ++p1_rej_pipe_;
            }
            core_.AbortPass(native_pass::FallbackReason::BackendRejected, 1u);
            pass_aborted_ = true;
            return;
        }
        if (!core_.SetPipeline(pipe_cmd)) {
            ++rej_other_;
            if (active_is_p1_) {
                ++p1_rej_other_;
            }
            pass_aborted_ = true;
            return;
        }

        // Viewport & scissor from current scheduler dynamic state (read-only).
        const auto& dyn = scheduler.GetDynamicState();
        native_pass::SetViewportCmd vp_cmd{};
        if (!dyn.viewports.empty()) {
            const auto& v = dyn.viewports[0];
            vp_cmd.viewport.x = v.x;
            vp_cmd.viewport.y = v.y;
            vp_cmd.viewport.width = v.width;
            vp_cmd.viewport.height = v.height;
            vp_cmd.viewport.min_depth = v.minDepth;
            vp_cmd.viewport.max_depth = v.maxDepth;
        } else {
            vp_cmd.viewport.width = static_cast<float>(state.width);
            vp_cmd.viewport.height = static_cast<float>(state.height);
            vp_cmd.viewport.min_depth = 0.0f;
            vp_cmd.viewport.max_depth = 1.0f;
        }
        if (!core_.SetViewport(vp_cmd)) {
            ++rej_other_;
            if (active_is_p1_) {
                ++p1_rej_other_;
            }
            pass_aborted_ = true;
            return;
        }
        pm4_snapshot_.last_viewport = vp_cmd.viewport;
        pm4_snapshot_.has_viewport = true;

        native_pass::SetScissorCmd sc_cmd{};
        if (!dyn.scissors.empty()) {
            const auto& s = dyn.scissors[0];
            sc_cmd.scissor.x = s.offset.x;
            sc_cmd.scissor.y = s.offset.y;
            sc_cmd.scissor.width = s.extent.width;
            sc_cmd.scissor.height = s.extent.height;
        } else {
            sc_cmd.scissor.width = state.width;
            sc_cmd.scissor.height = state.height;
        }
        if (!core_.SetScissor(sc_cmd)) {
            ++rej_other_;
            if (active_is_p1_) {
                ++p1_rej_other_;
            }
            pass_aborted_ = true;
            return;
        }

        u32 index_width = 0u;
        bool is_index16 = false;
        if (is_indexed) {
            is_index16 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16;
            const bool is_index32 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index32;
            index_width = is_index16 ? 2u : (is_index32 ? 4u : 0u);
            if (index_width == 0u) {
                ++rej_buf_;
                if (active_is_p1_) {
                    ++p1_rej_buf_;
                }
                core_.AbortPass(native_pass::FallbackReason::BackendRejected, 2u);
                pass_aborted_ = true;
                return;
            }
        }

        // Register already-resolved PM4 VB/IB handles (strictly read-only on BufferCache).
        for (u32 i = 0; i < captured_vb_count_; ++i) {
            if (captured_vbs_[i].guest_addr != 0 && captured_vbs_[i].vk_handle != 0) {
                resolver_->RegisterBuffer(
                    captured_vbs_[i].guest_addr,
                    vk::Buffer{reinterpret_cast<VkBuffer>(static_cast<uintptr_t>(captured_vbs_[i].vk_handle))},
                    static_cast<vk::DeviceSize>(captured_vbs_[i].offset),
                    static_cast<vk::DeviceSize>(captured_vbs_[i].size));
            }
        }
        if (is_indexed && captured_ib_valid_) {
            resolver_->RegisterBuffer(
                captured_ib_.guest_addr,
                vk::Buffer{reinterpret_cast<VkBuffer>(static_cast<uintptr_t>(captured_ib_.vk_handle))},
                static_cast<vk::DeviceSize>(captured_ib_.offset),
                static_cast<vk::DeviceSize>(captured_ib_.size));
        }

        native_pass::SetBuffersCmd buf_cmd{};
        Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> attrs;
        Vulkan::VertexInputs<vk::VertexInputBindingDescription2EXT> bindings;
        Vulkan::VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors;
        Vulkan::VertexInputs<AmdGpu::Buffer> guest_buffers;
        pipeline->GetVertexInputs(attrs, bindings, divisors, guest_buffers,
                                  regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1);
        u32 vb_count = 0;
        for (u32 i = 0; i < static_cast<u32>(guest_buffers.size()) && vb_count < native_pass::kMaxVertexBuffers; ++i) {
            if (guest_buffers[i].base_address == 0 || guest_buffers[i].GetSize() == 0) {
                continue;
            }
            buf_cmd.vertex_buffers[vb_count].buffer_id = guest_buffers[i].base_address;
            buf_cmd.vertex_buffers[vb_count].offset = 0;
            buf_cmd.vertex_buffers[vb_count].stride = static_cast<u32>(guest_buffers[i].GetStride());
            native_pass::ResolvedBuffer resolved_vb{};
            if (!resolver_->ResolveVertexBuffer(buf_cmd.vertex_buffers[vb_count], resolved_vb)) {
                ++rej_buf_;
                if (active_is_p1_) {
                    ++p1_rej_buf_;
                }
                core_.AbortPass(native_pass::FallbackReason::BackendRejected, 3u);
                pass_aborted_ = true;
                return;
            }
            ++vb_count;
        }
        buf_cmd.vertex_buffer_count = vb_count;

        if (is_indexed) {
            const u64 ib_addr = regs.index_base_address.Address<u64>() + u64(index_offset) * index_width;
            buf_cmd.index_buffer.buffer_id = ib_addr;
            buf_cmd.index_buffer.offset = 0;
            buf_cmd.index_buffer.type = is_index16 ? native_pass::IndexType::UInt16 : native_pass::IndexType::UInt32;
            native_pass::ResolvedBuffer resolved_ib{};
            if (!resolver_->ResolveIndexBuffer(buf_cmd.index_buffer, resolved_ib)) {
                ++rej_buf_;
                if (active_is_p1_) {
                    ++p1_rej_buf_;
                }
                core_.AbortPass(native_pass::FallbackReason::BackendRejected, 4u);
                pass_aborted_ = true;
                return;
            }
        }
        if (!core_.SetBuffers(buf_cmd)) {
            ++rej_other_;
            if (active_is_p1_) {
                ++p1_rej_other_;
            }
            pass_aborted_ = true;
            return;
        }
        if (is_indexed) {
            pm4_snapshot_.last_index_buffer = buf_cmd.index_buffer;

            native_pass::DrawIndexedCmd draw_cmd{};
            draw_cmd.index_count = regs.num_indices;
            draw_cmd.instance_count = regs.num_instances.NumInstances();
            draw_cmd.first_index = 0u;
            draw_cmd.vertex_offset = static_cast<s32>(vertex_offset);
            draw_cmd.first_instance = instance_offset;
            if (!core_.DrawIndexed(draw_cmd)) {
                ++rej_other_;
                if (active_is_p1_) {
                    ++p1_rej_other_;
                }
                pass_aborted_ = true;
                return;
            }

            if (pm4_snapshot_.draw_count < native_pass::kMaxShadowDraws) {
                auto& sig = pm4_snapshot_.draws[pm4_snapshot_.draw_count];
                sig.index_count = draw_cmd.index_count;
                sig.instance_count = draw_cmd.instance_count;
                sig.first_index = draw_cmd.first_index;
                sig.vertex_offset = draw_cmd.vertex_offset;
                sig.first_instance = draw_cmd.first_instance;
                sig.viewport = pm4_snapshot_.last_viewport;
                sig.index_buffer = pm4_snapshot_.last_index_buffer;
                sig.is_indexed = true;
            }
        } else {
            native_pass::DrawCmd draw_cmd{};
            draw_cmd.vertex_count = regs.num_indices;
            draw_cmd.instance_count = regs.num_instances.NumInstances();
            draw_cmd.first_vertex = vertex_offset;
            draw_cmd.first_instance = instance_offset;
            if (!core_.Draw(draw_cmd)) {
                ++rej_other_;
                if (active_is_p1_) {
                    ++p1_rej_other_;
                }
                pass_aborted_ = true;
                return;
            }

            if (pm4_snapshot_.draw_count < native_pass::kMaxShadowDraws) {
                auto& sig = pm4_snapshot_.draws[pm4_snapshot_.draw_count];
                sig.index_count = draw_cmd.vertex_count;
                sig.instance_count = draw_cmd.instance_count;
                sig.first_index = 0u;
                sig.vertex_offset = static_cast<s32>(draw_cmd.first_vertex);
                sig.first_instance = draw_cmd.first_instance;
                sig.viewport = pm4_snapshot_.last_viewport;
                sig.index_buffer = native_pass::IndexBufferBinding{};
                sig.is_indexed = false;
            }
        }
        ++pm4_snapshot_.draw_count;
        ++total_draws_;
        if (active_is_p1_) {
            ++p1_draws_;
        }
    }

    void EndActivePass() noexcept {
        if (!pass_open_) {
            return;
        }
        pass_open_ = false;
        const bool was_p1 = active_is_p1_;
        active_is_p1_ = false;
        if (pass_aborted_) {
            pass_aborted_ = false;
            return;
        }
        native_pass::EndPassCmd end_cmd{};
        end_cmd.pass_id = active_pass_id_;
        if (!core_.EndPass(end_cmd)) {
            ++rej_other_;
            if (was_p1) {
                ++p1_rej_other_;
            }
            return;
        }
        const auto cmp = core_.CompareShadowWithPm4(pm4_snapshot_);
        ++total_passes_;
        if (was_p1) {
            ++p1_passes_;
            if (cmp.matched) {
                ++p1_matched_;
            } else {
                ++p1_mismatched_;
            }
        }
    }

    void OnFrameSubmit() noexcept {
        EndActivePass();
        pending_barrier_split_ = false;
        core_.SwapFrameBuffers();
        ++frame_count_;
        EmitSummaryIfNeeded(false);
    }

private:
    static constexpr u32 kMaxCapturedVbs = 16u;

    struct CapturedBuffer {
        u64 guest_addr = 0;
        u64 vk_handle = 0;
        u64 offset = 0;
        u64 size = 0;
    };

    void EnsureAttached(const Rasterizer* rast,
                        const Instance& instance,
                        Scheduler& scheduler,
                        VideoCore::TextureCache& texture_cache,
                        VideoCore::BufferCache& buffer_cache) noexcept {
        if (owner_ == rast && resolver_ && backend_) {
            return;
        }
        EndActivePass();
        owner_ = rast;
        resolver_ = std::make_unique<native_pass::NativePassVkResolver>(
            instance, texture_cache, buffer_cache);
        backend_ = std::make_unique<native_pass::NativePassVkBackend>(
            instance, scheduler, *resolver_);
    }

    void StartPass(u64 rp_gen,
                   u64 tc_epoch,
                   bool is_p1,
                   const native_pass::BeginPassCmd& begin_cmd,
                   const RenderState& state,
                   const std::array<VideoCore::ImageId, AmdGpu::NUM_COLOR_BUFFERS>& cb_ids,
                   VideoCore::ImageId db_id) noexcept {
        active_pass_id_ = ++next_pass_id_;
        active_rp_gen_ = rp_gen;
        active_tc_epoch_ = tc_epoch;
        active_is_p1_ = is_p1;
        pending_barrier_split_ = false;
        active_begin_ = begin_cmd;
        active_begin_.pass_id = active_pass_id_;
        pass_open_ = true;
        pass_aborted_ = false;

        pm4_snapshot_ = native_pass::PassSnapshot{};
        pm4_snapshot_.pass_id = active_pass_id_;
        pm4_snapshot_.rt_count = active_begin_.rt_count;
        pm4_snapshot_.rt_ids = active_begin_.rt_ids;
        pm4_snapshot_.ds_id = active_begin_.ds_id;

        resolver_->ResetPassBindings();
        for (u32 i = 0; i < active_begin_.rt_count; ++i) {
            if (active_begin_.rt_ids[i] == 0) {
                continue;
            }
            resolver_->RegisterColorAttachment(active_begin_.rt_ids[i], cb_ids[i], state.color_attachments[i]);
            Vulkan::RenderAttachment resolved_rt{};
            if (!resolver_->ResolveColorAttachment(active_begin_.rt_ids[i], i, false, resolved_rt)) {
                ++rej_rt_;
                if (active_is_p1_) {
                    ++p1_rej_rt_;
                }
                pass_aborted_ = true;
                return;
            }
        }
        if (active_begin_.ds_id != 0) {
            resolver_->RegisterDepthStencilAttachment(active_begin_.ds_id, db_id, state.depth_stencil_attachment);
            Vulkan::RenderAttachment resolved_ds{};
            if (!resolver_->ResolveDepthStencilAttachment(active_begin_.ds_id, false, false, resolved_ds)) {
                ++rej_rt_;
                if (active_is_p1_) {
                    ++p1_rej_rt_;
                }
                pass_aborted_ = true;
                return;
            }
        }
        if (!core_.BeginPass(active_begin_)) {
            ++rej_other_;
            if (active_is_p1_) {
                ++p1_rej_other_;
            }
            pass_aborted_ = true;
        }
    }

    void EmitSummaryIfNeeded(bool force) noexcept {
        if (!force && (frame_count_ == 0 || (frame_count_ % 300ULL) != 0ULL)) {
            return;
        }
        if (!lift_session_log_line) {
            return;
        }
        const auto& st = core_.Stats();
        char buf[384];
        std::snprintf(
            buf, sizeof(buf),
            "[NATIVE_PASS_SHADOW] frame=%llu passes=%llu draws=%llu matched=%llu mismatched=%llu rej_rt=%llu rej_pipe=%llu rej_buf=%llu rej_other=%llu",
            static_cast<unsigned long long>(frame_count_),
            static_cast<unsigned long long>(total_passes_),
            static_cast<unsigned long long>(total_draws_),
            static_cast<unsigned long long>(st.shadow_passes_matched),
            static_cast<unsigned long long>(st.shadow_passes_mismatched),
            static_cast<unsigned long long>(rej_rt_),
            static_cast<unsigned long long>(rej_pipe_),
            static_cast<unsigned long long>(rej_buf_),
            static_cast<unsigned long long>(rej_other_));
        lift_session_log_line(buf);

        std::snprintf(
            buf, sizeof(buf),
            "[NATIVE_PASS_P1] frame=%llu passes=%llu draws=%llu matched=%llu mismatched=%llu rej_rt=%llu rej_pipe=%llu rej_buf=%llu rej_other=%llu split_rt=%llu split_ds=%llu split_bar=%llu split_other=%llu",
            static_cast<unsigned long long>(frame_count_),
            static_cast<unsigned long long>(p1_passes_),
            static_cast<unsigned long long>(p1_draws_),
            static_cast<unsigned long long>(p1_matched_),
            static_cast<unsigned long long>(p1_mismatched_),
            static_cast<unsigned long long>(p1_rej_rt_),
            static_cast<unsigned long long>(p1_rej_pipe_),
            static_cast<unsigned long long>(p1_rej_buf_),
            static_cast<unsigned long long>(p1_rej_other_),
            static_cast<unsigned long long>(p1_split_rt_),
            static_cast<unsigned long long>(p1_split_ds_),
            static_cast<unsigned long long>(p1_split_bar_),
            static_cast<unsigned long long>(p1_split_other_));
        lift_session_log_line(buf);
#if ME1_NATIVE_PASS_P2_ACTIVE
        const auto st2 = backend_ ? backend_->Pass2ActiveStats() : native_pass::VkPass2ActiveStats{};
        const u64 p2_total_fb = p2_fb_bar_ + p2_fb_state_ + p2_fb_res_;
        std::snprintf(
            buf, sizeof(buf),
            "[NATIVE_PASS_P2_ACT] frame=%llu p2_passes=%llu p2_draws=%llu p2_nonidx=%llu coalesced=%llu fallbacks=%llu fb_cpsync=%llu fb_tcepoch=%llu fb_flush=%llu fb_state=%llu fb_res=%llu",
            static_cast<unsigned long long>(frame_count_),
            static_cast<unsigned long long>(st2.p2_passes_executed),
            static_cast<unsigned long long>(st2.p2_draws_submitted),
            static_cast<unsigned long long>(p2_nonidx_draws_),
            static_cast<unsigned long long>(st2.p2_passes_coalesced),
            static_cast<unsigned long long>(p2_total_fb),
            static_cast<unsigned long long>(p2_fb_cpsync_),
            static_cast<unsigned long long>(p2_fb_tcepoch_),
            static_cast<unsigned long long>(p2_fb_flush_),
            static_cast<unsigned long long>(p2_fb_state_),
            static_cast<unsigned long long>(p2_fb_res_));
        lift_session_log_line(buf);
#endif
    }

    const Rasterizer* owner_ = nullptr;
    native_pass::NativePassCore core_;
    std::unique_ptr<native_pass::NativePassVkResolver> resolver_;
    std::unique_ptr<native_pass::NativePassVkBackend> backend_;
    native_pass::BeginPassCmd active_begin_{};
    native_pass::PassSnapshot pm4_snapshot_{};
    std::array<CapturedBuffer, kMaxCapturedVbs> captured_vbs_{};
    u32 captured_vb_count_ = 0;
    CapturedBuffer captured_ib_{};
    bool captured_ib_valid_ = false;
    u64 next_pass_id_ = 0;
    u64 active_pass_id_ = 0;
    u64 active_rp_gen_ = 0;
    u64 active_tc_epoch_ = 0;
    bool active_is_p1_ = false;
    bool pending_barrier_split_ = false;
    bool pass_open_ = false;
    bool pass_aborted_ = false;
    u64 frame_count_ = 0;
    u64 total_passes_ = 0;
    u64 total_draws_ = 0;
    u64 rej_rt_ = 0;
    u64 rej_pipe_ = 0;
    u64 rej_buf_ = 0;
    u64 rej_other_ = 0;
    u64 p1_passes_ = 0;
    u64 p1_draws_ = 0;
    u64 p1_matched_ = 0;
    u64 p1_mismatched_ = 0;
    u64 p1_rej_rt_ = 0;
    u64 p1_rej_pipe_ = 0;
    u64 p1_rej_buf_ = 0;
    u64 p1_rej_other_ = 0;
    u64 p1_split_rt_ = 0;
    u64 p1_split_ds_ = 0;
    u64 p1_split_bar_ = 0;
    u64 p1_split_other_ = 0;
};

NativePassShadowTracker g_native_pass_shadow;

}  // namespace
#endif  // ME1_NATIVE_PASS_SHADOW && NATIVE_PASS_CORE_ENABLED

#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
namespace {

class NativePassP1ActiveDriver {
public:
    NativePassP1ActiveDriver()
        : core_(native_pass::HostListMode::Active, 64u * 1024u) {}

    void OnRasterizerDestroyed(const Rasterizer* rast) noexcept {
        if (owner_ != rast) {
            return;
        }
        FlushOpenPass1();
        EmitSummaryIfNeeded(true);
        backend_.reset();
        resolver_.reset();
        owner_ = nullptr;
    }

    void CaptureVertexBuffers(const uint64_t* guest_addrs,
                              const uint64_t* vk_handles,
                              const uint64_t* offsets,
                              const uint64_t* sizes,
                              uint32_t count) noexcept {
        const u32 n = std::min<u32>(count, kMaxCapturedVbs);
        captured_vb_count_ = n;
        for (u32 i = 0; i < n; ++i) {
            captured_vbs_[i].guest_addr = guest_addrs[i];
            captured_vbs_[i].vk_handle = vk_handles[i];
            captured_vbs_[i].offset = offsets[i];
            captured_vbs_[i].size = sizes[i];
        }
    }

    void CaptureIndexBuffer(uint64_t guest_addr,
                            uint64_t vk_handle,
                            uint64_t offset,
                            uint64_t size) noexcept {
        captured_ib_.guest_addr = guest_addr;
        captured_ib_.vk_handle = vk_handle;
        captured_ib_.offset = offset;
        captured_ib_.size = size;
        captured_ib_valid_ = (guest_addr != 0 && vk_handle != 0);
    }

    void FlushOpenPass1() noexcept {
        if (backend_) {
            backend_->FlushCoalescedPass1Rendering();
        }
        last_p1_valid_ = false;
    }

    void OnBarrier() noexcept {
        if (backend_ && backend_->HasOpenCoalescedPass1()) {
#if ME1_NATIVE_PASS_P2_ACTIVE
            if (backend_->HasOpenCoalescedPass2()) {
                ++p2_fb_cpsync_;
            } else {
                ++fb_cpsync_;
            }
#else
            ++fb_cpsync_;
#endif
        }
        FlushOpenPass1();
    }

    void OnFlushOrFinish() noexcept {
        if (backend_ && backend_->HasOpenCoalescedPass1()) {
#if ME1_NATIVE_PASS_P2_ACTIVE
            if (backend_->HasOpenCoalescedPass2()) {
                ++p2_fb_flush_;
            } else {
                ++fb_flush_;
            }
#else
            ++fb_flush_;
#endif
        }
        FlushOpenPass1();
    }

    void OnFrameSubmit() noexcept {
        FlushOpenPass1();
        core_.SwapFrameBuffers();
        ++frame_count_;
        EmitSummaryIfNeeded(false);
    }

    void RecordCpPhaseTicks(u64 prep_ticks,
                            u64 bindres_ticks,
                            u64 dyn_ticks,
                            u64 native_ticks) noexcept {
        win_prep_ticks_ += prep_ticks;
        win_bindres_ticks_ += bindres_ticks;
        win_dyn_ticks_ += dyn_ticks;
        win_native_ticks_ += native_ticks;
    }

    bool TryExecuteDraw(const Rasterizer* rast,
                        const Instance& instance,
                        Scheduler& scheduler,
                        VideoCore::TextureCache& texture_cache,
                        VideoCore::BufferCache& buffer_cache,
                        const RenderState& state,
                        const std::array<VideoCore::ImageId, AmdGpu::NUM_COLOR_BUFFERS>& cb_ids,
                        VideoCore::ImageId db_id,
                        bool had_barriers,
                        bool attachment_feedback_loop,
                        bool oq_active,
                        bool t487_active,
                        u32 db_count_control,
                        const AmdGpu::Regs& regs,
                        const GraphicsPipeline* pipeline,
                        bool is_indexed,
                        u32 index_offset,
                        u32 vertex_offset,
                        u32 instance_offset) noexcept {
        const u64 ds_id_raw = state.depth_stencil_attachment.image_view
            ? static_cast<u64>(reinterpret_cast<uintptr_t>(
                  static_cast<VkImageView>(state.depth_stencil_attachment.image_view)))
            : 0u;
        const u64 rt0_id_raw = (state.num_color_attachments > 0u && state.color_attachments[0].image_view)
            ? static_cast<u64>(reinterpret_cast<uintptr_t>(
                  static_cast<VkImageView>(state.color_attachments[0].image_view)))
            : 0u;

        bool fast_open_match = false;
        bool is_p1 = false;
#if ME1_NATIVE_PASS_P2_ACTIVE
        bool is_p2 = false;
#endif
        u32 rt_fmt = 0u;
        u32 ds_fmt = 0u;

        if (owner_ == rast && backend_ && backend_->HasOpenCoalescedPass1() &&
            scheduler.IsRendering() &&
            scheduler.GetRenderPassGen() == backend_->OpenRenderPassGen() &&
            state.width == native_pass::kPass1Width &&
            state.height == native_pass::kPass1Height) {
            const auto& open_key = backend_->OpenPass1TargetKey();
#if ME1_NATIVE_PASS_P2_ACTIVE
            const bool same_rt_cnt = (state.num_color_attachments == open_key.rt_count);
#else
            const bool same_rt_cnt = (state.num_color_attachments == 1u);
#endif
            if (same_rt_cnt && open_key.rt0_id == rt0_id_raw && open_key.ds_id == ds_id_raw &&
                scheduler.GetRenderState() == state) {
                fast_open_match = true;
                rt_fmt = open_key.rt_format;
                ds_fmt = open_key.ds_format;
#if ME1_NATIVE_PASS_P2_ACTIVE
                is_p2 = open_key.IsPass2Target();
                is_p1 = !is_p2;
#else
                is_p1 = true;
#endif
            }
        }

        if (!fast_open_match) {
            const u32 rt_count = std::min<u32>(state.num_color_attachments, native_pass::kMaxColorTargets);
            for (u32 i = 0; i < rt_count; ++i) {
                if (cb_ids[i]) {
                    rt_fmt = static_cast<u32>(texture_cache.GetImage(cb_ids[i]).info.pixel_format);
                    break;
                }
            }
            ds_fmt = db_id
                ? static_cast<u32>(texture_cache.GetImage(db_id).info.pixel_format)
                : 0u;
            is_p1 = (rt_fmt == native_pass::kPass1RtFormat &&
                     ds_fmt == native_pass::kPass1DsFormat &&
                     state.width == native_pass::kPass1Width &&
                     state.height == native_pass::kPass1Height);
#if ME1_NATIVE_PASS_P2_ACTIVE
            is_p2 = (state.num_color_attachments == 0u &&
                     ds_fmt == native_pass::kPass1DsFormat &&
                     state.width == native_pass::kPass1Width &&
                     state.height == native_pass::kPass1Height);
            if (!is_p1 && !is_p2) {
                FlushOpenPass1();
                return false;
            }
#else
            if (!is_p1) {
                FlushOpenPass1();
                return false;
            }
#endif
        }

        EnsureAttached(rast, instance, scheduler, texture_cache, buffer_cache);

        const u64 tc_epoch = texture_cache.GetEpoch();

        // Atomic fallback on barriers or attachment feedback loop.
        if (had_barriers || attachment_feedback_loop) {
            FlushOpenPass1();
#if ME1_NATIVE_PASS_P2_ACTIVE
            if (is_p2) {
                ++p2_fb_bar_;
            } else {
                ++fb_bar_;
            }
#else
            ++fb_bar_;
#endif
            return false;
        }

        // Track texture_cache epoch transitions that broke an open Pass #1/#2 render pass.
        if (backend_ && backend_->HasOpenCoalescedPass1() && last_p1_valid_ &&
            tc_epoch != last_p1_tc_epoch_ &&
            (!scheduler.IsRendering() ||
             scheduler.GetRenderPassGen() != backend_->OpenRenderPassGen())) {
#if ME1_NATIVE_PASS_P2_ACTIVE
            if (backend_->HasOpenCoalescedPass2()) {
                ++p2_fb_tcepoch_;
            } else {
                ++fb_tcepoch_;
            }
#else
            ++fb_tcepoch_;
#endif
        }

        // Atomic fallback on unsupported state, clears, multi-layer/resolve, active OQ, or sync.
        const auto& dyn = scheduler.GetDynamicState();
        const bool is_index16 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16;
        const bool is_index32 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index32;
        const u32 index_width = is_index16 ? 2u : (is_index32 ? 4u : 0u);
#if ME1_NATIVE_PASS_P2_ACTIVE
        const bool invalid_color_cnt = is_p2
            ? (state.num_color_attachments != 0u)
            : (state.num_color_attachments != 1u);
        const bool has_clear =
            (!is_p2 && state.color_attachments[0].is_clear != 0u) ||
            state.depth_stencil_attachment.depth_clear ||
            state.depth_stencil_attachment.stencil_clear;
#else
        const bool invalid_color_cnt = (state.num_color_attachments != 1u);
        const bool has_clear =
            (state.color_attachments[0].is_clear != 0u) ||
            state.depth_stencil_attachment.depth_clear ||
            state.depth_stencil_attachment.stencil_clear;
#endif
        bool bad_vp_sc = false;
        if (!dyn.viewports.empty()) {
            const auto& v = dyn.viewports[0];
            if (!std::isfinite(v.x) || !std::isfinite(v.y) ||
                !std::isfinite(v.width) || !std::isfinite(v.height) ||
                !std::isfinite(v.minDepth) || !std::isfinite(v.maxDepth) ||
                v.width <= 0.0f || v.height == 0.0f ||
                v.minDepth < 0.0f || v.minDepth > 1.0f ||
                v.maxDepth < 0.0f || v.maxDepth > 1.0f) {
                bad_vp_sc = true;
            }
        }
        if (!dyn.scissors.empty()) {
            const auto& s = dyn.scissors[0];
            if (s.offset.x < 0 || s.offset.y < 0) {
                bad_vp_sc = true;
            }
        }
        u32 st_mask = 0u;
        if (invalid_color_cnt) st_mask |= (1u << 0);
        if (state.num_layers != 1u) st_mask |= (1u << 1);
        if (has_clear) st_mask |= (1u << 2);
        if (oq_active) st_mask |= (1u << 3);
        if (t487_active) st_mask |= (1u << 4);
        if ((is_indexed && index_width == 0u) ||
            regs.num_indices == 0u || regs.num_instances.NumInstances() == 0u) {
            st_mask |= (1u << 5);
        }
        if (bad_vp_sc) st_mask |= (1u << 6);

        if (st_mask != 0u) {
            FlushOpenPass1();
#if ME1_NATIVE_PASS_P2_ACTIVE
            if (is_p2) {
                ++p2_fb_state_;
                p2_fb_state_mask_ |= st_mask;
            } else {
                ++fb_state_;
                fb_state_mask_ |= st_mask;
            }
#else
            ++fb_state_;
            fb_state_mask_ |= st_mask;
#endif
            return false;
        }

#if ME1_NATIVE_PASS_P2_ACTIVE
        const bool missing_res = is_p2
            ? (!pipeline || !db_id || !state.depth_stencil_attachment.image_view)
            : (!pipeline || !cb_ids[0] || !db_id ||
               !state.color_attachments[0].image_view ||
               !state.depth_stencil_attachment.image_view);
#else
        const bool missing_res =
            (!pipeline || !cb_ids[0] || !db_id ||
             !state.color_attachments[0].image_view ||
             !state.depth_stencil_attachment.image_view);
#endif
        if (missing_res) {
            FlushOpenPass1();
#if ME1_NATIVE_PASS_P2_ACTIVE
            if (is_p2) {
                ++p2_fb_res_;
            } else {
                ++fb_res_;
            }
#else
            ++fb_res_;
#endif
            return false;
        }

        const u64 ds_id = ds_id_raw;
#if ME1_NATIVE_PASS_P2_ACTIVE
        const u64 rt0_id = is_p2 ? 0u : rt0_id_raw;
#else
        const u64 rt0_id = rt0_id_raw;
#endif

        native_pass::Pass1TargetKey target_key{};
        target_key.rt_format = rt_fmt;
        target_key.ds_format = ds_fmt;
        target_key.width = state.width;
        target_key.height = state.height;
        target_key.rt0_id = rt0_id;
        target_key.ds_id = ds_id;
#if ME1_NATIVE_PASS_P2_ACTIVE
        target_key.rt_count = is_p2 ? 0u : 1u;
#endif

        // Configure optional upstream occlusion hook inside the active render pass.
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
        pending_dbcc_ = db_count_control;
        if (s_occlusion) {
            backend_->SetBeforeDrawHook(&NativePassP1ActiveDriver::BeforeDrawOcclusionHook, this);
        } else {
            backend_->SetBeforeDrawHook(nullptr, nullptr);
        }
#else
        (void)db_count_control;
        backend_->SetBeforeDrawHook(nullptr, nullptr);
#endif

        Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> attrs;
        Vulkan::VertexInputs<vk::VertexInputBindingDescription2EXT> bindings;
        Vulkan::VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors;
        Vulkan::VertexInputs<AmdGpu::Buffer> guest_buffers;
        pipeline->GetVertexInputs(attrs, bindings, divisors, guest_buffers,
                                  regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1);

        // Coalesced fast-path: bypass NativePassCore arena & NativePassVkResolver when
        // the open render pass already matches target_key + RenderState.
        if (fast_open_match && backend_->CanExecuteCoalescedFast(target_key, state)) {
            native_pass::NativePassVkBackend::CoalescedDrawFastDesc desc{};
            desc.target_key = target_key;
            desc.pipeline.handle = pipeline->Handle();
            desc.pipeline.use_bind_vertex_buffers2 = instance.IsVertexInputDynamicState();
            if (!desc.pipeline.handle) {
                FlushOpenPass1();
#if ME1_NATIVE_PASS_P2_ACTIVE
                if (is_p2) {
                    ++p2_fb_res_;
                } else {
                    ++fb_res_;
                }
#else
                ++fb_res_;
#endif
                return false;
            }

            u32 vb_count = 0u;
            bool vb_resolved_ok = true;
            for (u32 i = 0; i < static_cast<u32>(guest_buffers.size()); ++i) {
                if (guest_buffers[i].base_address == 0 || guest_buffers[i].GetSize() == 0) {
                    continue;
                }
                if (vb_count >= native_pass::kMaxVertexBuffers) {
                    FlushOpenPass1();
#if ME1_NATIVE_PASS_P2_ACTIVE
                    if (is_p2) {
                        ++p2_fb_state_;
                        p2_fb_state_mask_ |= (1u << 7);
                    } else {
                        ++fb_state_;
                        fb_state_mask_ |= (1u << 7);
                    }
#else
                    ++fb_state_;
                    fb_state_mask_ |= (1u << 7);
#endif
                    return false;
                }
                const u64 guest_addr = guest_buffers[i].base_address;
                bool found = false;
                for (u32 c = 0; c < captured_vb_count_; ++c) {
                    if (captured_vbs_[c].guest_addr == guest_addr && captured_vbs_[c].vk_handle != 0) {
                        desc.vb_handles[vb_count] = vk::Buffer{
                            reinterpret_cast<VkBuffer>(static_cast<uintptr_t>(captured_vbs_[c].vk_handle))};
                        desc.vb_offsets[vb_count] = static_cast<vk::DeviceSize>(captured_vbs_[c].offset);
                        desc.vb_sizes[vb_count] = (captured_vbs_[c].size == 0)
                            ? VK_WHOLE_SIZE
                            : static_cast<vk::DeviceSize>(captured_vbs_[c].size);
                        desc.vb_strides[vb_count] = static_cast<vk::DeviceSize>(guest_buffers[i].GetStride());
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    vb_resolved_ok = false;
                    break;
                }
                ++vb_count;
            }
            desc.vb_count = vb_count;

            bool ib_resolved_ok = true;
            if (is_indexed) {
                const u64 ib_addr = regs.index_base_address.Address<u64>() + u64(index_offset) * index_width;
                if (captured_ib_valid_ && captured_ib_.guest_addr == ib_addr && captured_ib_.vk_handle != 0) {
                    desc.ib_handle = vk::Buffer{
                        reinterpret_cast<VkBuffer>(static_cast<uintptr_t>(captured_ib_.vk_handle))};
                    desc.ib_offset = static_cast<vk::DeviceSize>(captured_ib_.offset);
                    desc.ib_type = is_index16 ? vk::IndexType::eUint16 : vk::IndexType::eUint32;
                } else {
                    ib_resolved_ok = false;
                }
            }

            if (!vb_resolved_ok || !ib_resolved_ok) {
                FlushOpenPass1();
#if ME1_NATIVE_PASS_P2_ACTIVE
                if (is_p2) {
                    ++p2_fb_res_;
                } else {
                    ++fb_res_;
                }
#else
                ++fb_res_;
#endif
                return false;
            }

            desc.is_indexed = is_indexed;
            desc.count = regs.num_indices;
            desc.instance_count = regs.num_instances.NumInstances();
            desc.first_index = 0u;
            desc.vertex_offset = static_cast<s32>(vertex_offset);
            desc.first_instance = instance_offset;

            if (backend_->ExecuteCoalescedDrawFast(desc, state)) {
                last_p1_tc_epoch_ = tc_epoch;
                last_p1_valid_ = true;
                if (!is_indexed) {
#if ME1_NATIVE_PASS_P2_ACTIVE
                    if (is_p2) {
                        ++p2_nonidx_draws_;
                    } else {
                        ++p1_nonidx_draws_;
                    }
#else
                    ++p1_nonidx_draws_;
#endif
                }
                return true;
            }
        }

        const u64 pass_id = ++next_pass_id_;
        native_pass::BeginPassCmd begin_cmd{};
        begin_cmd.pass_id = pass_id;
#if ME1_NATIVE_PASS_P2_ACTIVE
        begin_cmd.rt_count = is_p2 ? 0u : 1u;
        if (!is_p2) {
            begin_cmd.rt_ids[0] = rt0_id;
        }
#else
        begin_cmd.rt_count = 1u;
        begin_cmd.rt_ids[0] = rt0_id;
#endif
        begin_cmd.ds_id = ds_id;
        begin_cmd.render_area = {0, 0, state.width, state.height};
        begin_cmd.clear_mask = 0u;

        // Register already-resolved read-only handles in resolver without mutating caches.
        resolver_->ResetPassBindings();
#if ME1_NATIVE_PASS_P2_ACTIVE
        if (!is_p2) {
            resolver_->RegisterColorAttachment(rt0_id, cb_ids[0], state.color_attachments[0]);
        }
#else
        resolver_->RegisterColorAttachment(rt0_id, cb_ids[0], state.color_attachments[0]);
#endif
        resolver_->RegisterDepthStencilAttachment(ds_id, db_id, state.depth_stencil_attachment);

        native_pass::SetPipelineCmd pipe_cmd{};
        pipe_cmd.pipeline_id = static_cast<u64>(reinterpret_cast<uintptr_t>(pipeline));
        resolver_->RegisterPipeline(pipe_cmd.pipeline_id, pipeline);

        for (u32 i = 0; i < captured_vb_count_; ++i) {
            if (captured_vbs_[i].guest_addr != 0 && captured_vbs_[i].vk_handle != 0) {
                resolver_->RegisterBuffer(
                    captured_vbs_[i].guest_addr,
                    vk::Buffer{reinterpret_cast<VkBuffer>(static_cast<uintptr_t>(captured_vbs_[i].vk_handle))},
                    static_cast<vk::DeviceSize>(captured_vbs_[i].offset),
                    static_cast<vk::DeviceSize>(captured_vbs_[i].size));
            }
        }
        if (is_indexed && captured_ib_valid_) {
            resolver_->RegisterBuffer(
                captured_ib_.guest_addr,
                vk::Buffer{reinterpret_cast<VkBuffer>(static_cast<uintptr_t>(captured_ib_.vk_handle))},
                static_cast<vk::DeviceSize>(captured_ib_.offset),
                static_cast<vk::DeviceSize>(captured_ib_.size));
        }

        native_pass::SetViewportCmd vp_cmd{};
        if (!dyn.viewports.empty()) {
            const auto& v = dyn.viewports[0];
            vp_cmd.viewport = {v.x, v.y, v.width, v.height, v.minDepth, v.maxDepth};
        } else {
            vp_cmd.viewport = {0.0f, 0.0f, static_cast<float>(state.width),
                               static_cast<float>(state.height), 0.0f, 1.0f};
        }

        native_pass::SetScissorCmd sc_cmd{};
        if (!dyn.scissors.empty()) {
            const auto& s = dyn.scissors[0];
            sc_cmd.scissor = {s.offset.x, s.offset.y, s.extent.width, s.extent.height};
        } else {
            sc_cmd.scissor = {0, 0, state.width, state.height};
        }

        native_pass::SetBuffersCmd buf_cmd{};
        u32 vb_count = 0;
        for (u32 i = 0; i < static_cast<u32>(guest_buffers.size()); ++i) {
            if (guest_buffers[i].base_address == 0 || guest_buffers[i].GetSize() == 0) {
                continue;
            }
            if (vb_count >= native_pass::kMaxVertexBuffers) {
                FlushOpenPass1();
#if ME1_NATIVE_PASS_P2_ACTIVE
                if (is_p2) {
                    ++p2_fb_state_;
                    p2_fb_state_mask_ |= (1u << 7);
                } else {
                    ++fb_state_;
                    fb_state_mask_ |= (1u << 7);
                }
#else
                ++fb_state_;
                fb_state_mask_ |= (1u << 7);
#endif
                return false;
            }
            buf_cmd.vertex_buffers[vb_count].buffer_id = guest_buffers[i].base_address;
            buf_cmd.vertex_buffers[vb_count].offset = 0u;
            buf_cmd.vertex_buffers[vb_count].stride = static_cast<u32>(guest_buffers[i].GetStride());
            ++vb_count;
        }
        buf_cmd.vertex_buffer_count = vb_count;

        if (is_indexed) {
            const u64 ib_addr = regs.index_base_address.Address<u64>() + u64(index_offset) * index_width;
            buf_cmd.index_buffer.buffer_id = ib_addr;
            buf_cmd.index_buffer.offset = 0u;
            buf_cmd.index_buffer.type = is_index16 ? native_pass::IndexType::UInt16 : native_pass::IndexType::UInt32;
        }

        native_pass::EndPassCmd end_cmd{};
        end_cmd.pass_id = pass_id;

        bool recorded = core_.BeginPass(begin_cmd) &&
                        core_.SetPipeline(pipe_cmd) &&
                        core_.SetViewport(vp_cmd) &&
                        core_.SetScissor(sc_cmd) &&
                        core_.SetBuffers(buf_cmd);
        if (recorded) {
            if (is_indexed) {
                native_pass::DrawIndexedCmd draw_cmd{};
                draw_cmd.index_count = regs.num_indices;
                draw_cmd.instance_count = regs.num_instances.NumInstances();
                draw_cmd.first_index = 0u;
                draw_cmd.vertex_offset = static_cast<s32>(vertex_offset);
                draw_cmd.first_instance = instance_offset;
                recorded = core_.DrawIndexed(draw_cmd);
            } else {
                native_pass::DrawCmd draw_cmd{};
                draw_cmd.vertex_count = regs.num_indices;
                draw_cmd.instance_count = regs.num_instances.NumInstances();
                draw_cmd.first_vertex = vertex_offset;
                draw_cmd.first_instance = instance_offset;
                recorded = core_.Draw(draw_cmd);
            }
        }
        if (!recorded || !core_.EndPass(end_cmd)) {
            core_.AbortPass(native_pass::FallbackReason::ProtocolError, 1u);
            FlushOpenPass1();
#if ME1_NATIVE_PASS_P2_ACTIVE
            if (is_p2) {
                ++p2_fb_state_;
                p2_fb_state_mask_ |= (1u << 8);
            } else {
                ++fb_state_;
                fb_state_mask_ |= (1u << 8);
            }
#else
            ++fb_state_;
            fb_state_mask_ |= (1u << 8);
#endif
            return false;
        }

        backend_->SetPass1TargetContext(target_key);
        const auto status = core_.ExecutePass(*backend_);
        if (status != native_pass::PassCommitStatus::ExecutedNative) {
            last_p1_valid_ = false;
            switch (backend_->LastRejectReason()) {
                case native_pass::VkRejectReason::UnresolvedColorAttachment:
                case native_pass::VkRejectReason::UnresolvedDepthStencil:
                case native_pass::VkRejectReason::UnresolvedPipeline:
                case native_pass::VkRejectReason::UnresolvedVertexBuffer:
                case native_pass::VkRejectReason::UnresolvedIndexBuffer:
#if ME1_NATIVE_PASS_P2_ACTIVE
                    if (is_p2) {
                        ++p2_fb_res_;
                    } else {
                        ++fb_res_;
                    }
#else
                    ++fb_res_;
#endif
                    break;
                default:
#if ME1_NATIVE_PASS_P2_ACTIVE
                    if (is_p2) {
                        ++p2_fb_state_;
                        p2_fb_state_mask_ |= (1u << 8);
                    } else {
                        ++fb_state_;
                        fb_state_mask_ |= (1u << 8);
                    }
#else
                    ++fb_state_;
                    fb_state_mask_ |= (1u << 8);
#endif
                    break;
            }
            return false;
        }
        last_p1_tc_epoch_ = tc_epoch;
        last_p1_valid_ = true;
        if (!is_indexed) {
#if ME1_NATIVE_PASS_P2_ACTIVE
            if (is_p2) {
                ++p2_nonidx_draws_;
            } else {
                ++p1_nonidx_draws_;
            }
#else
            ++p1_nonidx_draws_;
#endif
        }
        return true;
    }

private:
    static constexpr u32 kMaxCapturedVbs = 16u;

    struct CapturedBuffer {
        u64 guest_addr = 0;
        u64 vk_handle = 0;
        u64 offset = 0;
        u64 size = 0;
    };

    void EnsureAttached(const Rasterizer* rast,
                        const Instance& instance,
                        Scheduler& scheduler,
                        VideoCore::TextureCache& texture_cache,
                        VideoCore::BufferCache& buffer_cache) noexcept {
        if (owner_ == rast && resolver_ && backend_) {
            return;
        }
        FlushOpenPass1();
        owner_ = rast;
        resolver_ = std::make_unique<native_pass::NativePassVkResolver>(
            instance, texture_cache, buffer_cache);
        backend_ = std::make_unique<native_pass::NativePassVkBackend>(
            instance, scheduler, *resolver_);
    }

#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    static void BeforeDrawOcclusionHook(void* ctx) noexcept {
        auto* self = static_cast<NativePassP1ActiveDriver*>(ctx);
        if (s_occlusion) {
            s_occlusion->BeforeDraw(self->pending_dbcc_);
        }
    }
#endif

    void EmitSummaryIfNeeded(bool force) noexcept {
        if (!force && (frame_count_ == 0 || (frame_count_ % 300ULL) != 0ULL)) {
            return;
        }
        if (!lift_session_log_line) {
            return;
        }
        const auto st = backend_ ? backend_->Pass1ActiveStats() : native_pass::VkPass1ActiveStats{};
        const u64 total_fb = fb_bar_ + fb_state_ + fb_res_;
        char buf[512];
        std::snprintf(
            buf, sizeof(buf),
            "[NATIVE_PASS_P1_ACT] frame=%llu p1_passes=%llu p1_draws=%llu p1_nonidx_draws=%llu coalesced=%llu fallbacks=%llu fb_bar=%llu fb_cpsync=%llu fb_tcepoch=%llu fb_flush=%llu fb_state=%llu fb_res=%llu st_mask=0x%x",
            static_cast<unsigned long long>(frame_count_),
            static_cast<unsigned long long>(st.p1_passes_executed),
            static_cast<unsigned long long>(st.p1_draws_submitted),
            static_cast<unsigned long long>(p1_nonidx_draws_),
            static_cast<unsigned long long>(st.p1_passes_coalesced),
            static_cast<unsigned long long>(total_fb),
            static_cast<unsigned long long>(fb_bar_),
            static_cast<unsigned long long>(fb_cpsync_),
            static_cast<unsigned long long>(fb_tcepoch_),
            static_cast<unsigned long long>(fb_flush_),
            static_cast<unsigned long long>(fb_state_),
            static_cast<unsigned long long>(fb_res_),
            static_cast<unsigned int>(fb_state_mask_));
        lift_session_log_line(buf);
#if ME1_NATIVE_PASS_P2_ACTIVE
        const auto st2 = backend_ ? backend_->Pass2ActiveStats() : native_pass::VkPass2ActiveStats{};
        const u64 p2_total_fb = p2_fb_bar_ + p2_fb_state_ + p2_fb_res_;
        std::snprintf(
            buf, sizeof(buf),
            "[NATIVE_PASS_P2_ACT] frame=%llu p2_passes=%llu p2_draws=%llu p2_nonidx=%llu coalesced=%llu fallbacks=%llu fb_cpsync=%llu fb_tcepoch=%llu fb_flush=%llu fb_state=%llu fb_res=%llu st_mask=0x%x",
            static_cast<unsigned long long>(frame_count_),
            static_cast<unsigned long long>(st2.p2_passes_executed),
            static_cast<unsigned long long>(st2.p2_draws_submitted),
            static_cast<unsigned long long>(p2_nonidx_draws_),
            static_cast<unsigned long long>(st2.p2_passes_coalesced),
            static_cast<unsigned long long>(p2_total_fb),
            static_cast<unsigned long long>(p2_fb_cpsync_),
            static_cast<unsigned long long>(p2_fb_tcepoch_),
            static_cast<unsigned long long>(p2_fb_flush_),
            static_cast<unsigned long long>(p2_fb_state_),
            static_cast<unsigned long long>(p2_fb_res_),
            static_cast<unsigned int>(p2_fb_state_mask_));
        lift_session_log_line(buf);
#endif
        const u64 win_fast = st.fast_draws - last_emit_fast_draws_;
        const u64 win_full = st.full_draws - last_emit_full_draws_;
        const u64 win_skip_pipe = st.skip_pipe - last_emit_skip_pipe_;
        const u64 win_skip_vb = st.skip_vb - last_emit_skip_vb_;
        const u64 win_skip_ib = st.skip_ib - last_emit_skip_ib_;
        last_emit_fast_draws_ = st.fast_draws;
        last_emit_full_draws_ = st.full_draws;
        last_emit_skip_pipe_ = st.skip_pipe;
        last_emit_skip_vb_ = st.skip_vb;
        last_emit_skip_ib_ = st.skip_ib;
        std::snprintf(
            buf, sizeof(buf),
            "[NATIVE_PASS_P1_CP] frame=%llu fast_draws=%llu full_draws=%llu skip_pipe=%llu skip_vb=%llu skip_ib=%llu prep_us=%llu bindres_us=%llu dyn_us=%llu native_us=%llu",
            static_cast<unsigned long long>(frame_count_),
            static_cast<unsigned long long>(win_fast),
            static_cast<unsigned long long>(win_full),
            static_cast<unsigned long long>(win_skip_pipe),
            static_cast<unsigned long long>(win_skip_vb),
            static_cast<unsigned long long>(win_skip_ib),
            static_cast<unsigned long long>(T8::CpProf::TicksToNs(win_prep_ticks_) / 1000ULL),
            static_cast<unsigned long long>(T8::CpProf::TicksToNs(win_bindres_ticks_) / 1000ULL),
            static_cast<unsigned long long>(T8::CpProf::TicksToNs(win_dyn_ticks_) / 1000ULL),
            static_cast<unsigned long long>(T8::CpProf::TicksToNs(win_native_ticks_) / 1000ULL));
        lift_session_log_line(buf);
        win_prep_ticks_ = 0;
        win_bindres_ticks_ = 0;
        win_dyn_ticks_ = 0;
        win_native_ticks_ = 0;
    }

    const Rasterizer* owner_ = nullptr;
    native_pass::NativePassCore core_;
    std::unique_ptr<native_pass::NativePassVkResolver> resolver_;
    std::unique_ptr<native_pass::NativePassVkBackend> backend_;
    std::array<CapturedBuffer, kMaxCapturedVbs> captured_vbs_{};
    u32 captured_vb_count_ = 0;
    CapturedBuffer captured_ib_{};
    bool captured_ib_valid_ = false;
    u64 next_pass_id_ = 0;
    u64 frame_count_ = 0;
    u64 p1_nonidx_draws_ = 0;
    u64 fb_bar_ = 0;
    u64 fb_cpsync_ = 0;
    u64 fb_tcepoch_ = 0;
    u64 fb_flush_ = 0;
    u64 fb_state_ = 0;
    u64 fb_res_ = 0;
    u32 fb_state_mask_ = 0;
#if ME1_NATIVE_PASS_P2_ACTIVE
    u64 p2_nonidx_draws_ = 0;
    u64 p2_fb_bar_ = 0;
    u64 p2_fb_cpsync_ = 0;
    u64 p2_fb_tcepoch_ = 0;
    u64 p2_fb_flush_ = 0;
    u64 p2_fb_state_ = 0;
    u64 p2_fb_res_ = 0;
    u32 p2_fb_state_mask_ = 0;
#endif
    u64 last_p1_tc_epoch_ = 0;
    bool last_p1_valid_ = false;
    u32 pending_dbcc_ = 0;
    u64 last_emit_fast_draws_ = 0;
    u64 last_emit_full_draws_ = 0;
    u64 last_emit_skip_pipe_ = 0;
    u64 last_emit_skip_vb_ = 0;
    u64 last_emit_skip_ib_ = 0;
    u64 win_prep_ticks_ = 0;
    u64 win_bindres_ticks_ = 0;
    u64 win_dyn_ticks_ = 0;
    u64 win_native_ticks_ = 0;
};

NativePassP1ActiveDriver g_native_pass_p1_active;

}  // namespace
#endif  // ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED

#if ME1_NATIVE_PASS_DCB_TOKEN && NATIVE_PASS_CORE_ENABLED
#ifndef ME1_NATIVE_PASS_TOKEN_EXEC_P1
#define ME1_NATIVE_PASS_TOKEN_EXEC_P1 0
#endif
extern "C" {
__attribute__((weak)) void me1_native_pass_token_on_cp_ping(void);
__attribute__((weak)) void me1_native_pass_token_on_cp_exec(void);
__attribute__((weak)) void me1_native_pass_token_on_cp_exec_fb(void);
__attribute__((weak)) void me1_native_pass_token_on_cp_exec_fb_reason(uint32_t reason);
__attribute__((weak)) void me1_native_pass_token_on_cp_fb_draw(uint32_t count);
__attribute__((weak)) void me1_native_pass_token_on_cp_bad(void);
__attribute__((weak)) int me1_native_pass_token_fetch_p2_slice(
    uint32_t slice_id,
    NativePassP2SliceDescC* out_desc);
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
__attribute__((weak)) int me1_native_pass_token_fetch_exec_slice(
    uint32_t slice_id,
    NativePassP2SliceDescC* out_desc,
    uint32_t* out_has_color,
    uint64_t* out_rt0_id);
__attribute__((weak)) void me1_native_pass_token_on_cp_p1_exec(void);
__attribute__((weak)) void me1_native_pass_token_on_cp_p1_exec_fb(uint32_t reason);
#endif
}

namespace {

class NativePassDcbTokenConsumer {
public:
    static constexpr u32 kMaxExecDraws = 128u;
    using PrepareP2Callback = std::function<bool(native_pass::NativePassVkResolver&,
                                                 const NativePassP2SliceDescC&,
                                                 NativePassP2SliceDescC&,
                                                 NativePassP2DrawC*,
                                                 u32,
                                                 u32&)>;
    using PostExecP2Callback = std::function<void()>;
    using FallbackDrawCallback = std::function<u32(const NativePassP2SliceDescC&)>;
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
    struct ExecP1PreparedSlice {
        u64 pass_id = 0u;
        std::array<u64, native_pass::kMaxColorTargets> rt_ids{};
        u32 rt_count = 0u;
        u64 ds_id = 0u;
        u32 width = 0u;
        u32 height = 0u;
        u32 clear_mask = 0u;
        u32 draw_count = 0u;
    };
    using PrepareP1Callback = std::function<bool(native_pass::NativePassVkResolver&,
                                                 const NativePassP2SliceDescC&,
                                                 u64,
                                                 ExecP1PreparedSlice&,
                                                 NativePassP2DrawC*,
                                                 u32,
                                                 u32&)>;
#endif

    NativePassDcbTokenConsumer()
        : core_(native_pass::HostListMode::Active, 64u * 1024u) {}

    void Attach(const Rasterizer* rast,
                const Instance& instance,
                Scheduler& scheduler,
                VideoCore::TextureCache& texture_cache,
                VideoCore::BufferCache& buffer_cache,
                PrepareP2Callback prepare_cb = {},
                PostExecP2Callback post_cb = {},
                FallbackDrawCallback fallback_draw_cb = {}
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
                , PrepareP1Callback prepare_p1_cb = {}
#endif
                ) noexcept {
        owner_ = rast;
        instance_ = &instance;
        scheduler_ = &scheduler;
        texture_cache_ = &texture_cache;
        buffer_cache_ = &buffer_cache;
        prepare_p2_cb_ = std::move(prepare_cb);
        post_exec_p2_cb_ = std::move(post_cb);
        fallback_draw_cb_ = std::move(fallback_draw_cb);
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
        prepare_p1_cb_ = std::move(prepare_p1_cb);
#endif
        backend_.reset();
        resolver_.reset();
    }

    void Detach(const Rasterizer* rast) noexcept {
        if (owner_ != rast) {
            return;
        }
        core_.ClearRegisteredSlices();
        backend_.reset();
        resolver_.reset();
        prepare_p2_cb_ = {};
        post_exec_p2_cb_ = {};
        fallback_draw_cb_ = {};
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
        prepare_p1_cb_ = {};
#endif
        owner_ = nullptr;
        instance_ = nullptr;
        scheduler_ = nullptr;
        texture_cache_ = nullptr;
        buffer_cache_ = nullptr;
    }

    void OnToken(const Rasterizer* rast, u32 slice_id, u32 flags) noexcept {
        if ((flags & native_pass::kTokenFlagPing) != 0u &&
            (flags & native_pass::kTokenFlagExec) == 0u) {
            core_.DispatchDcbToken(slice_id, flags, nullptr);
            if (me1_native_pass_token_on_cp_ping) {
                me1_native_pass_token_on_cp_ping();
            }
            return;
        }

        if ((flags & native_pass::kTokenFlagExec) != 0u) {
            native_pass::INativePassBackend* backend_ptr = nullptr;
            if (rast != nullptr && rast == owner_ && instance_ != nullptr &&
                scheduler_ != nullptr && texture_cache_ != nullptr &&
                buffer_cache_ != nullptr) {
                if (!resolver_) {
                    resolver_ = std::make_unique<native_pass::NativePassVkResolver>(
                        *instance_, *texture_cache_, *buffer_cache_);
                }
                if (!backend_) {
                    backend_ = std::make_unique<native_pass::NativePassVkBackend>(
                        *instance_, *scheduler_, *resolver_);
                }
                backend_ptr = backend_.get();
            }

            bool registered_transient = false;
            bool prepare_ok = true;
            NativePassP2SliceDescC desc{};
            bool fetched = false;
            u32 p2_fb_reason = 0u;
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
            bool is_p1 = false;
            u32 p1_fb_reason = 0u;
#endif
            if (core_.FindRegisteredSlice(slice_id) == nullptr) {
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
                u32 has_color = 0u;
                u64 rt0_id = 0u;
                if (me1_native_pass_token_fetch_exec_slice) {
                    fetched = (me1_native_pass_token_fetch_exec_slice(
                                   slice_id, &desc, &has_color, &rt0_id) != 0);
                } else if (me1_native_pass_token_fetch_p2_slice) {
                    fetched = (me1_native_pass_token_fetch_p2_slice(slice_id, &desc) != 0);
                }
                is_p1 = (fetched && has_color != 0u);
#else
                if (me1_native_pass_token_fetch_p2_slice) {
                    fetched = (me1_native_pass_token_fetch_p2_slice(slice_id, &desc) != 0);
                }
#endif
                if (fetched) {
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
                    if (is_p1) {
                        ExecP1PreparedSlice p1_spec{};
                        NativePassP2DrawC resolved_draws[kMaxExecDraws];
                        if (resolver_ && prepare_p1_cb_) {
                            prepare_ok = prepare_p1_cb_(
                                *resolver_, desc, rt0_id, p1_spec, resolved_draws,
                                kMaxExecDraws, p1_fb_reason);
                        } else {
                            prepare_ok = false;
                            p1_fb_reason = 4u;
                        }
                        if (prepare_ok) {
                            if (RecordP1Slice(slice_id, p1_spec, resolved_draws)) {
                                registered_transient = true;
                            } else {
                                prepare_ok = false;
                                p1_fb_reason = 4u;
                            }
                        }
                    } else
#endif
                    {
                        NativePassP2SliceDescC resolved_desc = desc;
                        NativePassP2DrawC resolved_draws[kMaxExecDraws];
                        if (resolver_ && prepare_p2_cb_) {
                            prepare_ok = prepare_p2_cb_(
                                *resolver_, desc, resolved_desc, resolved_draws,
                                kMaxExecDraws, p2_fb_reason);
                        } else {
                            prepare_ok = false;
                            p2_fb_reason = 4u;
                        }
                        if (prepare_ok) {
                            u32 reg_id = 0u;
                            u32 ok = 0u;
                            u32 rej = 0u;
                            if (native_pass_core_record_p2_slice(
                                    &core_, slice_id, &resolved_desc, &reg_id, &ok, &rej) != 0) {
                                registered_transient = true;
                            } else {
                                prepare_ok = false;
                                p2_fb_reason = 4u;
                            }
                        }
                    }
                }
            }

            // Atomic Pass #1/#2 execution directly in NativePassVkBackend
            // (reusing coalesced Scheduler rendering, bypassing Rasterizer::Draw PM4).
            // On any rejection after PM4 suppression, execute a real Rasterizer::Draw
            // fallback so zero geometry is ever dropped.
            const auto st = (prepare_ok && backend_ptr != nullptr)
                ? core_.DispatchDcbToken(slice_id, flags, backend_ptr)
                : native_pass::DcbTokenStatus::BackendRejected;
            if (registered_transient) {
                core_.UnregisterSlice(slice_id);
                if (core_.Arena().UsedBytes() >= (core_.Arena().CapacityBytes() / 2u)) {
                    core_.SwapFrameBuffers();
                }
            }

            if (st == native_pass::DcbTokenStatus::Executed) {
                if (post_exec_p2_cb_) {
                    post_exec_p2_cb_();
                }
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
                if (is_p1) {
                    if (me1_native_pass_token_on_cp_p1_exec) {
                        me1_native_pass_token_on_cp_p1_exec();
                    } else if (me1_native_pass_token_on_cp_exec) {
                        me1_native_pass_token_on_cp_exec();
                    }
                } else
#endif
                if (me1_native_pass_token_on_cp_exec) {
                    me1_native_pass_token_on_cp_exec();
                } else if (me1_native_pass_token_on_cp_ping) {
                    me1_native_pass_token_on_cp_ping();
                }
            } else {
                if (fetched && fallback_draw_cb_) {
                    const u32 rescued = fallback_draw_cb_(desc);
                    if (rescued > 0u && me1_native_pass_token_on_cp_fb_draw) {
                        me1_native_pass_token_on_cp_fb_draw(rescued);
                    }
                }
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
                if (is_p1) {
                    if (p1_fb_reason == 0u) {
                        p1_fb_reason = 4u;
                    }
                    if (me1_native_pass_token_on_cp_p1_exec_fb) {
                        me1_native_pass_token_on_cp_p1_exec_fb(p1_fb_reason);
                    } else if (me1_native_pass_token_on_cp_exec_fb) {
                        me1_native_pass_token_on_cp_exec_fb();
                    }
                } else
#endif
                {
                    if (p2_fb_reason == 0u) {
                        p2_fb_reason = 4u;
                    }
                    if (me1_native_pass_token_on_cp_exec_fb_reason) {
                        me1_native_pass_token_on_cp_exec_fb_reason(p2_fb_reason);
                    } else if (me1_native_pass_token_on_cp_exec_fb) {
                        me1_native_pass_token_on_cp_exec_fb();
                    } else if (me1_native_pass_token_on_cp_bad) {
                        me1_native_pass_token_on_cp_bad();
                    }
                }
            }
            return;
        }

        core_.DispatchDcbToken(slice_id, flags, nullptr);
        if (me1_native_pass_token_on_cp_bad) {
            me1_native_pass_token_on_cp_bad();
        }
    }

private:
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
    bool RecordP1Slice(u32 slice_id,
                       const ExecP1PreparedSlice& p1,
                       const NativePassP2DrawC* draws) noexcept {
        if (slice_id == 0u || p1.rt_count == 0u || p1.rt_count > native_pass::kMaxColorTargets ||
            p1.width == 0u || p1.height == 0u || p1.draw_count == 0u || !draws) {
            return false;
        }
        native_pass::BeginPassCmd bp{};
        bp.pass_id = p1.pass_id;
        bp.rt_ids = p1.rt_ids;
        bp.rt_count = p1.rt_count;
        bp.ds_id = p1.ds_id;
        bp.render_area = native_pass::Rect2D{0, 0, p1.width, p1.height};
        bp.clear_mask = p1.clear_mask;
        if (!core_.BeginPass(bp)) {
            return false;
        }
        native_pass::SetViewportCmd vp{};
        vp.viewport = native_pass::Viewport{
            0.0f, 0.0f, static_cast<float>(p1.width), static_cast<float>(p1.height), 0.0f, 1.0f};
        native_pass::SetScissorCmd sc{};
        sc.scissor = native_pass::Rect2D{0, 0, p1.width, p1.height};
        if (!core_.SetViewport(vp) || !core_.SetScissor(sc)) {
            core_.AbortPass(native_pass::FallbackReason::ArenaOverflow, 0u);
            return false;
        }
        for (u32 i = 0u; i < p1.draw_count; ++i) {
            const NativePassP2DrawC& d = draws[i];
            if (d.pipeline_id == 0u || d.index_count == 0u || d.instance_count == 0u ||
                d.ib_id == 0u || (d.index_type != 1u && d.index_type != 2u)) {
                core_.AbortPass(native_pass::FallbackReason::ProtocolError, i);
                return false;
            }
            native_pass::SetPipelineCmd pcmd{};
            pcmd.pipeline_id = d.pipeline_id;
            pcmd.topology = 3u;
            pcmd.state_flags = 0u;
            if (!core_.SetPipeline(pcmd)) {
                return false;
            }
            native_pass::SetBuffersCmd bcmd{};
            if (d.vb0_id != 0u) {
                bcmd.vertex_buffer_count = 1u;
                bcmd.vertex_buffers[0].buffer_id = d.vb0_id;
                bcmd.vertex_buffers[0].offset = d.vb0_offset;
                bcmd.vertex_buffers[0].stride = d.vb0_stride;
            } else {
                bcmd.vertex_buffer_count = 0u;
            }
            bcmd.index_buffer.buffer_id = d.ib_id;
            bcmd.index_buffer.offset = d.ib_offset;
            bcmd.index_buffer.type = (d.index_type == 1u)
                ? native_pass::IndexType::UInt16
                : native_pass::IndexType::UInt32;
            if (!core_.SetBuffers(bcmd)) {
                return false;
            }
            native_pass::DrawIndexedCmd dcmd{};
            dcmd.index_count = d.index_count;
            dcmd.instance_count = d.instance_count;
            dcmd.first_index = d.first_index;
            dcmd.vertex_offset = d.vertex_offset;
            dcmd.first_instance = d.first_instance;
            dcmd.reserved = 0u;
            if (!core_.DrawIndexed(dcmd)) {
                return false;
            }
        }
        native_pass::EndPassCmd ep{};
        ep.pass_id = p1.pass_id;
        if (!core_.EndPass(ep)) {
            return false;
        }
        if (!core_.RegisterSlice(slice_id, core_.LastPassSlice())) {
            core_.AbortPass(native_pass::FallbackReason::ArenaOverflow, slice_id);
            return false;
        }
        return true;
    }
#endif

    const Rasterizer* owner_ = nullptr;
    const Instance* instance_ = nullptr;
    Scheduler* scheduler_ = nullptr;
    VideoCore::TextureCache* texture_cache_ = nullptr;
    VideoCore::BufferCache* buffer_cache_ = nullptr;
    PrepareP2Callback prepare_p2_cb_;
    PostExecP2Callback post_exec_p2_cb_;
    FallbackDrawCallback fallback_draw_cb_;
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
    PrepareP1Callback prepare_p1_cb_;
#endif
    native_pass::NativePassCore core_;
    std::unique_ptr<native_pass::NativePassVkResolver> resolver_;
    std::unique_ptr<native_pass::NativePassVkBackend> backend_;
};

NativePassDcbTokenConsumer g_native_pass_dcb_token;

}  // namespace

extern "C" void me1_native_pass_on_dcb_token(void* rasterizer_ptr,
                                             uint32_t slice_id,
                                             uint32_t flags) {
    g_native_pass_dcb_token.OnToken(
        static_cast<const Rasterizer*>(rasterizer_ptr), slice_id, flags);
}
#endif  // ME1_NATIVE_PASS_DCB_TOKEN && NATIVE_PASS_CORE_ENABLED

#if (ME1_NATIVE_PASS_SHADOW || ME1_NATIVE_PASS_P1_ACTIVE) && NATIVE_PASS_CORE_ENABLED
extern "C" void me1_native_pass_on_vb_bound(const uint64_t* guest_addrs,
                                            const uint64_t* vk_handles,
                                            const uint64_t* offsets,
                                            const uint64_t* sizes,
                                            uint32_t count) noexcept {
#if ME1_NATIVE_PASS_SHADOW
    g_native_pass_shadow.CaptureVertexBuffers(guest_addrs, vk_handles, offsets, sizes, count);
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE
    g_native_pass_p1_active.CaptureVertexBuffers(guest_addrs, vk_handles, offsets, sizes, count);
#endif
}

extern "C" void me1_native_pass_on_ib_bound(uint64_t guest_addr,
                                            uint64_t vk_handle,
                                            uint64_t offset,
                                            uint64_t size) noexcept {
#if ME1_NATIVE_PASS_SHADOW
    g_native_pass_shadow.CaptureIndexBuffer(guest_addr, vk_handle, offset, size);
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE
    g_native_pass_p1_active.CaptureIndexBuffer(guest_addr, vk_handle, offset, size);
#endif
}
#endif  // (ME1_NATIVE_PASS_SHADOW || ME1_NATIVE_PASS_P1_ACTIVE) && NATIVE_PASS_CORE_ENABLED

#ifdef ME1_CP_B2_BINDRES_SHADOW
static Shader::PushData MakeUserData(const AmdGpu::Regs& regs);

namespace {
struct B2BindresShadowKey {
    const GraphicsPipeline* pipeline{nullptr};
    u64 rt_gen{0};
    u64 rp_gen{0};
    u64 tc_epoch{0};
    u64 bc_epoch{0};
    u64 ud_hash{0};
    u64 push_hash{0};
};

inline void ShadowHashMix64(u64& h, u64 v) noexcept {
    v ^= v >> 33;
    v *= 0xff51afd7ed558ccdULL;
    v ^= v >> 33;
    v *= 0xc4ceb9fe1a85ec53ULL;
    v ^= v >> 33;
    h ^= v;
    h *= 0x9e3779b97f4a7c15ULL;
}

inline void ShadowHashBytes(u64& h, const void* data, size_t size) noexcept {
    const auto* p = static_cast<const uint8_t*>(data);
    while (size >= 8) {
        u64 v{};
        std::memcpy(&v, p, 8);
        ShadowHashMix64(h, v);
        p += 8;
        size -= 8;
    }
    if (size > 0) {
        u64 tail{};
        std::memcpy(&tail, p, size);
        ShadowHashMix64(h, tail);
    }
}

struct B2BindresShadowState {
    bool valid{false};
    B2BindresShadowKey prev_key{};

    std::vector<vk::WriteDescriptorSet> prev_writes;
    std::vector<vk::DescriptorBufferInfo> prev_buf_infos;
    std::vector<vk::DescriptorImageInfo> prev_img_infos;
    std::vector<uint8_t> prev_write_kinds;
    Shader::PushData prev_push_data{};

    u64 draws{0};
    u64 pred_hit{0};
    u64 true_hit{0};
    u64 false_match{0};
    u64 fm_writes{0};
    u64 fm_push{0};
    u64 fm_barriers{0};

    u64 m_pipe{0};
    u64 m_rp{0};
    u64 m_rt{0};
    u64 m_tc{0};
    u64 m_bc{0};
    u64 m_ud{0};
    u64 m_push{0};
    u64 m_excl{0};
    u64 m_submit{0};

    u64 check_ticks{0};
    u64 resolve_ticks{0};
    u64 emit_ticks{0};
    u64 true_resolve_ticks{0};
    u64 true_emit_ticks{0};

    u64 pipe_draws{0};
    u64 pipe_same_ptr{0};
    const GraphicsPipeline* prev_pipe_ptr{nullptr};

    bool emitted{false};

    void Invalidate() noexcept {
        valid = false;
    }

    void RecordPipePtr(const GraphicsPipeline* pipeline) noexcept {
        ++pipe_draws;
        if (pipeline == prev_pipe_ptr) {
            ++pipe_same_ptr;
        }
        prev_pipe_ptr = pipeline;
    }

    void PrepareCheck(const GraphicsPipeline* pipeline, u64 rt_gen, u64 rp_gen, u64 tc_epoch,
                      u64 bc_epoch, const AmdGpu::Regs& regs, bool& out_eligible,
                      bool& out_pred_hit, B2BindresShadowKey& out_key) noexcept {
        const u64 t0 = T8::CpProf::ReadTicks();
        ++draws;
        if ((draws % 200000ULL) == 0) {
            EmitSnapshot("win");
        }

        bool eligible = !pipeline->IsCompute();
        u64 ud_hash = 0x9e3779b97f4a7c15ULL;
        if (eligible) {
            const auto& stages = pipeline->GetStages();
            for (size_t s = 0; s < stages.size(); ++s) {
                const auto* st = stages[s];
                if (!st) {
                    continue;
                }
                if (st->uses_dma) {
                    eligible = false;
                    break;
                }
                for (const auto& b : st->buffers) {
                    if (b.is_written) {
                        eligible = false;
                        break;
                    }
                }
                if (!eligible) {
                    break;
                }
                for (const auto& img : st->images) {
                    if (img.is_written) {
                        eligible = false;
                        break;
                    }
                }
                if (!eligible) {
                    break;
                }
                ShadowHashMix64(ud_hash, static_cast<u64>(s));
                ShadowHashMix64(ud_hash, static_cast<u64>(st->user_data.size()));
                if (!st->user_data.empty()) {
                    ShadowHashBytes(ud_hash, st->user_data.data(), st->user_data.size_bytes());
                }
            }
        }

        u64 push_hash = 0x517cc1b727220a95ULL;
        if (eligible) {
            const Shader::PushData cur_push = MakeUserData(regs);
            ShadowHashBytes(push_hash, &cur_push, sizeof(cur_push));
        }

        out_eligible = eligible;
        out_key = B2BindresShadowKey{pipeline, rt_gen, rp_gen, tc_epoch, bc_epoch, ud_hash, push_hash};

        if (!eligible) {
            ++m_excl;
            valid = false;
            out_pred_hit = false;
            check_ticks += T8::CpProf::ReadTicks() - t0;
            return;
        }

        if (!valid) {
            ++m_submit;
            out_pred_hit = false;
            check_ticks += T8::CpProf::ReadTicks() - t0;
            return;
        }

        if (out_key.pipeline != prev_key.pipeline) {
            ++m_pipe;
            out_pred_hit = false;
        } else if (out_key.rp_gen != prev_key.rp_gen) {
            ++m_rp;
            out_pred_hit = false;
        } else if (out_key.rt_gen != prev_key.rt_gen) {
            ++m_rt;
            out_pred_hit = false;
        } else if (out_key.tc_epoch != prev_key.tc_epoch) {
            ++m_tc;
            out_pred_hit = false;
        } else if (out_key.bc_epoch != prev_key.bc_epoch) {
            ++m_bc;
            out_pred_hit = false;
        } else if (out_key.ud_hash != prev_key.ud_hash) {
            ++m_ud;
            out_pred_hit = false;
        } else if (out_key.push_hash != prev_key.push_hash) {
            ++m_push;
            out_pred_hit = false;
        } else {
            ++pred_hit;
            out_pred_hit = true;
        }
        check_ticks += T8::CpProf::ReadTicks() - t0;
    }

    bool CompareWrites(const Pipeline::DescriptorWrites& set_writes) const noexcept {
        if (set_writes.size() != prev_writes.size()) {
            return false;
        }
        size_t buf_idx = 0;
        size_t img_idx = 0;
        for (size_t i = 0; i < set_writes.size(); ++i) {
            const auto& w = set_writes[i];
            const auto& pw = prev_writes[i];
            if (w.descriptorType != pw.descriptorType || w.dstBinding != pw.dstBinding ||
                w.dstArrayElement != pw.dstArrayElement ||
                w.descriptorCount != pw.descriptorCount) {
                return false;
            }
            const uint8_t kind = prev_write_kinds[i];
            if (w.pBufferInfo != nullptr) {
                if (kind != 0) {
                    return false;
                }
                for (u32 k = 0; k < w.descriptorCount; ++k) {
                    const auto& b = w.pBufferInfo[k];
                    const auto& pb = prev_buf_infos[buf_idx++];
                    if (b.buffer != pb.buffer || b.offset != pb.offset || b.range != pb.range) {
                        return false;
                    }
                }
            } else if (w.pImageInfo != nullptr) {
                if (kind != 1) {
                    return false;
                }
                for (u32 k = 0; k < w.descriptorCount; ++k) {
                    const auto& im = w.pImageInfo[k];
                    const auto& pim = prev_img_infos[img_idx++];
                    if (im.sampler != pim.sampler || im.imageView != pim.imageView ||
                        im.imageLayout != pim.imageLayout) {
                        return false;
                    }
                }
            } else if (kind != 2) {
                return false;
            }
        }
        return true;
    }

    void SaveSnapshot(const B2BindresShadowKey& key, const Pipeline::DescriptorWrites& set_writes,
                      const Shader::PushData& push_data) {
        prev_key = key;
        prev_push_data = push_data;
        prev_writes.assign(set_writes.begin(), set_writes.end());
        prev_buf_infos.clear();
        prev_img_infos.clear();
        prev_write_kinds.resize(set_writes.size());
        for (size_t i = 0; i < set_writes.size(); ++i) {
            const auto& w = set_writes[i];
            if (w.pBufferInfo != nullptr) {
                prev_write_kinds[i] = 0;
                for (u32 k = 0; k < w.descriptorCount; ++k) {
                    prev_buf_infos.push_back(w.pBufferInfo[k]);
                }
            } else if (w.pImageInfo != nullptr) {
                prev_write_kinds[i] = 1;
                for (u32 k = 0; k < w.descriptorCount; ++k) {
                    prev_img_infos.push_back(w.pImageInfo[k]);
                }
            } else {
                prev_write_kinds[i] = 2;
            }
        }
        valid = true;
    }

    bool AfterResolve(bool eligible, bool pred_hit_now, const B2BindresShadowKey& key,
                      const Pipeline::DescriptorWrites& set_writes,
                      const Shader::PushData& push_data, bool barriers_empty,
                      u64 res_dt) {
        resolve_ticks += res_dt;
        bool is_true_hit = false;
        if (pred_hit_now) {
            const bool writes_eq = CompareWrites(set_writes);
            const bool push_eq = (std::memcmp(&push_data, &prev_push_data, sizeof(push_data)) == 0);
            if (writes_eq && push_eq && barriers_empty) {
                is_true_hit = true;
                ++true_hit;
                true_resolve_ticks += res_dt;
            } else {
                ++false_match;
                if (!writes_eq) {
                    ++fm_writes;
                }
                if (!push_eq) {
                    ++fm_push;
                }
                if (!barriers_empty) {
                    ++fm_barriers;
                }
            }
        }
        if (eligible) {
            SaveSnapshot(key, set_writes, push_data);
        } else {
            valid = false;
        }
        return is_true_hit;
    }

    void RecordEmit(u64 em_dt, bool is_true_hit) noexcept {
        emit_ticks += em_dt;
        if (is_true_hit) {
            true_emit_ticks += em_dt;
        }
    }

    void EmitSnapshot(const char* tag) {
        if (emitted) {
            return;
        }
        const char* safe_tag = tag ? tag : "win";
        if (std::strcmp(safe_tag, "close") == 0) {
            emitted = true;
        }
        char line[768];
        const int n = std::snprintf(
            line, sizeof(line),
            "[CP_B2_BINDRES_SHADOW] tag=%s draws=%llu pred_hit=%llu true_hit=%llu false_match=%llu "
            "fm_writes=%llu fm_push=%llu fm_barriers=%llu m_pipe=%llu m_rp=%llu m_rt=%llu "
            "m_tc=%llu m_bc=%llu m_ud=%llu m_push=%llu m_excl=%llu m_submit=%llu "
            "check_ns=%llu resolve_ns=%llu emit_ns=%llu true_resolve_ns=%llu true_emit_ns=%llu "
            "pipe_draws=%llu pipe_same_ptr=%llu\n",
            safe_tag,
            (unsigned long long)draws, (unsigned long long)pred_hit,
            (unsigned long long)true_hit, (unsigned long long)false_match,
            (unsigned long long)fm_writes, (unsigned long long)fm_push,
            (unsigned long long)fm_barriers, (unsigned long long)m_pipe,
            (unsigned long long)m_rp, (unsigned long long)m_rt,
            (unsigned long long)m_tc, (unsigned long long)m_bc,
            (unsigned long long)m_ud, (unsigned long long)m_push,
            (unsigned long long)m_excl, (unsigned long long)m_submit,
            (unsigned long long)T8::CpProf::TicksToNs(check_ticks),
            (unsigned long long)T8::CpProf::TicksToNs(resolve_ticks),
            (unsigned long long)T8::CpProf::TicksToNs(emit_ticks),
            (unsigned long long)T8::CpProf::TicksToNs(true_resolve_ticks),
            (unsigned long long)T8::CpProf::TicksToNs(true_emit_ticks),
            (unsigned long long)pipe_draws, (unsigned long long)pipe_same_ptr);
        if (n > 0 && static_cast<size_t>(n) < sizeof(line)) {
            if (lift_session_append_profile) {
                (void)lift_session_append_profile(line, static_cast<unsigned long>(n), 0);
            }
            std::fprintf(stderr, "%s", line);
        }
    }
};

B2BindresShadowState g_b2_bindres_shadow;
} // namespace
#endif

#ifdef ME1_CP_DIFF_BENCH
namespace {
enum class CpAbOpKind : u8 {
    Draw,
    DrawIndirect,
    DispatchDirect,
    Flush,
    OnSubmit,
    OcclusionDump,
};

struct CpAbSetWriteRef {
    u8 kind; // 0 = buffer, 1 = image, 2 = none
    u32 idx;
};

struct CpAbPendingVb {
    bool valid = false;
    bool dyn_input = false;
    std::vector<vk::Buffer> buffers;
    std::vector<vk::DeviceSize> offsets;
    std::vector<vk::DeviceSize> sizes;
    std::vector<vk::DeviceSize> strides;
};

struct CpAbPendingIb {
    bool valid = false;
    vk::Buffer buffer{};
    vk::DeviceSize offset{};
    vk::IndexType index_type{};
};

struct CpAbBufBind {
    VideoCore::BufferId id;
    u64 offset;
};

struct CpAbImgBind {
    VideoCore::ImageId id;
    vk::ImageView vk_view;
};

struct CpAbOp {
    CpAbOpKind kind{};
    u64 op_hash{};

    const GraphicsPipeline* graphics_pipeline{};
    const ComputePipeline* compute_pipeline{};
    GraphicsPipelineKey graphics_key{};
    u64 cs_pgm_hash{};
    vk::Pipeline vk_pipeline{};

    RenderState render_state{};
    DynamicState dynamic_state{};
    Shader::PushData push_data{};

    std::vector<vk::DescriptorImageInfo> image_infos;
    std::vector<vk::DescriptorBufferInfo> buffer_infos;
    Pipeline::DescriptorWrites set_writes;
    std::vector<CpAbSetWriteRef> set_write_refs;
    Pipeline::BufferBarriers buffer_barriers;
    std::vector<CpAbBufBind> buffer_bindings;
    std::vector<CpAbImgBind> image_bindings;

    bool has_vb = false;
    bool vb_dyn_input = false;
    std::vector<vk::Buffer> vb_buffers;
    std::vector<vk::DeviceSize> vb_offsets;
    std::vector<vk::DeviceSize> vb_sizes;
    std::vector<vk::DeviceSize> vb_strides;

    bool has_ib = false;
    vk::Buffer ib_buffer{};
    vk::DeviceSize ib_offset{};
    vk::IndexType ib_index_type{};

    u32 db_count_control = 0;

    // Draw / DrawIndirect params
    bool is_indexed = false;
    u32 num_indices = 0;
    u32 num_instances = 0;
    s32 vertex_offset = 0;
    u32 instance_offset = 0;
    vk::Buffer indirect_arg_buffer{};
    u32 indirect_arg_base = 0;
    vk::Buffer indirect_count_buffer{};
    u32 indirect_count_base = 0;
    u32 indirect_max_count = 0;
    u32 indirect_stride = 0;

    // DispatchDirect params
    u32 dim_x = 0;
    u32 dim_y = 0;
    u32 dim_z = 0;

    // OcclusionDump params
    VAddr occl_address = 0;
    u32 occl_num_dbs = 0;
    u32 occl_stride = 0;

    VideoCore::ImageId cb0_image_id{};
    u32 cb0_mip = 0;
    u32 cb0_slice = 0;
    u32 cb0_samples = 1;
};

inline void CpAbHashMix(u64& h, const void* data, size_t len) noexcept {
    const auto* p = static_cast<const u8*>(data);
    for (size_t i = 0; i < len; ++i) {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
}

template <typename T>
inline void CpAbHashVal(u64& h, const T& v) noexcept {
    CpAbHashMix(h, &v, sizeof(T));
}

inline void CpAbHashWriteSetWrites(u64& h, const Pipeline::DescriptorWrites& sw) noexcept {
    const u32 sw_cnt = static_cast<u32>(sw.size());
    CpAbHashVal(h, sw_cnt);
    for (size_t i = 0; i < sw_cnt; ++i) {
        const auto& w = sw[i];
        CpAbHashVal(h, w.dstBinding);
        CpAbHashVal(h, w.dstArrayElement);
        CpAbHashVal(h, w.descriptorCount);
        CpAbHashVal(h, w.descriptorType);
        u8 kind = 2;
        if (w.pBufferInfo != nullptr) {
            kind = 0;
        } else if (w.pImageInfo != nullptr) {
            kind = 1;
        }
        CpAbHashVal(h, kind);
        if (kind == 0) {
            CpAbHashVal(h, *w.pBufferInfo);
        } else if (kind == 1) {
            CpAbHashVal(h, *w.pImageInfo);
        }
    }
}

inline void CpAbHashDynamicState(u64& h, const DynamicState& ds) noexcept {
    const u32 vp_cnt = static_cast<u32>(ds.viewports.size());
    CpAbHashVal(h, vp_cnt);
    if (vp_cnt) CpAbHashMix(h, ds.viewports.data(), vp_cnt * sizeof(vk::Viewport));
    const u32 sc_cnt = static_cast<u32>(ds.scissors.size());
    CpAbHashVal(h, sc_cnt);
    if (sc_cnt) CpAbHashMix(h, ds.scissors.data(), sc_cnt * sizeof(vk::Rect2D));
    CpAbHashVal(h, ds.depth_test_enabled);
    CpAbHashVal(h, ds.depth_write_enabled);
    CpAbHashVal(h, ds.depth_compare_op);
    CpAbHashVal(h, ds.cull_mode);
    CpAbHashVal(h, ds.front_face);
    CpAbHashVal(h, ds.color_write_masks);
}

u64 CpAbComputeEmittedHashOcclusion(VAddr occl_address, u32 occl_num_dbs,
                                    u32 occl_stride) noexcept {
    u64 h = 14695981039346656037ULL;
    const auto kind = CpAbOpKind::OcclusionDump;
    CpAbHashVal(h, kind);
    const u64 pipe_raw = 0;
    CpAbHashVal(h, pipe_raw);
    CpAbHashVal(h, occl_address);
    CpAbHashVal(h, occl_num_dbs);
    CpAbHashVal(h, occl_stride);
    return h;
}

u64 CpAbComputeEmittedHashDispatch(vk::Pipeline vk_pipeline, u64 cs_pgm_hash, u32 dim_x, u32 dim_y,
                                   u32 dim_z, const Shader::PushData& push_data,
                                   const Pipeline::BufferBarriers& buffer_barriers,
                                   const Pipeline::DescriptorWrites& sw) noexcept {
    u64 h = 14695981039346656037ULL;
    const auto kind = CpAbOpKind::DispatchDirect;
    CpAbHashVal(h, kind);
    const u64 pipe_raw = std::bit_cast<u64>(VkPipeline(vk_pipeline));
    CpAbHashVal(h, pipe_raw);
    CpAbHashVal(h, cs_pgm_hash);
    CpAbHashVal(h, dim_x);
    CpAbHashVal(h, dim_y);
    CpAbHashVal(h, dim_z);
    CpAbHashVal(h, push_data);
    const u32 bb_cnt = static_cast<u32>(buffer_barriers.size());
    CpAbHashVal(h, bb_cnt);
    if (bb_cnt) CpAbHashMix(h, buffer_barriers.data(), bb_cnt * sizeof(vk::BufferMemoryBarrier2));
    CpAbHashWriteSetWrites(h, sw);
    const bool has_vb = false;
    const bool has_ib = false;
    CpAbHashVal(h, has_vb);
    CpAbHashVal(h, has_ib);
    return h;
}

u64 CpAbComputeEmittedHashDraw(
    CpAbOpKind kind, vk::Pipeline vk_pipeline, const GraphicsPipelineKey& graphics_key,
    const RenderState& render_state, u32 db_count_control, bool is_indexed, u32 num_indices,
    u32 num_instances, s32 vertex_offset, u32 instance_offset, vk::Buffer indirect_arg_buffer,
    u32 indirect_arg_base, vk::Buffer indirect_count_buffer, u32 indirect_count_base,
    u32 indirect_max_count, u32 indirect_stride, const DynamicState& ds,
    const Shader::PushData& push_data, const Pipeline::BufferBarriers& buffer_barriers,
    const Pipeline::DescriptorWrites& sw, bool has_vb, const std::vector<vk::Buffer>& vb_buffers,
    const std::vector<vk::DeviceSize>& vb_offsets, const std::vector<vk::DeviceSize>& vb_sizes,
    const std::vector<vk::DeviceSize>& vb_strides, bool has_ib, vk::Buffer ib_buffer,
    vk::DeviceSize ib_offset, vk::IndexType ib_index_type) noexcept {
    u64 h = 14695981039346656037ULL;
    CpAbHashVal(h, kind);
    const u64 pipe_raw = std::bit_cast<u64>(VkPipeline(vk_pipeline));
    CpAbHashVal(h, pipe_raw);
    CpAbHashVal(h, graphics_key);
    CpAbHashVal(h, render_state);
    CpAbHashVal(h, db_count_control);
    CpAbHashVal(h, is_indexed);
    CpAbHashVal(h, num_indices);
    CpAbHashVal(h, num_instances);
    CpAbHashVal(h, vertex_offset);
    CpAbHashVal(h, instance_offset);
    if (kind == CpAbOpKind::DrawIndirect) {
        const u64 arg_b = std::bit_cast<u64>(VkBuffer(indirect_arg_buffer));
        const u64 cnt_b = std::bit_cast<u64>(VkBuffer(indirect_count_buffer));
        CpAbHashVal(h, arg_b);
        CpAbHashVal(h, indirect_arg_base);
        CpAbHashVal(h, cnt_b);
        CpAbHashVal(h, indirect_count_base);
        CpAbHashVal(h, indirect_max_count);
        CpAbHashVal(h, indirect_stride);
    }
    CpAbHashDynamicState(h, ds);
    CpAbHashVal(h, push_data);
    const u32 bb_cnt = static_cast<u32>(buffer_barriers.size());
    CpAbHashVal(h, bb_cnt);
    if (bb_cnt) CpAbHashMix(h, buffer_barriers.data(), bb_cnt * sizeof(vk::BufferMemoryBarrier2));
    CpAbHashWriteSetWrites(h, sw);
    CpAbHashVal(h, has_vb);
    if (has_vb) {
        const u32 n = static_cast<u32>(vb_buffers.size());
        CpAbHashVal(h, n);
        if (n) {
            CpAbHashMix(h, vb_buffers.data(), n * sizeof(vk::Buffer));
            CpAbHashMix(h, vb_offsets.data(), n * sizeof(vk::DeviceSize));
            CpAbHashMix(h, vb_sizes.data(), n * sizeof(vk::DeviceSize));
            CpAbHashMix(h, vb_strides.data(), n * sizeof(vk::DeviceSize));
        }
    }
    CpAbHashVal(h, has_ib);
    if (has_ib) {
        CpAbHashVal(h, ib_buffer);
        CpAbHashVal(h, ib_offset);
        CpAbHashVal(h, ib_index_type);
    }
    return h;
}

u64 CpAbComputeOpHash(const CpAbOp& op) noexcept {
    u64 h = 14695981039346656037ULL;
    CpAbHashVal(h, op.kind);
    const u64 pipe_raw = std::bit_cast<u64>(VkPipeline(op.vk_pipeline));
    CpAbHashVal(h, pipe_raw);
    if (op.kind == CpAbOpKind::OcclusionDump) {
        CpAbHashVal(h, op.occl_address);
        CpAbHashVal(h, op.occl_num_dbs);
        CpAbHashVal(h, op.occl_stride);
        return h;
    }
    if (op.kind == CpAbOpKind::DispatchDirect) {
        CpAbHashVal(h, op.cs_pgm_hash);
        CpAbHashVal(h, op.dim_x);
        CpAbHashVal(h, op.dim_y);
        CpAbHashVal(h, op.dim_z);
    } else {
        CpAbHashVal(h, op.graphics_key);
        CpAbHashVal(h, op.render_state);
        CpAbHashVal(h, op.db_count_control);
        CpAbHashVal(h, op.is_indexed);
        CpAbHashVal(h, op.num_indices);
        CpAbHashVal(h, op.num_instances);
        CpAbHashVal(h, op.vertex_offset);
        CpAbHashVal(h, op.instance_offset);
        if (op.kind == CpAbOpKind::DrawIndirect) {
            const u64 arg_b = std::bit_cast<u64>(VkBuffer(op.indirect_arg_buffer));
            const u64 cnt_b = std::bit_cast<u64>(VkBuffer(op.indirect_count_buffer));
            CpAbHashVal(h, arg_b);
            CpAbHashVal(h, op.indirect_arg_base);
            CpAbHashVal(h, cnt_b);
            CpAbHashVal(h, op.indirect_count_base);
            CpAbHashVal(h, op.indirect_max_count);
            CpAbHashVal(h, op.indirect_stride);
        }
        // DynamicState core fields
        const auto& ds = op.dynamic_state;
        const u32 vp_cnt = static_cast<u32>(ds.viewports.size());
        CpAbHashVal(h, vp_cnt);
        if (vp_cnt) CpAbHashMix(h, ds.viewports.data(), vp_cnt * sizeof(vk::Viewport));
        const u32 sc_cnt = static_cast<u32>(ds.scissors.size());
        CpAbHashVal(h, sc_cnt);
        if (sc_cnt) CpAbHashMix(h, ds.scissors.data(), sc_cnt * sizeof(vk::Rect2D));
        CpAbHashVal(h, ds.depth_test_enabled);
        CpAbHashVal(h, ds.depth_write_enabled);
        CpAbHashVal(h, ds.depth_compare_op);
        CpAbHashVal(h, ds.cull_mode);
        CpAbHashVal(h, ds.front_face);
        CpAbHashVal(h, ds.color_write_masks);
    }
    CpAbHashVal(h, op.push_data);
    const u32 bb_cnt = static_cast<u32>(op.buffer_barriers.size());
    CpAbHashVal(h, bb_cnt);
    if (bb_cnt) CpAbHashMix(h, op.buffer_barriers.data(), bb_cnt * sizeof(vk::BufferMemoryBarrier2));
    const u32 sw_cnt = static_cast<u32>(op.set_writes.size());
    CpAbHashVal(h, sw_cnt);
    for (size_t i = 0; i < sw_cnt; ++i) {
        const auto& w = op.set_writes[i];
        CpAbHashVal(h, w.dstBinding);
        CpAbHashVal(h, w.dstArrayElement);
        CpAbHashVal(h, w.descriptorCount);
        CpAbHashVal(h, w.descriptorType);
        const auto& ref = op.set_write_refs[i];
        CpAbHashVal(h, ref.kind);
        if (ref.kind == 0 && ref.idx < op.buffer_infos.size()) {
            CpAbHashVal(h, op.buffer_infos[ref.idx]);
        } else if (ref.kind == 1 && ref.idx < op.image_infos.size()) {
            CpAbHashVal(h, op.image_infos[ref.idx]);
        }
    }
    CpAbHashVal(h, op.has_vb);
    if (op.has_vb) {
        const u32 n = static_cast<u32>(op.vb_buffers.size());
        CpAbHashVal(h, n);
        if (n) {
            CpAbHashMix(h, op.vb_buffers.data(), n * sizeof(vk::Buffer));
            CpAbHashMix(h, op.vb_offsets.data(), n * sizeof(vk::DeviceSize));
            CpAbHashMix(h, op.vb_sizes.data(), n * sizeof(vk::DeviceSize));
            CpAbHashMix(h, op.vb_strides.data(), n * sizeof(vk::DeviceSize));
        }
    }
    CpAbHashVal(h, op.has_ib);
    if (op.has_ib) {
        CpAbHashVal(h, op.ib_buffer);
        CpAbHashVal(h, op.ib_offset);
        CpAbHashVal(h, op.ib_index_type);
    }
    return h;
}

void CpAbApplyDynamicState(DynamicState& dst, const DynamicState& src) {
    dst.SetViewports(src.viewports);
    dst.SetScissors(src.scissors);
    dst.SetDepthTestEnabled(src.depth_test_enabled);
    dst.SetDepthWriteEnabled(src.depth_write_enabled);
    dst.SetDepthCompareOp(src.depth_compare_op);
    dst.SetDepthBoundsTestEnabled(src.depth_bounds_test_enabled);
    dst.SetDepthBounds(src.depth_bounds_min, src.depth_bounds_max);
    dst.SetDepthBiasEnabled(src.depth_bias_enabled);
    dst.SetDepthBias(src.depth_bias_constant, src.depth_bias_clamp, src.depth_bias_slope);
    dst.SetStencilTestEnabled(src.stencil_test_enabled);
    dst.SetStencilOps(src.stencil_front_ops, src.stencil_back_ops);
    dst.SetStencilReferences(src.stencil_front_reference, src.stencil_back_reference);
    dst.SetStencilWriteMasks(src.stencil_front_write_mask, src.stencil_back_write_mask);
    dst.SetStencilCompareMasks(src.stencil_front_compare_mask, src.stencil_back_compare_mask);
    dst.SetPrimitiveRestartEnabled(src.primitive_restart_enable);
    dst.SetCullMode(src.cull_mode);
    dst.SetFrontFace(src.front_face);
    dst.SetBlendConstants(src.blend_constants);
    dst.SetRasterizerDiscardEnabled(src.rasterizer_discard_enable);
    dst.SetColorWriteMasks(src.color_write_masks);
    dst.SetLineWidth(src.line_width);
    dst.SetAttachmentFeedbackLoopEnabled(src.feedback_loop_enabled);
}

Rasterizer* g_cp_ab_rasterizer = nullptr;
bool g_cp_ab_capture_b = false;
bool g_cp_ab_record_a_hashes = false;
std::atomic<uint64_t> g_cp_ab_unmap_gen{0};
std::atomic<uint64_t> g_cp_ab_rs_miss{0};
CpAbPendingVb g_cp_ab_pending_vb{};
CpAbPendingIb g_cp_ab_pending_ib{};
std::vector<CpAbOp> g_cp_ab_ops_b;
std::vector<u64> g_cp_ab_a_hashes;
std::vector<u64> g_cp_ab_b_hashes;
uint32_t g_cp_ab_neg_omitted_draws = 0;
uint32_t g_cp_ab_neg_omitted_disp = 0;

struct CpAbRastRefs {
    const Instance* instance = nullptr;
    Scheduler* scheduler = nullptr;
    AmdGpu::Liverpool* liverpool = nullptr;
    VideoCore::TextureCache* texture_cache = nullptr;
    VideoCore::DirtyScanner* dirty_scanner = nullptr;
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    std::unique_ptr<OcclusionCounter>* s_occlusion = nullptr;
#endif
};
CpAbRastRefs g_cp_ab_refs{};

struct CpAbRtTarget {
    VideoCore::ImageId image_id{};
    u32 mip = 0;
    u32 slice = 0;
    u32 samples = 1;
};
CpAbRtTarget g_cp_ab_last_cb0{};
CpAbRtTarget g_cp_ab_rt_target{};

inline bool CpAbIsEligible1xRtOp(const CpAbOp& op) noexcept {
    return (op.kind == CpAbOpKind::Draw || op.kind == CpAbOpKind::DrawIndirect) &&
           op.render_state.num_color_attachments > 0 &&
           !op.dynamic_state.rasterizer_discard_enable &&
           (op.kind == CpAbOpKind::DrawIndirect ||
            (op.num_indices >= 3 && op.num_instances > 0)) &&
           static_cast<bool>(op.cb0_image_id) &&
           op.cb0_samples == 1;
}

void CpAbCaptureSetWrites(CpAbOp& op, const Pipeline::DescriptorWrites& sw) {
    op.set_writes.reserve(sw.size());
    op.set_write_refs.reserve(sw.size());
    for (const auto& w : sw) {
        op.set_writes.push_back(w);
        CpAbSetWriteRef ref{2, 0};
        if (w.pBufferInfo != nullptr) {
            ref.kind = 0;
            ref.idx = static_cast<u32>(op.buffer_infos.size());
            op.buffer_infos.push_back(*w.pBufferInfo);
        } else if (w.pImageInfo != nullptr) {
            ref.kind = 1;
            ref.idx = static_cast<u32>(op.image_infos.size());
            op.image_infos.push_back(*w.pImageInfo);
        }
        op.set_write_refs.push_back(ref);
    }
}

void CpAbRecordCapturedOp(CpAbOp&& op) {
    op.op_hash = CpAbComputeOpHash(op);
    if (g_cp_ab_record_a_hashes) {
        g_cp_ab_a_hashes.push_back(op.op_hash);
    }
    if (g_cp_ab_capture_b) {
        g_cp_ab_ops_b.push_back(std::move(op));
    }
}

void CpAbBindPipelineResources(const Pipeline* pipeline, const CpAbOp& op,
                               Pipeline::DescriptorWrites& scratch_sw) {
    scratch_sw = op.set_writes;
    for (size_t i = 0; i < scratch_sw.size(); ++i) {
        const auto& ref = op.set_write_refs[i];
        if (ref.kind == 0) {
            scratch_sw[i].pBufferInfo = &op.buffer_infos[ref.idx];
            scratch_sw[i].pImageInfo = nullptr;
        } else if (ref.kind == 1) {
            scratch_sw[i].pImageInfo = &op.image_infos[ref.idx];
            scratch_sw[i].pBufferInfo = nullptr;
        } else {
            scratch_sw[i].pBufferInfo = nullptr;
            scratch_sw[i].pImageInfo = nullptr;
        }
    }
    pipeline->BindResources(scratch_sw, op.buffer_barriers, op.push_data);
}
} // namespace

extern "C" void me1_cp_ab_on_vb_bind(const VkBuffer* bufs, const VkDeviceSize* offsets,
                                       const VkDeviceSize* sizes, const VkDeviceSize* strides,
                                       size_t count, int is_dyn_vtx_input) {
    if (!(g_cp_ab_capture_b || g_cp_ab_record_a_hashes)) {
        return;
    }
    g_cp_ab_pending_vb.valid = true;
    g_cp_ab_pending_vb.dyn_input = (is_dyn_vtx_input != 0);
    g_cp_ab_pending_vb.buffers.resize(count);
    g_cp_ab_pending_vb.offsets.resize(count);
    g_cp_ab_pending_vb.sizes.resize(count);
    g_cp_ab_pending_vb.strides.resize(count);
    for (size_t i = 0; i < count; ++i) {
        g_cp_ab_pending_vb.buffers[i] = vk::Buffer(bufs[i]);
        g_cp_ab_pending_vb.offsets[i] = offsets[i];
        g_cp_ab_pending_vb.sizes[i] = sizes[i];
        g_cp_ab_pending_vb.strides[i] = strides[i];
    }
}

extern "C" void me1_cp_ab_on_ib_bind(VkBuffer buf, VkDeviceSize offset, int index_type) {
    if (!(g_cp_ab_capture_b || g_cp_ab_record_a_hashes)) {
        return;
    }
    g_cp_ab_pending_ib.valid = true;
    g_cp_ab_pending_ib.buffer = vk::Buffer(buf);
    g_cp_ab_pending_ib.offset = offset;
    g_cp_ab_pending_ib.index_type = static_cast<vk::IndexType>(index_type);
}

extern "C" void me1_cp_ab_set_capture_b(int enable) {
    g_cp_ab_pending_vb.valid = false;
    g_cp_ab_pending_ib.valid = false;
    if (enable) {
        g_cp_ab_ops_b.clear();
        g_cp_ab_capture_b = true;
    } else {
        g_cp_ab_capture_b = false;
        for (size_t i = g_cp_ab_ops_b.size(); i > 0; --i) {
            const auto& cand = g_cp_ab_ops_b[i - 1];
            if (CpAbIsEligible1xRtOp(cand)) {
                g_cp_ab_rt_target = {cand.cb0_image_id, cand.cb0_mip, cand.cb0_slice, cand.cb0_samples};
                break;
            }
        }
    }
}

extern "C" void me1_cp_ab_set_record_a_hashes(int enable) {
    g_cp_ab_pending_vb.valid = false;
    g_cp_ab_pending_ib.valid = false;
    if (enable) {
        g_cp_ab_a_hashes.clear();
        g_cp_ab_record_a_hashes = true;
    } else {
        g_cp_ab_record_a_hashes = false;
    }
}

extern "C" void me1_cp_ab_replay_b_ex(int record_hashes, int neg_mode) {
    if (!g_cp_ab_rasterizer || !g_cp_ab_refs.scheduler || !g_cp_ab_refs.instance) {
        return;
    }
    auto& sched = *g_cp_ab_refs.scheduler;
    const auto& inst = *g_cp_ab_refs.instance;
    if (record_hashes) {
        g_cp_ab_b_hashes.clear();
        g_cp_ab_b_hashes.reserve(g_cp_ab_ops_b.size());
    }
    g_cp_ab_neg_omitted_draws = 0;
    g_cp_ab_neg_omitted_disp = 0;
    constexpr size_t kNpos = static_cast<size_t>(-1);
    const size_t third_start = (g_cp_ab_ops_b.size() * 2) / 3;
    vk::ImageView omit_target_view{};
    bool has_omit_target = false;
    size_t omit_max_idx = kNpos;
    u32 omit_max_indices = 0;
    size_t omit_fallback_idx = kNpos;
    size_t omit_last_disp_idx = kNpos;
    if (neg_mode == 2 || neg_mode == 3) {
        for (size_t i = g_cp_ab_ops_b.size(); i > 0; --i) {
            const auto& cand = g_cp_ab_ops_b[i - 1];
            if (CpAbIsEligible1xRtOp(cand)) {
                omit_target_view = cand.render_state.color_attachments[0].image_view;
                has_omit_target = true;
                break;
            }
        }
        if (!has_omit_target) {
            for (size_t i = g_cp_ab_ops_b.size(); i > 0; --i) {
                const auto& cand = g_cp_ab_ops_b[i - 1];
                if ((cand.kind == CpAbOpKind::Draw || cand.kind == CpAbOpKind::DrawIndirect) &&
                    cand.render_state.num_color_attachments > 0 &&
                    !cand.dynamic_state.rasterizer_discard_enable &&
                    (cand.kind == CpAbOpKind::DrawIndirect ||
                     (cand.num_indices >= 3 && cand.num_instances > 0))) {
                    omit_target_view = cand.render_state.color_attachments[0].image_view;
                    has_omit_target = true;
                    break;
                }
            }
        }
        for (size_t i = third_start; i < g_cp_ab_ops_b.size(); ++i) {
            const auto& cand = g_cp_ab_ops_b[i];
            if (cand.kind == CpAbOpKind::Draw &&
                cand.render_state.num_color_attachments > 0 &&
                !cand.dynamic_state.rasterizer_discard_enable &&
                cand.num_instances > 0 && cand.num_indices >= omit_max_indices) {
                omit_max_indices = cand.num_indices;
                omit_max_idx = i;
            }
        }
        if (!has_omit_target && omit_max_idx == kNpos) {
            for (size_t i = g_cp_ab_ops_b.size(); i > 0; --i) {
                const auto& cand = g_cp_ab_ops_b[i - 1];
                if (cand.kind == CpAbOpKind::Draw || cand.kind == CpAbOpKind::DrawIndirect) {
                    omit_fallback_idx = i - 1;
                    break;
                }
            }
        }
        if (neg_mode == 3) {
            for (size_t i = g_cp_ab_ops_b.size(); i > third_start; --i) {
                if (g_cp_ab_ops_b[i - 1].kind == CpAbOpKind::DispatchDirect) {
                    omit_last_disp_idx = i - 1;
                    break;
                }
            }
            if (omit_last_disp_idx == kNpos) {
                for (size_t i = third_start; i > 0; --i) {
                    if (g_cp_ab_ops_b[i - 1].kind == CpAbOpKind::DispatchDirect) {
                        omit_last_disp_idx = i - 1;
                        break;
                    }
                }
            }
        }
    }
    bool mutated = false;
    Pipeline::DescriptorWrites scratch_sw;
    std::vector<vk::ImageView> opened_views;
    opened_views.reserve(16);
    bool in_rp = false;
    RenderState last_rp_state{};
    const auto same_rp_ignoring_clear = [](const RenderState& a, const RenderState& b) -> bool {
        if (a.width != b.width || a.height != b.height || a.num_layers != b.num_layers ||
            a.num_color_attachments != b.num_color_attachments) {
            return false;
        }
        if (std::memcmp(&a.depth_stencil_attachment, &b.depth_stencil_attachment,
                        sizeof(RenderAttachment)) != 0) {
            return false;
        }
        for (u32 i = 0; i < a.num_color_attachments; ++i) {
            const auto& ca = a.color_attachments[i];
            const auto& cb = b.color_attachments[i];
            if (ca.image_view != cb.image_view || ca.image_layout != cb.image_layout ||
                ca.clear_value != cb.clear_value) {
                return false;
            }
        }
        return true;
    };
    for (size_t op_idx = 0; op_idx < g_cp_ab_ops_b.size(); ++op_idx) {
        const auto& op = g_cp_ab_ops_b[op_idx];
        if (neg_mode == 2 || neg_mode == 3) {
            const bool is_draw =
                (op.kind == CpAbOpKind::Draw || op.kind == CpAbOpKind::DrawIndirect);
            const bool match_target = has_omit_target && is_draw && op_idx >= third_start &&
                op.render_state.num_color_attachments > 0 &&
                !op.dynamic_state.rasterizer_discard_enable &&
                op.render_state.color_attachments[0].image_view == omit_target_view;
            if (is_draw && (match_target || op_idx == omit_max_idx || op_idx == omit_fallback_idx)) {
                ++g_cp_ab_neg_omitted_draws;
                continue;
            }
            if (neg_mode == 3 && op.kind == CpAbOpKind::DispatchDirect &&
                op_idx == omit_last_disp_idx) {
                ++g_cp_ab_neg_omitted_disp;
                continue;
            }
        }
        switch (op.kind) {
        case CpAbOpKind::Flush: {
            SubmitInfo info{};
            sched.Flush(info);
            in_rp = false;
            break;
        }
        case CpAbOpKind::OnSubmit: {
            g_cp_ab_rasterizer->OnSubmit();
            break;
        }
        case CpAbOpKind::OcclusionDump: {
            const VAddr emit_addr = op.occl_address;
            const u32 emit_num_dbs = op.occl_num_dbs;
            const u32 emit_stride = op.occl_stride;
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
            if (g_cp_ab_refs.s_occlusion && *g_cp_ab_refs.s_occlusion) {
                (*g_cp_ab_refs.s_occlusion)->Dump(emit_addr, emit_num_dbs, emit_stride);
            }
#endif
            if (record_hashes) {
                g_cp_ab_b_hashes.push_back(
                    CpAbComputeEmittedHashOcclusion(emit_addr, emit_num_dbs, emit_stride));
            }
            break;
        }
        case CpAbOpKind::DispatchDirect: {
            sched.EndRendering();
            in_rp = false;
            scratch_sw.clear();
            u64 emit_cs_pgm_hash = 0;
            if (op.compute_pipeline) {
                emit_cs_pgm_hash =
                    op.compute_pipeline->GetStage(Shader::LogicalStage::Compute).pgm_hash;
                CpAbBindPipelineResources(op.compute_pipeline, op, scratch_sw);
            }
            const auto cmdbuf = sched.CommandBuffer();
            const vk::Pipeline emit_pipe = op.vk_pipeline;
            Pipeline::InvalidateDescriptorSetCache();
            cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, emit_pipe);
            u32 emit_dim_x = op.dim_x;
            const u32 emit_dim_y = op.dim_y;
            const u32 emit_dim_z = op.dim_z;
            if (neg_mode == 1 && !mutated) {
                emit_dim_x += 1;
                mutated = true;
            }
            cmdbuf.dispatch(emit_dim_x, emit_dim_y, emit_dim_z);
            if (record_hashes) {
                g_cp_ab_b_hashes.push_back(CpAbComputeEmittedHashDispatch(
                    emit_pipe, emit_cs_pgm_hash, emit_dim_x, emit_dim_y, emit_dim_z,
                    op.push_data, op.buffer_barriers, scratch_sw));
            }
            break;
        }
        case CpAbOpKind::Draw:
        case CpAbOpKind::DrawIndirect: {
            const auto pre_cmdbuf = sched.CommandBuffer();
            const bool emit_has_vb = op.has_vb;
            if (emit_has_vb && !op.vb_buffers.empty()) {
                if (op.vb_dyn_input) {
                    pre_cmdbuf.bindVertexBuffers(0, op.vb_buffers.size(), op.vb_buffers.data(),
                                                 op.vb_offsets.data());
                } else {
                    pre_cmdbuf.bindVertexBuffers2(0, op.vb_buffers.size(), op.vb_buffers.data(),
                                                  op.vb_offsets.data(), op.vb_sizes.data(),
                                                  op.vb_strides.data());
                }
            }
            const bool emit_has_ib = op.has_ib;
            const vk::Buffer emit_ib_buf = op.ib_buffer;
            const vk::DeviceSize emit_ib_off = op.ib_offset;
            const vk::IndexType emit_ib_type = op.ib_index_type;
            if (emit_has_ib) {
                pre_cmdbuf.bindIndexBuffer(emit_ib_buf, emit_ib_off, emit_ib_type);
            }
            scratch_sw.clear();
            GraphicsPipelineKey emit_gfx_key{};
            if (op.graphics_pipeline) {
                emit_gfx_key = op.graphics_pipeline->GetGraphicsKey();
                CpAbBindPipelineResources(op.graphics_pipeline, op, scratch_sw);
            }
            auto& dyn = sched.GetDynamicState();
            CpAbApplyDynamicState(dyn, op.dynamic_state);
            dyn.Commit(inst, sched.CommandBuffer());
            if (in_rp && same_rp_ignoring_clear(op.render_state, last_rp_state)) {
                sched.BeginRendering(last_rp_state);
            } else {
                RenderState emit_rs = op.render_state;
                for (u32 ci = 0; ci < emit_rs.num_color_attachments; ++ci) {
                    auto& cb = emit_rs.color_attachments[ci];
                    if (!cb.image_view) {
                        continue;
                    }
                    bool seen = false;
                    for (const auto& v : opened_views) {
                        if (v == cb.image_view) {
                            seen = true;
                            break;
                        }
                    }
                    if (seen) {
                        cb.is_clear = 0;
                    } else {
                        opened_views.push_back(cb.image_view);
                    }
                }
                sched.BeginRendering(emit_rs);
                last_rp_state = emit_rs;
                in_rp = true;
            }
            const auto cmdbuf = sched.CommandBuffer();
            const vk::Pipeline emit_pipe = op.vk_pipeline;
            sched.BindGraphicsPipeline(emit_pipe);
            const u32 emit_db_count_control = op.db_count_control;
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
            if (g_cp_ab_refs.s_occlusion && *g_cp_ab_refs.s_occlusion) {
                (*g_cp_ab_refs.s_occlusion)->BeforeDraw(emit_db_count_control);
            }
#endif
            u32 emit_num_indices = op.num_indices;
            const u32 emit_num_instances = op.num_instances;
            const s32 emit_vertex_offset = op.vertex_offset;
            const u32 emit_instance_offset = op.instance_offset;
            const vk::Buffer emit_arg_buf = op.indirect_arg_buffer;
            const u32 emit_arg_base = op.indirect_arg_base;
            const vk::Buffer emit_cnt_buf = op.indirect_count_buffer;
            const u32 emit_cnt_base = op.indirect_count_base;
            u32 emit_max_count = op.indirect_max_count;
            const u32 emit_stride = op.indirect_stride;
            if (op.kind == CpAbOpKind::Draw) {
                if (neg_mode == 1 && !mutated) {
                    emit_num_indices = (emit_num_indices > 1) ? (emit_num_indices - 1)
                                                              : (emit_num_indices + 1);
                    mutated = true;
                }
                if (op.is_indexed) {
                    cmdbuf.drawIndexed(emit_num_indices, emit_num_instances, 0, emit_vertex_offset,
                                       emit_instance_offset);
                } else {
                    cmdbuf.draw(emit_num_indices, emit_num_instances,
                                static_cast<u32>(emit_vertex_offset), emit_instance_offset);
                }
            } else {
                if (neg_mode == 1 && !mutated) {
                    emit_max_count += 1;
                    mutated = true;
                }
                if (op.is_indexed) {
                    if (emit_cnt_buf) {
                        cmdbuf.drawIndexedIndirectCount(emit_arg_buf, emit_arg_base, emit_cnt_buf,
                                                        emit_cnt_base, emit_max_count, emit_stride);
                    } else {
                        cmdbuf.drawIndexedIndirect(emit_arg_buf, emit_arg_base, emit_max_count,
                                                   emit_stride);
                    }
                } else {
                    if (emit_cnt_buf) {
                        cmdbuf.drawIndirectCount(emit_arg_buf, emit_arg_base, emit_cnt_buf,
                                                 emit_cnt_base, emit_max_count, emit_stride);
                    } else {
                        cmdbuf.drawIndirect(emit_arg_buf, emit_arg_base, emit_max_count,
                                            emit_stride);
                    }
                }
            }
            if (record_hashes) {
                g_cp_ab_b_hashes.push_back(CpAbComputeEmittedHashDraw(
                    op.kind, emit_pipe, emit_gfx_key, op.render_state, emit_db_count_control,
                    op.is_indexed, emit_num_indices, emit_num_instances, emit_vertex_offset,
                    emit_instance_offset, emit_arg_buf, emit_arg_base, emit_cnt_buf, emit_cnt_base,
                    emit_max_count, emit_stride, dyn, op.push_data, op.buffer_barriers, scratch_sw,
                    emit_has_vb, op.vb_buffers, op.vb_offsets, op.vb_sizes, op.vb_strides,
                    emit_has_ib, emit_ib_buf, emit_ib_off, emit_ib_type));
            }
            break;
        }
        }
    }
}

extern "C" void me1_cp_ab_replay_b(int record_hashes) {
    me1_cp_ab_replay_b_ex(record_hashes, 0);
}

extern "C" uint32_t me1_cp_ab_get_draw_count(void) {
    uint32_t n = 0;
    for (const auto& op : g_cp_ab_ops_b) {
        if (op.kind == CpAbOpKind::Draw || op.kind == CpAbOpKind::DrawIndirect ||
            op.kind == CpAbOpKind::DispatchDirect) {
            ++n;
        }
    }
    return n;
}

extern "C" void me1_cp_ab_get_neg_omitted(uint32_t* draws, uint32_t* disp) {
    if (draws) {
        *draws = g_cp_ab_neg_omitted_draws;
    }
    if (disp) {
        *disp = g_cp_ab_neg_omitted_disp;
    }
}

extern "C" int me1_cp_ab_get_rt_target(uint32_t* image_id, uint32_t* mip, uint32_t* slice) {
    if (!g_cp_ab_rt_target.image_id) {
        return 0;
    }
    if (image_id) {
        *image_id = g_cp_ab_rt_target.image_id.index;
    }
    if (mip) {
        *mip = g_cp_ab_rt_target.mip;
    }
    if (slice) {
        *slice = g_cp_ab_rt_target.slice;
    }
    return 1;
}

extern "C" int me1_cp_ab_compare_hashes(void) {
    if (g_cp_ab_a_hashes.empty() || g_cp_ab_a_hashes.size() != g_cp_ab_b_hashes.size()) {
        return 0;
    }
    return std::equal(g_cp_ab_a_hashes.begin(), g_cp_ab_a_hashes.end(),
                      g_cp_ab_b_hashes.begin())
               ? 1
               : 0;
}

extern "C" void me1_cp_ab_get_inval_counters(uint64_t* unmap_gen, uint64_t* rs_miss,
                                             uint64_t* tc_epoch, uint64_t* rp_gen) {
    if (unmap_gen) {
        *unmap_gen = g_cp_ab_unmap_gen.load(std::memory_order_relaxed);
    }
    if (rs_miss) {
        *rs_miss = g_cp_ab_rs_miss.load(std::memory_order_relaxed);
    }
    if (tc_epoch) {
        *tc_epoch = g_cp_ab_refs.texture_cache ? g_cp_ab_refs.texture_cache->GetEpoch() : 0;
    }
    if (rp_gen) {
        *rp_gen = g_cp_ab_refs.scheduler ? g_cp_ab_refs.scheduler->GetRenderPassGen() : 0;
    }
}

extern "C" void me1_cp_ab_run_dirty_scanner_tick(void) {
    if (g_cp_ab_refs.dirty_scanner) {
        (void)g_cp_ab_refs.dirty_scanner->TakeFlipCounters();
        g_cp_ab_refs.dirty_scanner->AdvanceFrame();
    }
}
#endif

bool DetectUniformStencilFill(const Shader::Info& info, const AmdGpu::ComputeProgram& cs_program,
                              VAddr& out_addr, u64& out_size, u8& out_byte);

static Shader::PushData MakeUserData(const AmdGpu::Regs& regs) {
    // TODO(roamic): Add support for multiple viewports and geometry shaders when ViewportIndex
    // is encountered and implemented in the recompiler.
    Shader::PushData push_data{};
    push_data.xoffset = regs.viewport_control.xoffset_enable ? regs.viewports[0].xoffset : 0.f;
    push_data.xscale = regs.viewport_control.xscale_enable ? regs.viewports[0].xscale : 1.f;
    push_data.yoffset = regs.viewport_control.yoffset_enable ? regs.viewports[0].yoffset : 0.f;
    push_data.yscale = regs.viewport_control.yscale_enable ? regs.viewports[0].yscale : 1.f;
    return push_data;
}

#if defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS
extern "C" {
struct Ue3NativeDepthDrawC {
    uint64_t ib_guest_addr;
    uint64_t vb0_guest_addr;
    uint32_t first_index;
    uint32_t num_prims;
    uint32_t min_vtx;
    uint32_t max_vtx;
    uint32_t vb0_size;
    uint32_t vb0_stride;
    uint32_t local_to_world_u32[16];
};
struct Ue3NativeDepthBatchC {
    volatile uint32_t state;
    uint32_t seq;
    uint32_t count;
    uint32_t esi;
    uint64_t rt0_ptr;
    uint64_t ds_ptr;
    uint64_t dcb_ptr;
    uint32_t view_proj_u32[16];
    uint32_t pre_view_translation[3];
    uint32_t _pad_pvt;
    Ue3NativeDepthDrawC draws[1024];
};
__attribute__((weak)) const Ue3NativeDepthBatchC* ue3_native_depth_acquire_batch(
    uint32_t batch_id, uint32_t seq);
__attribute__((weak)) const uint32_t* ue3_native_depth_batch_pre_view_translation(
    const Ue3NativeDepthBatchC* b);
__attribute__((weak)) void ue3_native_depth_release_batch(uint32_t batch_id);
__attribute__((weak)) void ue3_native_depth_get_prod_stats(uint64_t* out_draws_fb,
                                                           uint64_t* out_skip_dcb,
                                                           uint64_t* out_recycled);
__attribute__((weak)) uint64_t ue3_native_depth_get_rej_non_list0(void);
}

static_assert(sizeof(Ue3NativeDepthDrawC) == sizeof(native_pass::Ue3StaticDepthDraw),
              "Ue3NativeDepthDrawC size mismatch");
static_assert(offsetof(Ue3NativeDepthDrawC, local_to_world_u32) ==
                  offsetof(native_pass::Ue3StaticDepthDraw, local_to_world),
              "Ue3NativeDepthDrawC local_to_world offset mismatch");

void Me1F1DynDirtyMarkAll() noexcept;

namespace {

class Ue3NativeDepthConsumer {
public:
    using EnsureDepthCallback = std::function<bool(
        VkFormat&, VkSampleCountFlagBits&, VkCompareOp&, u32&, u32&, VkViewport&, VkRect2D&)>;

    void Attach(const Rasterizer* rast,
                const Instance& instance,
                Scheduler& scheduler,
                VideoCore::BufferCache& buffer_cache,
                EnsureDepthCallback ensure_depth_cb) noexcept {
        owner_ = rast;
        instance_ = &instance;
        scheduler_ = &scheduler;
        buffer_cache_ = &buffer_cache;
        ensure_depth_cb_ = std::move(ensure_depth_cb);
        depth_pass_.reset();
    }

    void Detach(const Rasterizer* rast) noexcept {
        if (owner_ != rast) {
            return;
        }
        depth_pass_.reset();
        ensure_depth_cb_ = {};
        owner_ = nullptr;
        instance_ = nullptr;
        scheduler_ = nullptr;
        buffer_cache_ = nullptr;
    }

    void OnToken(const Rasterizer* rast, u32 batch_id, u32 seq) noexcept {
        if (!ue3_native_depth_acquire_batch || !ue3_native_depth_release_batch) {
            return;
        }
        const Ue3NativeDepthBatchC* batch = ue3_native_depth_acquire_batch(batch_id, seq);
        if (!batch) {
            ++discard_;
            return;
        }
        struct ReleaseGuard {
            u32 id;
            ~ReleaseGuard() { ue3_native_depth_release_batch(id); }
        } guard{batch_id};

        if (batch->count == 0u) {
            return;
        }
        if (batch->count > 1024u) {
            ++discard_;
            return;
        }
        if (rast == nullptr || rast != owner_ || !instance_ || !scheduler_ || !buffer_cache_ ||
            !ensure_depth_cb_) {
            draws_fallback_cp_ += batch->count;
            return;
        }

        const VkDevice vk_dev = static_cast<VkDevice>(instance_->GetDevice());
        if (vk_dev == VK_NULL_HANDLE) {
            draws_fallback_cp_ += batch->count;
            return;
        }
        if (!depth_pass_) {
            const PFN_vkGetDeviceProcAddr get_proc =
                VULKAN_HPP_DEFAULT_DISPATCHER.vkGetDeviceProcAddr;
            const native_pass::Ue3DepthVkDispatch disp =
                get_proc ? native_pass::Ue3NativeDepthPass::LoadDispatch(vk_dev, get_proc)
                         : native_pass::Ue3NativeDepthPass::DefaultDispatch();
            depth_pass_ = std::make_unique<native_pass::Ue3NativeDepthPass>(disp);
        }

        VkFormat depth_fmt = VK_FORMAT_UNDEFINED;
        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT;
        VkCompareOp cmp_op = VK_COMPARE_OP_GREATER_OR_EQUAL;
        u32 width = 0u;
        u32 height = 0u;
        VkViewport vp{};
        VkRect2D scissor{};
        if (!ensure_depth_cb_(depth_fmt, samples, cmp_op, width, height, vp, scissor) ||
            depth_fmt == VK_FORMAT_UNDEFINED || width == 0u || height == 0u) {
            draws_fallback_cp_ += batch->count;
            return;
        }

        if (!depth_pass_->EnsurePipeline(vk_dev, depth_fmt, samples, cmp_op,
                                         VK_CULL_MODE_NONE, VK_NULL_HANDLE)) {
            scheduler_->EndRendering();
            draws_fallback_cp_ += batch->count;
            return;
        }

        const VkCommandBuffer cmdbuf = static_cast<VkCommandBuffer>(scheduler_->CommandBuffer());
        if (cmdbuf == VK_NULL_HANDLE) {
            scheduler_->EndRendering();
            draws_fallback_cp_ += batch->count;
            return;
        }

        scheduler_->BindGraphicsPipeline(vk::Pipeline{depth_pass_->Pipeline()});

        auto resolve_buf = [this](std::uint64_t guest_addr, std::uint32_t min_bytes,
                                  native_pass::Ue3ResolvedBuffer& out_buf) -> bool {
            const auto [vk_buf, off] = buffer_cache_->ObtainBuffer(
                static_cast<VAddr>(guest_addr), static_cast<u32>(min_bytes), false);
            if (!vk_buf || !vk_buf->Handle()) {
                return false;
            }
            out_buf.buffer = static_cast<VkBuffer>(vk_buf->Handle());
            out_buf.offset = static_cast<VkDeviceSize>(off);
            out_buf.size = static_cast<VkDeviceSize>(min_bytes);
            return true;
        };

        const uint32_t* pvt_u32 = ue3_native_depth_batch_pre_view_translation
                                      ? ue3_native_depth_batch_pre_view_translation(batch)
                                      : batch->pre_view_translation;
        const native_pass::Ue3DepthBatchStats st = depth_pass_->RecordBatch(
            cmdbuf,
            reinterpret_cast<const native_pass::Ue3StaticDepthDraw*>(batch->draws),
            batch->count,
            reinterpret_cast<const float*>(batch->view_proj_u32),
            vp, scissor, resolve_buf,
            reinterpret_cast<const float*>(pvt_u32));

        scheduler_->EndRendering();
        scheduler_->GetDynamicState().Invalidate();
        buffer_cache_->InvalidateVertexBufferCache();
#if ME1_F1_DYN_DIRTY
        Me1F1DynDirtyMarkAll();
#endif

        if (vp_log_count_ < 16u && lift_session_log_line) {
            const bool vp_changed =
                !has_logged_vp_ ||
                vp.x != last_vp_.x || vp.y != last_vp_.y ||
                vp.width != last_vp_.width || vp.height != last_vp_.height ||
                vp.minDepth != last_vp_.minDepth || vp.maxDepth != last_vp_.maxDepth ||
                scissor.offset.x != last_scissor_.offset.x ||
                scissor.offset.y != last_scissor_.offset.y ||
                scissor.extent.width != last_scissor_.extent.width ||
                scissor.extent.height != last_scissor_.extent.height ||
                cmp_op != last_cmp_op_ || depth_fmt != last_depth_fmt_;
            if (vp_changed) {
                has_logged_vp_ = true;
                last_vp_ = vp;
                last_scissor_ = scissor;
                last_cmp_op_ = cmp_op;
                last_depth_fmt_ = depth_fmt;
                ++vp_log_count_;
                char buf[256];
                std::snprintf(
                    buf, sizeof(buf),
                    "[UE3_NATIVE_DEPTH_VP] batch=%llu x=%.1f y=%.1f w=%.1f h=%.1f "
                    "minZ=%.3f maxZ=%.3f cmp=%d fmt=%d sc=%d,%d,%u,%u",
                    static_cast<unsigned long long>(batches_ok_),
                    static_cast<double>(vp.x), static_cast<double>(vp.y),
                    static_cast<double>(vp.width), static_cast<double>(vp.height),
                    static_cast<double>(vp.minDepth), static_cast<double>(vp.maxDepth),
                    static_cast<int>(cmp_op), static_cast<int>(depth_fmt),
                    static_cast<int>(scissor.offset.x), static_cast<int>(scissor.offset.y),
                    static_cast<unsigned>(scissor.extent.width),
                    static_cast<unsigned>(scissor.extent.height));
                lift_session_log_line(buf);
            }
        }

        ++batches_ok_;
        draws_native_ += st.draws_issued;
        draws_fallback_cp_ += st.draws_skipped;
        ib_binds_ += st.ib_binds;
        vb_binds_ += st.vb_binds;
    }

    void OnSubmit() noexcept {
        if ((++submits_ % 300ULL) != 0ULL) {
            return;
        }
        if (!lift_session_log_line) {
            return;
        }
        uint64_t prod_fb = 0ULL;
        uint64_t skip_dcb = 0ULL;
        uint64_t recycled = 0ULL;
        if (ue3_native_depth_get_prod_stats) {
            ue3_native_depth_get_prod_stats(&prod_fb, &skip_dcb, &recycled);
        }
        const uint64_t rej_non_list0 =
            ue3_native_depth_get_rej_non_list0 ? ue3_native_depth_get_rej_non_list0() : 0ULL;
        char buf[256];
        std::snprintf(
            buf, sizeof(buf),
            "[UE3_NATIVE_DEPTH] batches=%llu draws_native=%llu draws_fb=%llu ib_binds=%llu vb_binds=%llu skip_dcb=%llu recycled=%llu discard=%llu rej_non_list0=%llu",
            static_cast<unsigned long long>(batches_ok_),
            static_cast<unsigned long long>(draws_native_),
            static_cast<unsigned long long>(draws_fallback_cp_ + prod_fb),
            static_cast<unsigned long long>(ib_binds_),
            static_cast<unsigned long long>(vb_binds_),
            static_cast<unsigned long long>(skip_dcb),
            static_cast<unsigned long long>(recycled),
            static_cast<unsigned long long>(discard_),
            static_cast<unsigned long long>(rej_non_list0));
        lift_session_log_line(buf);
    }

private:
    const Rasterizer* owner_ = nullptr;
    const Instance* instance_ = nullptr;
    Scheduler* scheduler_ = nullptr;
    VideoCore::BufferCache* buffer_cache_ = nullptr;
    EnsureDepthCallback ensure_depth_cb_;
    std::unique_ptr<native_pass::Ue3NativeDepthPass> depth_pass_;

    uint64_t submits_ = 0ULL;
    uint64_t batches_ok_ = 0ULL;
    uint64_t draws_native_ = 0ULL;
    uint64_t draws_fallback_cp_ = 0ULL;
    uint64_t ib_binds_ = 0ULL;
    uint64_t vb_binds_ = 0ULL;
    uint64_t discard_ = 0ULL;

    bool has_logged_vp_ = false;
    uint32_t vp_log_count_ = 0u;
    VkViewport last_vp_{};
    VkRect2D last_scissor_{};
    VkCompareOp last_cmp_op_ = VK_COMPARE_OP_MAX_ENUM;
    VkFormat last_depth_fmt_ = VK_FORMAT_UNDEFINED;
};

Ue3NativeDepthConsumer g_ue3_native_depth;

}  // namespace

extern "C" void me1_ue3_native_depth_on_dcb_token(void* rasterizer_ptr,
                                                  uint32_t batch_id,
                                                  uint32_t seq) {
    g_ue3_native_depth.OnToken(static_cast<const Rasterizer*>(rasterizer_ptr), batch_id, seq);
}
#endif  // ME1_UE3_NATIVE_DEPTH_PASS

// --- Stage 2: UE3_NATIVE_OCCL Option A ("UE3O" batch consumer) ---
extern "C" {
struct Ue3NativeOcclBoxC {
    uint32_t origin_u32[3];
    uint32_t extent_u32[3];
};
struct Ue3NativeOcclBatchC {
    volatile uint32_t state;
    uint32_t seq;
    uint32_t num_queries;
    uint32_t num_boxes;
    uint32_t max_batched_prims;
    uint32_t _pad0;
    uint64_t query_host_addrs[256];
    Ue3NativeOcclBoxC boxes[512];
};
__attribute__((weak)) const Ue3NativeOcclBatchC* ue3_native_occl_acquire_batch(
    uint32_t batch_id, uint32_t seq);
__attribute__((weak)) void ue3_native_occl_release_batch(uint32_t batch_id);
__attribute__((weak)) void ue3_native_occl_get_prod_stats(
    uint64_t* out_batches, uint64_t* out_queries, uint64_t* out_boxes, uint64_t* out_fb);
__attribute__((weak)) uint32_t ue3_native_occl_get_fb_mask(void);
__attribute__((weak)) void lift_session_log_line(const char* line);
}

namespace {

class Ue3NativeOcclConsumer {
public:
    using ExecBatchFn = std::function<bool(const Ue3NativeOcclBatchC& batch,
                                           vk::Buffer vb_handle, vk::DeviceSize vb_offset,
                                           vk::DeviceSize vb_bytes, vk::Buffer ib_handle,
                                           vk::DeviceSize ib_offset)>;

    void Attach(const Rasterizer* owner, const Instance& instance, Scheduler& scheduler,
                ExecBatchFn exec_fn) noexcept {
        owner_ = owner;
        instance_ = &instance;
        scheduler_ = &scheduler;
        exec_fn_ = std::move(exec_fn);
        vb_stream_.reset();
        static_ib_.reset();
        static_ib_offset_ = 0u;
    }

    void Detach(const Rasterizer* owner) noexcept {
        if (owner_ != owner) {
            return;
        }
        vb_stream_.reset();
        static_ib_.reset();
        static_ib_offset_ = 0u;
        owner_ = nullptr;
        instance_ = nullptr;
        scheduler_ = nullptr;
        exec_fn_ = nullptr;
    }

    static void PublishFallbackQuery(const Rasterizer* owner, u64 query_addr,
                                     u32 num_dbs, u32 stride, u64 value) noexcept {
        if (query_addr == 0u || num_dbs == 0u) {
            return;
        }
        static constexpr u64 kOcclValidMask = 0x8000000000000000ULL;
        const u32 eff_stride = stride ? stride : 16u;
        u8* ptr = reinterpret_cast<u8*>(query_addr);
        for (u32 db = 0u; db < num_dbs; ++db) {
            std::atomic_ref<u64>{
                *reinterpret_cast<u64*>(ptr + static_cast<size_t>(db) * eff_stride)}
                .store(kOcclValidMask | value, std::memory_order_release);
        }
        if (owner) {
            const_cast<Rasterizer*>(owner)->InvalidateMemory(
                static_cast<VAddr>(query_addr), static_cast<u64>(num_dbs) * eff_stride);
        }
    }

    static void PublishFallbackBatch(const Rasterizer* owner,
                                     const Ue3NativeOcclBatchC& batch) noexcept {
        const u32 q_count = batch.num_queries <= 256u ? batch.num_queries : 256u;
        for (u32 q = 0u; q < q_count; ++q) {
            const u64 q_addr = batch.query_host_addrs[q];
            if (q_addr == 0u) {
                continue;
            }
            PublishFallbackQuery(owner, q_addr, 8u, 16u, 0ULL);
            PublishFallbackQuery(owner, q_addr + 8u, 8u, 16u, 0x2FFFFFFULL);
        }
    }

    void OnToken(const Rasterizer* owner, uint32_t batch_id, uint32_t seq) noexcept {
        if (!owner_ || owner != owner_ || !instance_ || !scheduler_ || !exec_fn_ ||
            !ue3_native_occl_acquire_batch || !ue3_native_occl_release_batch) {
            ++discard_;
            return;
        }
        const Ue3NativeOcclBatchC* batch = ue3_native_occl_acquire_batch(batch_id, seq);
        if (!batch) {
            ++discard_;
            return;
        }
        struct ReleaseGuard {
            uint32_t id;
            ~ReleaseGuard() {
                ue3_native_occl_release_batch(id);
            }
        } guard{batch_id};

        if (batch->num_queries == 0u || batch->num_queries > 256u ||
            batch->num_boxes == 0u || batch->num_boxes > 512u ||
            batch->max_batched_prims == 0u || batch->max_batched_prims > 10u) {
            PublishFallbackBatch(owner_, *batch);
            ++fb_;
            return;
        }

        if (!EnsureBuffers()) {
            PublishFallbackBatch(owner_, *batch);
            ++fb_;
            return;
        }

        const u64 vb_bytes = static_cast<u64>(batch->num_boxes) * 8ULL * 3ULL * sizeof(float);
        auto [dst_u8, vb_off] = vb_stream_->Map(vb_bytes, 16u);
        if (!dst_u8) {
            PublishFallbackBatch(owner_, *batch);
            ++fb_;
            return;
        }
        float* dst = reinterpret_cast<float*>(dst_u8);
        for (u32 i = 0u; i < batch->num_boxes; ++i) {
            float ox, oy, oz, ex, ey, ez;
            std::memcpy(&ox, &batch->boxes[i].origin_u32[0], sizeof(float));
            std::memcpy(&oy, &batch->boxes[i].origin_u32[1], sizeof(float));
            std::memcpy(&oz, &batch->boxes[i].origin_u32[2], sizeof(float));
            std::memcpy(&ex, &batch->boxes[i].extent_u32[0], sizeof(float));
            std::memcpy(&ey, &batch->boxes[i].extent_u32[1], sizeof(float));
            std::memcpy(&ez, &batch->boxes[i].extent_u32[2], sizeof(float));
            const float x0 = ox - ex, x1 = ox + ex;
            const float y0 = oy - ey, y1 = oy + ey;
            const float z0 = oz - ez, z1 = oz + ez;
            // Exact corner order verified from _fn_0x12285f0 (code_302.s:42140-42425).
            float* v = dst + i * 24u;
            v[0]  = x0; v[1]  = y0; v[2]  = z0; // 0
            v[3]  = x0; v[4]  = y0; v[5]  = z1; // 1
            v[6]  = x0; v[7]  = y1; v[8]  = z0; // 2
            v[9]  = x0; v[10] = y1; v[11] = z1; // 3
            v[12] = x1; v[13] = y0; v[14] = z0; // 4
            v[15] = x1; v[16] = y0; v[17] = z1; // 5
            v[18] = x1; v[19] = y1; v[20] = z0; // 6
            v[21] = x1; v[22] = y1; v[23] = z1; // 7
        }
        vb_stream_->Commit();

        if (!exec_fn_(*batch, vb_stream_->Handle(), static_cast<vk::DeviceSize>(vb_off),
                      static_cast<vk::DeviceSize>(vb_bytes), static_ib_->Handle(),
                      static_cast<vk::DeviceSize>(static_ib_offset_))) {
            PublishFallbackBatch(owner_, *batch);
            ++fb_;
            return;
        }
        ++batches_ok_;
        queries_ok_ += batch->num_queries;
        boxes_ok_ += batch->num_boxes;
    }

    void OnSubmit() noexcept {
        if ((++submits_ % 300ULL) != 0ULL || !lift_session_log_line) {
            return;
        }
        uint64_t prod_b = 0ULL, prod_q = 0ULL, prod_box = 0ULL, prod_fb = 0ULL;
        if (ue3_native_occl_get_prod_stats) {
            ue3_native_occl_get_prod_stats(&prod_b, &prod_q, &prod_box, &prod_fb);
        }
        const uint32_t fb_mask =
            ue3_native_occl_get_fb_mask ? ue3_native_occl_get_fb_mask() : 0u;
        char buf[256];
        std::snprintf(
            buf, sizeof(buf),
            "[UE3_OCCL_NATIVE] batches=%llu queries=%llu boxes=%llu fb=%llu prod_b=%llu prod_q=%llu prod_box=%llu prod_fb=%llu fb_mask=0x%x discard=%llu",
            static_cast<unsigned long long>(batches_ok_),
            static_cast<unsigned long long>(queries_ok_),
            static_cast<unsigned long long>(boxes_ok_),
            static_cast<unsigned long long>(fb_),
            static_cast<unsigned long long>(prod_b),
            static_cast<unsigned long long>(prod_q),
            static_cast<unsigned long long>(prod_box),
            static_cast<unsigned long long>(prod_fb),
            static_cast<unsigned>(fb_mask),
            static_cast<unsigned long long>(discard_));
        lift_session_log_line(buf);
    }

private:
    bool EnsureBuffers() noexcept {
        if (!vb_stream_) {
            vb_stream_ = std::make_unique<VideoCore::StreamBuffer>(
                *instance_, *scheduler_, VideoCore::MemoryUsage::Stream, 1u * 1024u * 1024u);
        }
        if (!static_ib_) {
            // Exact 36-index cube winding verified from _fn_0x12285f0 (code_302.s:40335-40800).
            static constexpr uint16_t kUnitCubeIndices[36] = {
                0, 2, 3,  0, 3, 1,
                4, 5, 7,  4, 7, 6,
                0, 1, 5,  0, 5, 4,
                2, 6, 7,  2, 7, 3,
                0, 4, 6,  0, 6, 2,
                1, 3, 7,  1, 7, 5,
            };
            static_ib_ = std::make_unique<VideoCore::StreamBuffer>(
                *instance_, *scheduler_, VideoCore::MemoryUsage::Stream, 4096u);
            auto [ib_u8, ib_off] = static_ib_->Map(10u * 36u * sizeof(uint16_t), 16u);
            if (!ib_u8) {
                static_ib_.reset();
                return false;
            }
            uint16_t* ib = reinterpret_cast<uint16_t*>(ib_u8);
            for (uint32_t b = 0u; b < 10u; ++b) {
                const uint16_t base = static_cast<uint16_t>(b * 8u);
                for (uint32_t k = 0u; k < 36u; ++k) {
                    ib[b * 36u + k] = static_cast<uint16_t>(kUnitCubeIndices[k] + base);
                }
            }
            static_ib_->Commit();
            static_ib_offset_ = ib_off;
        }
        return static_cast<bool>(vb_stream_->Handle()) && static_cast<bool>(static_ib_->Handle());
    }

    const Rasterizer* owner_ = nullptr;
    const Instance* instance_ = nullptr;
    Scheduler* scheduler_ = nullptr;
    ExecBatchFn exec_fn_;
    std::unique_ptr<VideoCore::StreamBuffer> vb_stream_;
    std::unique_ptr<VideoCore::StreamBuffer> static_ib_;
    u64 static_ib_offset_ = 0u;

    uint64_t submits_ = 0ULL;
    uint64_t batches_ok_ = 0ULL;
    uint64_t queries_ok_ = 0ULL;
    uint64_t boxes_ok_ = 0ULL;
    uint64_t fb_ = 0ULL;
    uint64_t discard_ = 0ULL;
};

Ue3NativeOcclConsumer g_ue3_native_occl;

}  // namespace

extern "C" void me1_ue3_native_occl_on_dcb_token(void* rasterizer_ptr,
                                                 uint32_t batch_id,
                                                 uint32_t seq) {
    g_ue3_native_occl.OnToken(static_cast<const Rasterizer*>(rasterizer_ptr), batch_id, seq);
}

Rasterizer::Rasterizer(const Instance& instance_, Scheduler& scheduler_,
                       AmdGpu::Liverpool* liverpool_)
    : instance{instance_}, scheduler{scheduler_}, page_manager{this},
      buffer_cache{instance, scheduler, liverpool_, texture_cache, page_manager},
      texture_cache{instance, scheduler, liverpool_, buffer_cache, page_manager},
      liverpool{liverpool_}, memory{Core::Memory::Instance()},
      pipeline_cache{instance, scheduler, liverpool},
      submit_draw_interval{SubmitDrawConfig::Load(Common::ElfInfo::Instance().GameSerial())} {
    dirty_scanner.Bind(
        this,
        [](Rasterizer* r, VAddr a, u64 n) { return r->InvalidateMemory(a, n); },
        [](Rasterizer* r, VAddr a, u64 n) {
            return r->GetBufferCache().IsRegionGpuModified(a, n) ||
                   r->GetTextureCache().HasGpuModifiedImageInRegion(a, n);
        },
        liverpool_,
        [](const void* ctx) {
#ifdef T8_DRAW_PIPE
            if (DrawPipe::OnStageB()) {
                return true;
            }
#endif
            return static_cast<const AmdGpu::Liverpool*>(ctx)->IsOnGpuThread();
        },
        [](Rasterizer* r, VAddr a, u64 n) {
            return r->GetTextureCache().HasGpuModifiedImageInRegion(a, n);
        });
    buffer_cache.SetDirtyScanner(&dirty_scanner);
    texture_cache.SetDirtyScanner(&dirty_scanner);
    if (!EmulatorSettings.IsNullGPU()) {
        liverpool->BindRasterizer(this);
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
        s_occlusion = std::make_unique<OcclusionCounter>(instance, scheduler, 8u);
        scheduler.SetEndRenderingCallback([] {
            if (s_occlusion) {
                s_occlusion->OnEndRendering();
            }
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
            g_ue3_bp_active.MarkRenderPassDirty();
#endif
        });
        scheduler.SetSubmitCallback([](u64 tick) {
            if (s_occlusion) {
                s_occlusion->OnSubmit(tick);
            }
        });
#endif
#ifdef T8_DRAW_PIPE
        pipe_regs = liverpool->regs;
        pipe_rt_gen = liverpool->GetRenderTargetGen();
        pipe_last_cb_extent = liverpool->last_cb_extent;
        pipe_last_db_extent = liverpool->last_db_extent;
        liverpool->PipeDirty().Clear();
        draw_pipe = std::make_unique<DrawPipe>(&Rasterizer::RunDrawPacket, this);
#endif
    }
    memory->SetRasterizer(this);
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    Ue3BpActiveAttach(
        this, instance, scheduler, buffer_cache, texture_cache, pipeline_cache, liverpool, memory,
        [](Rasterizer* r, const GraphicsPipeline* p) {
            r->PrepareRenderState(p);
        },
        [](Rasterizer* r) {
            r->ResetBindings();
        },
        [](Rasterizer* r, const GraphicsPipeline* p) -> RenderState {
            return r->BeginRendering(p);
        },
        [](Rasterizer* r, const GraphicsPipeline* p, bool idx) {
            r->UpdateDynamicState(p, idx);
        });
#endif
    g_ue3_native_occl.Attach(
        this, instance, scheduler,
        [this](const Ue3NativeOcclBatchC& batch, vk::Buffer vb_handle, vk::DeviceSize vb_offset,
               vk::DeviceSize vb_bytes, vk::Buffer ib_handle, vk::DeviceSize ib_offset) -> bool {
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
            if (!s_occlusion) {
                return false;
            }
            T8_DRAIN_DRAW_PIPE(DrawPipe::ReasonDraw);
            scheduler.PopPendingOperationsCached();
            if (!FilterDraw()) {
                return false;
            }
            const GraphicsPipeline* pipeline = pipeline_cache.GetGraphicsPipeline();
            if (!pipeline) {
                return false;
            }
            PrepareRenderState(pipeline);
            struct ResetBindingsGuard {
                Rasterizer* self;
                ~ResetBindingsGuard() {
                    self->ResetBindings();
                }
            } reset_guard{this};
            if (!BindResources(pipeline)) {
                return false;
            }
            BeginRendering(pipeline);
            pipeline->BindResources(set_writes, buffer_barriers, push_data);
            UpdateDynamicState(pipeline, true);
            const auto cmdbuf = scheduler.CommandBuffer();
            scheduler.BindGraphicsPipeline(pipeline->Handle());

            // Bind float3 position vertex layout matching vs=0x89df4230 / FOcclusionQueryBatcher.
            const vk::VertexInputBindingDescription2EXT vi_binding{
                .binding = 0u,
                .stride = 12u,
                .inputRate = vk::VertexInputRate::eVertex,
                .divisor = 1u,
            };
            const vk::VertexInputAttributeDescription2EXT vi_attr{
                .location = 0u,
                .binding = 0u,
                .format = vk::Format::eR32G32B32Sfloat,
                .offset = 0u,
            };
            cmdbuf.setVertexInputEXT(vi_binding, vi_attr);
            const vk::DeviceSize vb_stride = 12u;
            cmdbuf.bindVertexBuffers2(0u, vb_handle, vb_offset, vb_bytes, vb_stride);
            cmdbuf.bindIndexBuffer(ib_handle, ib_offset, vk::IndexType::eUint16);

            const u32 max_b = batch.max_batched_prims;
            for (u32 q = 0u; q < batch.num_queries; ++q) {
                const u32 start_box = q * max_b;
                u32 cnt = 0u;
                if (start_box < batch.num_boxes) {
                    const u32 rem = batch.num_boxes - start_box;
                    cnt = rem < max_b ? rem : max_b;
                }
                const VAddr q_addr = static_cast<VAddr>(batch.query_host_addrs[q]);
                if (q_addr == 0u) {
                    continue;
                }
                const bool begin_ok = s_occlusion->Dump(q_addr, 8u, 16u);
                if (begin_ok && cnt > 0u) {
                    s_occlusion->BeforeDraw(0u); // ZpassIncrementDisable == 1, so 0 enables!
                    cmdbuf.drawIndexed(36u * cnt, 1u, 0u, static_cast<s32>(start_box * 8u), 0u);
                }
                const bool end_ok = begin_ok ? s_occlusion->Dump(q_addr + 8u, 8u, 16u) : false;
                if (!begin_ok || !end_ok) {
                    Ue3NativeOcclConsumer::PublishFallbackQuery(this, q_addr, 8u, 16u, 0ULL);
                    Ue3NativeOcclConsumer::PublishFallbackQuery(
                        this, q_addr + 8u, 8u, 16u, 0x2FFFFFFULL);
                }
            }

            buffer_cache.InvalidateVertexBufferCache();
            scheduler.GetDynamicState().Invalidate();
#if ME1_F1_DYN_DIRTY
            Me1F1DynDirtyMarkAll();
#endif
            return true;
#else
            (void)batch;
            (void)vb_handle;
            (void)vb_offset;
            (void)vb_bytes;
            (void)ib_handle;
            (void)ib_offset;
            return false;
#endif
        });
#if defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS
    g_ue3_native_depth.Attach(
        this, instance, scheduler, buffer_cache,
        [this](VkFormat& out_fmt, VkSampleCountFlagBits& out_samples,
               VkCompareOp& out_cmp, u32& out_w, u32& out_h,
               VkViewport& out_vp, VkRect2D& out_scissor) -> bool {
            if (!liverpool) {
                return false;
            }
            const auto& regs = liverpool->regs;
            if (!regs.depth_buffer.DepthValid()) {
                return false;
            }
            const auto htile_address = regs.depth_htile_data_base.GetAddress();
            const auto& hint = T8_LAST_DB_EXTENT();
            auto local_desc = db_desc.second;
            std::construct_at(&local_desc, regs.depth_buffer, regs.depth_view, regs.depth_control,
                              htile_address, hint);
            const VideoCore::ImageId image_id = texture_cache.FindImage(local_desc);
            if (!image_id) {
                return false;
            }
            const auto& image_view = texture_cache.FindDepthTarget(image_id, local_desc);
            auto& image = texture_cache.GetImage(image_id);
            const auto slice = image_view.info.range.base.layer;
            const bool is_depth_clear =
                (regs.depth_render_control.depth_clear_enable && regs.depth_control.depth_enable &&
                 regs.depth_control.depth_write_enable) ||
                texture_cache.IsMetaCleared(htile_address, slice);
            const bool is_stencil_clear = regs.depth_render_control.stencil_clear_enable;
            texture_cache.TouchMeta(htile_address, slice, false);

            const bool has_stencil = image.info.props.has_stencil;
            const auto new_layout = has_stencil ? vk::ImageLayout::eDepthStencilAttachmentOptimal
                                                : vk::ImageLayout::eDepthAttachmentOptimal;
            image.Transit(new_layout,
                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite |
                              vk::AccessFlagBits2::eDepthStencilAttachmentRead,
                          local_desc.view_info.range);

            RenderState state{};
            state.width = std::min<u32>(instance.GetMaxFramebufferWidth(), image.info.size.width);
            state.height =
                std::min<u32>(instance.GetMaxFramebufferHeight(), image.info.size.height);
            state.num_layers = image_view.info.range.extent.layers;
            state.num_color_attachments = 0u;

            auto& att = state.depth_stencil_attachment;
            att.image_view = *image_view.image_view;
            att.image_layout = image.backing->state.layout;
            att.clear_value = {};
            att.clear_value[0] = is_depth_clear ? std::bit_cast<u32>(regs.depth_clear) : 0u;
            att.has_depth = true;
            att.depth_clear = is_depth_clear;
            if (regs.depth_buffer.StencilValid()) {
                att.clear_value[1] = is_stencil_clear ? regs.stencil_clear : 0u;
                att.has_stencil = true;
                att.stencil_clear = is_stencil_clear;
            }
            image.usage.depth_target = true;

            if (state.width == 0u || state.height == 0u || !att.image_view) {
                return false;
            }

            InvalidateRenderStateCache();
            scheduler.BeginRendering(state);

            out_fmt = static_cast<VkFormat>(image.info.pixel_format);
            out_samples = (image.info.num_samples > 1u)
                              ? static_cast<VkSampleCountFlagBits>(image.info.num_samples)
                              : VK_SAMPLE_COUNT_1_BIT;
            out_cmp = regs.depth_control.depth_enable
                          ? static_cast<VkCompareOp>(
                                LiverpoolToVK::CompareOp(regs.depth_control.depth_func))
                          : VK_COMPARE_OP_GREATER_OR_EQUAL;
            out_w = state.width;
            out_h = state.height;

            const auto combined_scissor_value_tl = [](s16 scr, s16 win, s16 gen, s16 win_offset) {
                return std::max({scr, s16(win + win_offset), s16(gen + win_offset)});
            };
            const auto combined_scissor_value_br = [](s16 scr, s16 win, s16 gen, s16 win_offset) {
                return std::min({scr, s16(win + win_offset), s16(gen + win_offset)});
            };
            const bool enable_offset = !regs.window_scissor.window_offset_disable;

            AmdGpu::Scissor scsr{};
            scsr.top_left_x = combined_scissor_value_tl(
                regs.screen_scissor.top_left_x, s16(regs.window_scissor.top_left_x),
                s16(regs.generic_scissor.top_left_x),
                enable_offset ? regs.window_offset.window_x_offset : 0);
            scsr.top_left_y = combined_scissor_value_tl(
                regs.screen_scissor.top_left_y, s16(regs.window_scissor.top_left_y),
                s16(regs.generic_scissor.top_left_y),
                enable_offset ? regs.window_offset.window_y_offset : 0);
            scsr.bottom_right_x = combined_scissor_value_br(
                regs.screen_scissor.bottom_right_x, regs.window_scissor.bottom_right_x,
                regs.generic_scissor.bottom_right_x,
                enable_offset ? regs.window_offset.window_x_offset : 0);
            scsr.bottom_right_y = combined_scissor_value_br(
                regs.screen_scissor.bottom_right_y, regs.window_scissor.bottom_right_y,
                regs.generic_scissor.bottom_right_y,
                enable_offset ? regs.window_offset.window_y_offset : 0);

            const auto& vp_ctl = regs.viewport_control;
            const auto& vp = regs.viewports[0];
            if (vp.xscale == 0.f && !regs.IsClipDisabled()) {
                out_vp = VkViewport{0.0f,
                                    static_cast<float>(state.height),
                                    static_cast<float>(state.width),
                                    -static_cast<float>(state.height),
                                    0.0f,
                                    1.0f};
                out_scissor = VkRect2D{{0, 0}, {state.width, state.height}};
            } else {
                const auto zoffset = vp_ctl.zoffset_enable ? vp.zoffset : 0.f;
                const auto zscale = vp_ctl.zscale_enable ? vp.zscale : 1.f;

                VkViewport viewport{};
                if (regs.clipper_control.clip_space == AmdGpu::ClipSpace::MinusWToW) {
                    viewport.minDepth = zoffset - zscale;
                    viewport.maxDepth = zoffset + zscale;
                } else {
                    viewport.minDepth = zoffset;
                    viewport.maxDepth = zoffset + zscale;
                }
                if (!instance.IsDepthRangeUnrestrictedSupported()) {
                    viewport.minDepth = std::max(viewport.minDepth, 0.f);
                    viewport.maxDepth = std::min(viewport.maxDepth, 1.f);
                }

                if (regs.IsClipDisabled()) {
                    viewport.x = 0.f;
                    viewport.y = 0.f;
                    viewport.width =
                        static_cast<float>(std::min<u32>(instance.GetMaxViewportWidth(), 16384u));
                    viewport.height =
                        static_cast<float>(std::min<u32>(instance.GetMaxViewportHeight(), 16384u));
                } else {
                    const auto xoffset = vp_ctl.xoffset_enable ? vp.xoffset : 0.f;
                    const auto xscale = vp_ctl.xscale_enable ? vp.xscale : 1.f;
                    const auto yoffset = vp_ctl.yoffset_enable ? vp.yoffset : 0.f;
                    const auto yscale = vp_ctl.yscale_enable ? vp.yscale : 1.f;

                    viewport.x = xoffset - xscale;
                    viewport.y = yoffset - yscale;
                    viewport.width = xscale * 2.0f;
                    viewport.height = yscale * 2.0f;
                }

                if (viewport.width == 0.0f || viewport.height == 0.0f) {
                    out_vp = VkViewport{0.0f,
                                        static_cast<float>(state.height),
                                        static_cast<float>(state.width),
                                        -static_cast<float>(state.height),
                                        0.0f,
                                        1.0f};
                } else {
                    out_vp = viewport;
                }

                auto vp_scsr = scsr;
                if (regs.mode_control.vport_scissor_enable) {
                    vp_scsr.top_left_x =
                        std::max(vp_scsr.top_left_x, s16(regs.viewport_scissors[0].top_left_x));
                    vp_scsr.top_left_y =
                        std::max(vp_scsr.top_left_y, s16(regs.viewport_scissors[0].top_left_y));
                    vp_scsr.bottom_right_x =
                        std::min(AmdGpu::Scissor::Clamp(vp_scsr.bottom_right_x),
                                 regs.viewport_scissors[0].bottom_right_x);
                    vp_scsr.bottom_right_y =
                        std::min(AmdGpu::Scissor::Clamp(vp_scsr.bottom_right_y),
                                 regs.viewport_scissors[0].bottom_right_y);
                }
                const u32 sc_w = vp_scsr.GetWidth();
                const u32 sc_h = vp_scsr.GetHeight();
                if (sc_w == 0u || sc_h == 0u) {
                    out_scissor = VkRect2D{{0, 0}, {state.width, state.height}};
                } else {
                    out_scissor = VkRect2D{{vp_scsr.top_left_x, vp_scsr.top_left_y},
                                           {sc_w, sc_h}};
                }
            }
            return true;
        });
#endif
#if ME1_NATIVE_PASS_DCB_TOKEN && NATIVE_PASS_CORE_ENABLED
    g_native_pass_dcb_token.Attach(
        this, instance, scheduler, texture_cache, buffer_cache,
        [this](native_pass::NativePassVkResolver& resolver,
               const NativePassP2SliceDescC& in_desc,
               NativePassP2SliceDescC& out_desc,
               NativePassP2DrawC* out_draws,
               u32 max_draws,
               u32& out_fb_reason) -> bool {
            if (!liverpool || in_desc.draw_count == 0u || !in_desc.draws ||
                in_desc.draw_count > max_draws) {
                out_fb_reason = 1u;
                return false;
            }
            for (u32 i = 0u; i < in_desc.draw_count; ++i) {
                const NativePassP2DrawC& d = in_desc.draws[i];
                if ((d.index_type != 1u && d.index_type != 2u) ||
                    d.index_count == 0u || d.ib_id == 0u) {
                    out_fb_reason = 3u;
                    return false;
                }
            }
            const auto& regs = liverpool->regs;
            {
                const bool cb_disabled =
                    regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Disable;
                const bool depth_copy =
                    regs.depth_render_override.force_z_dirty &&
                    regs.depth_render_override.force_z_valid &&
                    regs.depth_buffer.DepthValid() && regs.depth_buffer.DepthWriteValid() &&
                    regs.depth_buffer.DepthAddress() != regs.depth_buffer.DepthWriteAddress();
                const bool stencil_copy =
                    regs.depth_render_override.force_stencil_dirty &&
                    regs.depth_render_override.force_stencil_valid &&
                    regs.depth_buffer.StencilValid() && regs.depth_buffer.StencilWriteValid() &&
                    regs.depth_buffer.StencilAddress() != regs.depth_buffer.StencilWriteAddress();
                if (regs.color_control.mode == AmdGpu::ColorControl::OperationMode::EliminateFastClear ||
                    regs.color_control.mode == AmdGpu::ColorControl::OperationMode::FmaskDecompress ||
                    regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Resolve ||
                    regs.primitive_type == AmdGpu::PrimitiveType::None ||
                    (cb_disabled && (depth_copy || stencil_copy))) {
                    out_fb_reason = 1u;
                    return false;
                }
            }
            scheduler.PopPendingOperationsCached();
            const GraphicsPipeline* pipeline = pipeline_cache.GetGraphicsPipeline();
            if (!pipeline) {
                out_fb_reason = 1u;
                return false;
            }
            PrepareRenderState(pipeline);
            if (!BindResources(pipeline)) {
                ResetBindings();
                out_fb_reason = 1u;
                return false;
            }
            const auto state = BeginRendering(pipeline);
            bool has_active_color = false;
            for (u32 cb = 0u; cb < state.num_color_attachments; ++cb) {
                if (cb_descs[cb].first && state.color_attachments[cb].image_view) {
                    has_active_color = true;
                    break;
                }
            }
            const bool has_ds = state.depth_stencil_attachment.has_depth ||
                                state.depth_stencil_attachment.has_stencil;
            if (has_active_color || !has_ds || !db_desc.first ||
                state.width == 0u || state.height == 0u) {
                ResetBindings();
                out_fb_reason = 2u;
                return false;
            }
            buffer_cache.BindVertexBuffers(*pipeline, buffer_barriers);
            pipeline->BindResources(set_writes, buffer_barriers, push_data);
            UpdateDynamicState(pipeline, true);

            const auto& vs_info = pipeline->GetStage(Shader::LogicalStage::Vertex);
            const auto& fetch_shader = pipeline->GetFetchShader();
            u32 vtx_off = regs.index_offset;
            u32 inst_off = 0u;
            if (fetch_shader) {
                if (vtx_off == 0u && fetch_shader->vertex_offset_sgpr != -1) {
                    vtx_off = vs_info.UserData()[fetch_shader->vertex_offset_sgpr];
                }
                if (fetch_shader->instance_offset_sgpr != -1) {
                    inst_off = vs_info.UserData()[fetch_shader->instance_offset_sgpr];
                }
            }
            const u32 num_inst = regs.num_instances.NumInstances();

            resolver.ResetPassBindings();
            const u64 ds_id = in_desc.ds_id ? in_desc.ds_id : static_cast<u64>(db_desc.first.index + 1u);
            resolver.RegisterDepthStencilAttachment(ds_id, db_desc.first,
                                                    state.depth_stencil_attachment);
            const u64 pipe_id = reinterpret_cast<u64>(pipeline);
            resolver.RegisterPipeline(pipe_id, pipeline);

            u32 clear_mask = 0u;
            if (state.depth_stencil_attachment.depth_clear) {
                clear_mask |= native_pass::kClearDepthBit;
            }
            if (state.depth_stencil_attachment.stencil_clear) {
                clear_mask |= native_pass::kClearStencilBit;
            }

            out_desc = in_desc;
            out_desc.ds_id = ds_id;
            out_desc.width = state.width;
            out_desc.height = state.height;
            out_desc.clear_mask = clear_mask;
            out_desc.draws = out_draws;
            for (u32 i = 0u; i < in_desc.draw_count; ++i) {
                NativePassP2DrawC d = in_desc.draws[i];
                const u32 idx_w = (d.index_type == 1u) ? 2u : 4u;
                const u64 ib_bytes = static_cast<u64>(d.index_count) * static_cast<u64>(idx_w);
                const auto [vk_buf, ib_off] = buffer_cache.ObtainBuffer(d.ib_id, ib_bytes, false);
                if (!vk_buf || !vk_buf->Handle()) {
                    ResetBindings();
                    out_fb_reason = 3u;
                    return false;
                }
                resolver.RegisterBuffer(d.ib_id, vk_buf->Handle(), ib_off, ib_bytes);
                d.pipeline_id = pipe_id;
                d.vb0_id = 0u;
                d.vb0_offset = 0u;
                d.vb0_stride = 0u;
                d.ib_offset = 0u;
                d.instance_count = (num_inst > 0u) ? num_inst : 1u;
                d.vertex_offset = static_cast<s32>(vtx_off);
                d.first_instance = inst_off;
                out_draws[i] = d;
            }
            return true;
        },
        [this]() {
            if (rs_cache.valid) {
                rs_cache.rp_gen = scheduler.GetRenderPassGen();
            }
            ResetBindings();
        },
        [this](const NativePassP2SliceDescC& fb_desc) -> u32 {
            if (!liverpool || fb_desc.draw_count == 0u || !fb_desc.draws) {
                return 0u;
            }
            ResetBindings();
            auto& regs = liverpool->regs;
            u32 rescued = 0u;
            for (u32 i = 0u; i < fb_desc.draw_count; ++i) {
                const NativePassP2DrawC& d = fb_desc.draws[i];
                if (d.index_count == 0u || d.ib_id == 0u ||
                    (d.index_type != 1u && d.index_type != 2u)) {
                    continue;
                }
                const u32 idx_type_bits = static_cast<u32>(
                    (d.index_type == 1u) ? AmdGpu::IndexType::Index16
                                         : AmdGpu::IndexType::Index32);
                regs.index_buffer_type.raw = (regs.index_buffer_type.raw & ~3u) | idx_type_bits;
                regs.index_base_address.base_addr_lo = static_cast<u32>(d.ib_id & 0xFFFFFFFFULL);
                regs.index_base_address.base_addr_hi = static_cast<u32>((d.ib_id >> 32) & 0xFFULL);
                regs.num_indices = d.index_count;
                regs.max_index_size = d.index_count;
                Draw(true, d.first_index);
                ++rescued;
            }
            return rescued;
        }
#if ME1_NATIVE_PASS_TOKEN_EXEC_P1
        , [this](native_pass::NativePassVkResolver& resolver,
                 const NativePassP2SliceDescC& in_desc,
                 u64 in_rt0_id,
                 NativePassDcbTokenConsumer::ExecP1PreparedSlice& out_p1,
                 NativePassP2DrawC* out_draws,
                 u32 max_draws,
                 u32& out_fb_reason) -> bool {
            if (!liverpool || in_desc.draw_count == 0u || !in_desc.draws ||
                in_desc.draw_count > max_draws) {
                out_fb_reason = 1u;
                return false;
            }
            for (u32 i = 0u; i < in_desc.draw_count; ++i) {
                const NativePassP2DrawC& d = in_desc.draws[i];
                if ((d.index_type != 1u && d.index_type != 2u) ||
                    d.index_count == 0u || d.ib_id == 0u) {
                    out_fb_reason = 3u;
                    return false;
                }
            }
            const auto& regs = liverpool->regs;
            {
                const bool cb_disabled =
                    regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Disable;
                const bool depth_copy =
                    regs.depth_render_override.force_z_dirty &&
                    regs.depth_render_override.force_z_valid &&
                    regs.depth_buffer.DepthValid() && regs.depth_buffer.DepthWriteValid() &&
                    regs.depth_buffer.DepthAddress() != regs.depth_buffer.DepthWriteAddress();
                const bool stencil_copy =
                    regs.depth_render_override.force_stencil_dirty &&
                    regs.depth_render_override.force_stencil_valid &&
                    regs.depth_buffer.StencilValid() && regs.depth_buffer.StencilWriteValid() &&
                    regs.depth_buffer.StencilAddress() != regs.depth_buffer.StencilWriteAddress();
                if (regs.color_control.mode == AmdGpu::ColorControl::OperationMode::EliminateFastClear ||
                    regs.color_control.mode == AmdGpu::ColorControl::OperationMode::FmaskDecompress ||
                    regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Resolve ||
                    regs.primitive_type == AmdGpu::PrimitiveType::None ||
                    (cb_disabled && (depth_copy || stencil_copy))) {
                    out_fb_reason = 1u;
                    return false;
                }
            }
            scheduler.PopPendingOperationsCached();
            const GraphicsPipeline* pipeline = pipeline_cache.GetGraphicsPipeline();
            if (!pipeline) {
                out_fb_reason = 1u;
                return false;
            }
            PrepareRenderState(pipeline);
            if (!BindResources(pipeline)) {
                ResetBindings();
                out_fb_reason = 1u;
                return false;
            }
            const auto state = BeginRendering(pipeline);
            if (state.num_color_attachments == 0u ||
                state.num_color_attachments > native_pass::kMaxColorTargets ||
                state.width == 0u || state.height == 0u) {
                ResetBindings();
                out_fb_reason = 2u;
                return false;
            }
            const bool has_ds = state.depth_stencil_attachment.has_depth ||
                                state.depth_stencil_attachment.has_stencil;
            if (has_ds && !db_desc.first) {
                ResetBindings();
                out_fb_reason = 2u;
                return false;
            }
            for (u32 cb = 0u; cb < state.num_color_attachments; ++cb) {
                if (!cb_descs[cb].first || !state.color_attachments[cb].image_view ||
                    state.color_attachments[cb].image_layout == vk::ImageLayout::eUndefined) {
                    ResetBindings();
                    out_fb_reason = 2u;
                    return false;
                }
            }
            buffer_cache.BindVertexBuffers(*pipeline, buffer_barriers);
            pipeline->BindResources(set_writes, buffer_barriers, push_data);
            UpdateDynamicState(pipeline, true);

            const auto& vs_info = pipeline->GetStage(Shader::LogicalStage::Vertex);
            const auto& fetch_shader = pipeline->GetFetchShader();
            u32 vtx_off = regs.index_offset;
            u32 inst_off = 0u;
            if (fetch_shader) {
                if (vtx_off == 0u && fetch_shader->vertex_offset_sgpr != -1) {
                    vtx_off = vs_info.UserData()[fetch_shader->vertex_offset_sgpr];
                }
                if (fetch_shader->instance_offset_sgpr != -1) {
                    inst_off = vs_info.UserData()[fetch_shader->instance_offset_sgpr];
                }
            }
            const u32 num_inst = regs.num_instances.NumInstances();

            resolver.ResetPassBindings();
            out_p1 = NativePassDcbTokenConsumer::ExecP1PreparedSlice{};
            out_p1.pass_id = in_desc.pass_id;
            out_p1.rt_count = state.num_color_attachments;
            out_p1.width = state.width;
            out_p1.height = state.height;
            out_p1.draw_count = in_desc.draw_count;

            u32 clear_mask = 0u;
            for (u32 cb = 0u; cb < state.num_color_attachments; ++cb) {
                u64 rt_id = (cb == 0u && in_rt0_id != 0u)
                    ? in_rt0_id
                    : ((static_cast<u64>(cb) << 32) | (static_cast<u64>(cb_descs[cb].first.index) + 1u));
                if (cb > 0u && rt_id == out_p1.rt_ids[0]) {
                    rt_id ^= 0x8000000000000000ULL;
                }
                out_p1.rt_ids[cb] = rt_id;
                resolver.RegisterColorAttachment(rt_id, cb_descs[cb].first,
                                                 state.color_attachments[cb]);
                if (state.color_attachments[cb].is_clear) {
                    clear_mask |= (1u << (native_pass::kClearColorBitBase + cb));
                }
            }
            if (has_ds) {
                const u64 ds_id = in_desc.ds_id
                    ? in_desc.ds_id
                    : (static_cast<u64>(db_desc.first.index) + 1u);
                out_p1.ds_id = ds_id;
                resolver.RegisterDepthStencilAttachment(ds_id, db_desc.first,
                                                        state.depth_stencil_attachment);
                if (state.depth_stencil_attachment.depth_clear) {
                    clear_mask |= native_pass::kClearDepthBit;
                }
                if (state.depth_stencil_attachment.stencil_clear) {
                    clear_mask |= native_pass::kClearStencilBit;
                }
            }
            out_p1.clear_mask = clear_mask;

            const u64 pipe_id = reinterpret_cast<u64>(pipeline);
            resolver.RegisterPipeline(pipe_id, pipeline);

            for (u32 i = 0u; i < in_desc.draw_count; ++i) {
                NativePassP2DrawC d = in_desc.draws[i];
                const u32 idx_w = (d.index_type == 1u) ? 2u : 4u;
                const u64 ib_bytes = static_cast<u64>(d.index_count) * static_cast<u64>(idx_w);
                const auto [vk_buf, ib_off] = buffer_cache.ObtainBuffer(d.ib_id, ib_bytes, false);
                if (!vk_buf || !vk_buf->Handle()) {
                    ResetBindings();
                    out_fb_reason = 3u;
                    return false;
                }
                resolver.RegisterBuffer(d.ib_id, vk_buf->Handle(), ib_off, ib_bytes);
                d.pipeline_id = pipe_id;
                d.vb0_id = 0u;
                d.vb0_offset = 0u;
                d.vb0_stride = 0u;
                d.ib_offset = 0u;
                d.instance_count = (num_inst > 0u) ? num_inst : 1u;
                d.vertex_offset = static_cast<s32>(vtx_off);
                d.first_instance = inst_off;
                out_draws[i] = d;
            }
            return true;
        }
#endif
        );
#endif
#ifdef ME1_CP_DIFF_BENCH
    g_cp_ab_rasterizer = this;
    g_cp_ab_refs.instance = &instance;
    g_cp_ab_refs.scheduler = &scheduler;
    g_cp_ab_refs.liverpool = liverpool;
    g_cp_ab_refs.texture_cache = &texture_cache;
    g_cp_ab_refs.dirty_scanner = &dirty_scanner;
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    g_cp_ab_refs.s_occlusion = &s_occlusion;
#endif
#endif
}

#ifdef ME1_MAINT8_DIRECT_COPY
namespace {
struct Maint8CopyCounters {
    u64 direct = 0;
    u64 buffer = 0;
    u64 same_aspect = 0;
    u64 submits = 0;
    int supported = 0;

    void Log() const noexcept {
        if (!lift_session_log_line) {
            return;
        }
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "[MAINT8_COPY] direct=%llu buffer=%llu same_aspect=%llu supported=%d",
                      static_cast<unsigned long long>(direct),
                      static_cast<unsigned long long>(buffer),
                      static_cast<unsigned long long>(same_aspect),
                      supported);
        lift_session_log_line(buf);
    }

    void OnSubmit(bool is_supported) noexcept {
        supported = is_supported ? 1 : 0;
        if ((++submits % 60ULL) == 0ULL) {
            Log();
        }
    }
};
Maint8CopyCounters g_maint8_copy;
} // namespace
#endif

Rasterizer::~Rasterizer() {
#if defined(ME1_DEPTH_TO_R32_PASS) && ME1_DEPTH_TO_R32_PASS
    Me1Host::ShutdownDepthToR32Pass();
#endif
#ifdef ME1_MAINT8_DIRECT_COPY
    g_maint8_copy.Log();
#endif
#ifdef ME1_CP_B2_BINDRES_SHADOW
    g_b2_bindres_shadow.EmitSnapshot("close");
#endif
#if ME1_ORBIS_RHI_B1_ACTIVE
    if (me1_orbis_b2_quota_on_close) {
        me1_orbis_b2_quota_on_close();
    }
#endif
#if ME1_NATIVE_PASS_SHADOW && NATIVE_PASS_CORE_ENABLED
    g_native_pass_shadow.OnRasterizerDestroyed(this);
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    g_native_pass_p1_active.OnRasterizerDestroyed(this);
#endif
#if ME1_NATIVE_PASS_DCB_TOKEN && NATIVE_PASS_CORE_ENABLED
    g_native_pass_dcb_token.Detach(this);
#endif
#if defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS
    g_ue3_native_depth.Detach(this);
#endif
    g_ue3_native_occl.Detach(this);
#ifdef ME1_CP_DIFF_BENCH
    if (g_cp_ab_rasterizer == this) {
        g_cp_ab_rasterizer = nullptr;
        g_cp_ab_refs = {};
    }
#endif
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    s_occlusion.reset();
#endif
#ifdef T8_DRAW_PIPE
    draw_pipe.reset();
#endif
}

void Rasterizer::CpSync() {
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_COHERENCE)
    if (draw_pipe && !DrawPipe::OnStageB() && liverpool && liverpool->IsOnGpuThread()) {
        struct CpSyncArgs {
            Rasterizer* self;
        };
        const CpSyncArgs args{this};
        if (RunInOrder(
                [](void* raw) {
                    static_cast<const CpSyncArgs*>(raw)->self->CpSync();
                },
                &args, sizeof(args)) != 0) {
            return;
        }
    }
#endif
    scheduler.EndRendering();
#if ME1_NATIVE_PASS_SHADOW && NATIVE_PASS_CORE_ENABLED
    g_native_pass_shadow.OnBarrier();
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    g_native_pass_p1_active.OnBarrier();
#endif
    auto cmdbuf = scheduler.CommandBuffer();

    const vk::MemoryBarrier ib_barrier{
        .srcAccessMask = vk::AccessFlagBits::eShaderWrite,
        .dstAccessMask = vk::AccessFlagBits::eIndirectCommandRead,
    };
    cmdbuf.pipelineBarrier(vk::PipelineStageFlagBits::eComputeShader,
                           vk::PipelineStageFlagBits::eDrawIndirect,
                           vk::DependencyFlagBits::eByRegion, ib_barrier, {}, {});
}

bool Rasterizer::FilterDraw() {
    T8_CP_PROF_SCOPE(Rasterizer_FilterDraw);
    const auto& regs = T8_REGS();
    if (regs.color_control.mode == AmdGpu::ColorControl::OperationMode::EliminateFastClear) {
        // Clears the render target if FCE is launched before any draws
        T8_DRAIN_DRAW_PIPE(DrawPipe::ReasonDraw);
        EliminateFastClear();
        return false;
    }
    if (regs.color_control.mode == AmdGpu::ColorControl::OperationMode::FmaskDecompress) {
        // TODO: check for a valid MRT1 to promote the draw to the resolve pass.
        LOG_TRACE(Render_Vulkan, "FMask decompression pass skipped");
        T8_DRAIN_DRAW_PIPE(DrawPipe::ReasonDraw);
        ScopedMarkerInsert("FmaskDecompress");
        return false;
    }
    if (regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Resolve) {
        LOG_TRACE(Render_Vulkan, "Resolve pass");
        T8_DRAIN_DRAW_PIPE(DrawPipe::ReasonDraw);
        Resolve();
        return false;
    }
    if (regs.primitive_type == AmdGpu::PrimitiveType::None) {
        LOG_TRACE(Render_Vulkan, "Primitive type 'None' skipped");
        T8_DRAIN_DRAW_PIPE(DrawPipe::ReasonDraw);
        ScopedMarkerInsert("PrimitiveTypeNone");
        return false;
    }

    const bool cb_disabled =
        regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Disable;
    const auto depth_copy =
        regs.depth_render_override.force_z_dirty && regs.depth_render_override.force_z_valid &&
        regs.depth_buffer.DepthValid() && regs.depth_buffer.DepthWriteValid() &&
        regs.depth_buffer.DepthAddress() != regs.depth_buffer.DepthWriteAddress();
    const auto stencil_copy =
        regs.depth_render_override.force_stencil_dirty &&
        regs.depth_render_override.force_stencil_valid && regs.depth_buffer.StencilValid() &&
        regs.depth_buffer.StencilWriteValid() &&
        regs.depth_buffer.StencilAddress() != regs.depth_buffer.StencilWriteAddress();
    if (cb_disabled && (depth_copy || stencil_copy)) {
        // Games may disable color buffer and enable force depth/stencil dirty and valid to
        // do a copy from one depth-stencil surface to another, without a pixel shader.
        // We need to detect this case and perform the copy, otherwise it will have no effect.
        LOG_TRACE(Render_Vulkan, "Performing depth-stencil override copy");
        T8_DRAIN_DRAW_PIPE(DrawPipe::ReasonDraw);
        DepthStencilCopy(depth_copy, stencil_copy);
        return false;
    }

    return true;
}

void Rasterizer::PrepareRenderState(const GraphicsPipeline* pipeline) {
    T8_CP_PROF_SCOPE(Rasterizer_PrepareRenderState);
    // Prefetch render targets to handle overlaps with bound textures (e.g. mipgen)
    const auto& key = pipeline->GetGraphicsKey();
    const u64 rt_gen = T8_RT_GEN();
    const u64 tc_epoch = texture_cache.GetEpoch();
    const u64 rp_gen = scheduler.GetRenderPassGen();
    const u32 num_cbs = std::bit_width(key.mrt_mask);
    if (rs_cache.valid && rs_cache.rt_gen == rt_gen && rs_cache.tc_epoch == tc_epoch &&
        rs_cache.rp_gen == rp_gen && rs_cache.mrt_mask == key.mrt_mask &&
        rs_cache.color_samples == key.color_samples) {
        bool rebind = false;
        for (u32 cb = 0; cb < num_cbs; ++cb) {
            const auto image_id = rs_cache.cb_ids[cb];
            cb_descs[cb].first = image_id;
            if (image_id) {
                auto& image = texture_cache.GetImage(image_id);
                if (image.binding.needs_rebind) {
                    rebind = true;
                    break;
                }
                bound_images.emplace_back(image_id);
                image.binding.is_target = 1u;
                T1285::Written(image.info.guest_address,image.info.guest_size);
            }
        }
        if (!rebind) {
            db_desc.first = rs_cache.db_id;
            if (rs_cache.db_id) {
                auto& image = texture_cache.GetImage(rs_cache.db_id);
                if (image.binding.needs_rebind) {
                    rebind = true;
                } else {
                    bound_images.emplace_back(rs_cache.db_id);
                    image.binding.is_target = 1u;
                    T1285::Written(image.info.guest_address,image.info.guest_size);
                }
            }
        }
        if (!rebind) {
            return;
        }
        InvalidateRenderStateCache();
        ResetBindings();
    }
#ifdef ME1_CP_DIFF_BENCH
    g_cp_ab_rs_miss.fetch_add(1, std::memory_order_relaxed);
#endif

    const auto& regs = T8_REGS();
    if (regs.color_control.degamma_enable) {
        LOG_WARNING(Render_Vulkan, "Color buffers require gamma correction");
    }

    const bool skip_cb_binding =
        regs.color_control.mode == AmdGpu::ColorControl::OperationMode::Disable;
    for (s32 cb = 0; cb < std::bit_width(key.mrt_mask); ++cb) {
        auto& [image_id, desc] = cb_descs[cb];
        const auto& col_buf = regs.color_buffers[cb];
        const u32 target_mask = regs.color_target_mask.GetMask(cb);
        if (skip_cb_binding || !col_buf || !target_mask || (key.mrt_mask & (1 << cb)) == 0) {
            image_id = {};
            continue;
        }
        const auto& hint = T8_LAST_CB_EXTENT(cb);
        std::construct_at(&desc, col_buf, hint);
        image_id = bound_images.emplace_back(texture_cache.FindImage(desc));
        auto& image = texture_cache.GetImage(image_id);
        image.binding.is_target = 1u;
        T1285::Written(image.info.guest_address,image.info.guest_size);
    }

    if ((regs.depth_control.depth_enable && regs.depth_buffer.DepthValid()) ||
        (regs.depth_control.stencil_enable && regs.depth_buffer.StencilValid())) {
        const auto htile_address = regs.depth_htile_data_base.GetAddress();
        const auto& hint = T8_LAST_DB_EXTENT();
        auto& [image_id, desc] = db_desc;
        std::construct_at(&desc, regs.depth_buffer, regs.depth_view, regs.depth_control,
                          htile_address, hint);
        image_id = bound_images.emplace_back(texture_cache.FindImage(desc));
        auto& image = texture_cache.GetImage(image_id);
        image.binding.is_target = 1u;
        T1285::Written(image.info.guest_address,image.info.guest_size);
    } else {
        db_desc.first = {};
    }
}

static std::pair<u32, u32> GetDrawOffsets(
    const AmdGpu::Regs& regs, const Shader::Info& info,
    const std::optional<Shader::Gcn::FetchShaderData>& fetch_shader) {
    u32 vertex_offset = regs.index_offset;
    u32 instance_offset = 0;
    if (fetch_shader) {
        if (vertex_offset == 0 && fetch_shader->vertex_offset_sgpr != -1) {
            vertex_offset = info.UserData()[fetch_shader->vertex_offset_sgpr];
        }
        if (fetch_shader->instance_offset_sgpr != -1) {
            instance_offset = info.UserData()[fetch_shader->instance_offset_sgpr];
        }
    }
    return {vertex_offset, instance_offset};
}

#if ME1_ORBIS_RHI_B1_ACTIVE
static bool TryBindOrbisB1ActiveIndexBuffer(
    const AmdGpu::Regs& regs, const GraphicsPipeline* pipeline, AmdGpu::Liverpool* liverpool,
    VideoCore::BufferCache& buffer_cache, bool attachment_feedback_loop,
    u64& out_ib_addr, u32& out_index_count, u32& out_index_width) {
    if (!me1_orbis_b1_cp_try_active || !me1_orbis_b1_cp_finish_active) {
        return false;
    }
    const auto& vs_info = pipeline->GetStage(Shader::LogicalStage::Vertex);
    const auto& fetch_shader = pipeline->GetFetchShader();
    const auto [vertex_offset, instance_offset] = GetDrawOffsets(regs, vs_info, fetch_shader);
    const u32 prim_type = (regs.primitive_type == AmdGpu::PrimitiveType::TriangleList)
                              ? 0u
                              : (static_cast<u32>(regs.primitive_type) | 0x100u);
    const u32 prim_restart = ((regs.enable_primitive_restart & 1u) != 0u) ? 1u : 0u;
    Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> b1_attrs;
    Vulkan::VertexInputs<vk::VertexInputBindingDescription2EXT> b1_bindings;
    Vulkan::VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> b1_divisors;
    Vulkan::VertexInputs<AmdGpu::Buffer> b1_guest_buffers;
    pipeline->GetVertexInputs(b1_attrs, b1_bindings, b1_divisors, b1_guest_buffers,
                              regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1);
    const u32 vb_count = static_cast<u32>(b1_guest_buffers.size());
    const u64 vb0_addr = vb_count > 0 ? b1_guest_buffers[0].base_address : 0ULL;
    const u32 vb0_stride = vb_count > 0 ? static_cast<u32>(b1_guest_buffers[0].GetStride()) : 0u;
    u32 aliasing_or_gpu_mod = attachment_feedback_loop ? 1u : 0u;
    u64 vb_min_addr = 0ULL;
    u64 vb_max_end = 0ULL;
    for (const auto& vb : b1_guest_buffers) {
        const u64 vb_addr = vb.base_address;
        const u64 vb_bytes = vb.GetSize();
        if (vb_addr != 0 && vb_bytes > 0) {
            if (vb_min_addr == 0ULL || vb_addr < vb_min_addr) {
                vb_min_addr = vb_addr;
            }
            const u64 vb_end = vb_addr + vb_bytes;
            if (vb_end > vb_max_end) {
                vb_max_end = vb_end;
            }
            if (buffer_cache.IsRegionGpuModified(vb_addr, vb_bytes) ||
                (T1285::enabled && !T1285::Untouched(vb_addr, vb_bytes))) {
                aliasing_or_gpu_mod |= 4u;
            }
        }
    }
    const u32 dbcc_active = ((liverpool->regs.reg_array[DbCountControl] & 1u) == 0u) ? 1u : 0u;
    if (!me1_orbis_b1_cp_try_active(
            ME1_ORBIS_B1_PROFILE, prim_type, regs.num_instances.NumInstances(), prim_restart,
            vb_count, vb0_addr, vb0_stride, vb_min_addr, vb_max_end,
            static_cast<s32>(vertex_offset), static_cast<u32>(instance_offset), dbcc_active,
            aliasing_or_gpu_mod, &out_ib_addr, &out_index_count, &out_index_width)) {
        return false;
    }
    const u64 ib_bytes = u64(out_index_count) * out_index_width;
    const u32 ib_ali = (ib_bytes > 0 && (buffer_cache.IsRegionGpuModified(out_ib_addr, ib_bytes) ||
                                         (T1285::enabled && !T1285::Untouched(out_ib_addr, ib_bytes))))
                           ? 1u
                           : 0u;
    me1_orbis_b1_cp_finish_active(ib_ali);
    return ib_ali == 0u;
}

struct B2QuotaState {
    struct RunCounters {
        uint64_t draws = 0;
        uint64_t same_key = 0;
        uint64_t runs = 0;
        uint64_t max_run = 0;
        uint64_t ge4 = 0;
        uint32_t cur_run = 0;
        bool has_prev = false;

        const GraphicsPipeline* pipeline = nullptr;
        u64 rt_gen = 0;
        u64 tc_epoch = 0;
        u64 rp_gen = 0;
        u32 mrt_mask = 0;
        std::array<u8, 8> color_samples{};
        uint64_t ud_hash = 0;
        uint64_t dyn_hash = 0;

        void BreakRun() noexcept {
            if (cur_run > 0) {
                ++runs;
                if (cur_run > max_run) {
                    max_run = cur_run;
                }
                if (cur_run >= 4) {
                    ++ge4;
                }
                cur_run = 0;
            }
            has_prev = false;
        }

        void RecordKey(const GraphicsPipeline* pipe, u64 cur_rt_gen, u64 cur_tc_epoch,
                       u64 cur_rp_gen, u32 cur_mrt_mask,
                       const std::array<u8, 8>& cur_color_samples,
                       uint64_t ud_h, uint64_t dyn_h) noexcept {
            if (has_prev && pipeline == pipe && rt_gen == cur_rt_gen && tc_epoch == cur_tc_epoch &&
                rp_gen == cur_rp_gen && mrt_mask == cur_mrt_mask &&
                color_samples == cur_color_samples && ud_hash == ud_h && dyn_hash == dyn_h) {
                ++same_key;
                ++cur_run;
            } else {
                BreakRun();
                has_prev = true;
                pipeline = pipe;
                rt_gen = cur_rt_gen;
                tc_epoch = cur_tc_epoch;
                rp_gen = cur_rp_gen;
                mrt_mask = cur_mrt_mask;
                color_samples = cur_color_samples;
                ud_hash = ud_h;
                dyn_hash = dyn_h;
                cur_run = 1;
            }
        }
    };

    uint64_t draws = 0;
    RunCounters total;
    RunCounters up;
    RunCounters unm;

    uint64_t ticks_filter = 0;
    uint64_t ticks_pipe = 0;
    uint64_t ticks_prep = 0;
    uint64_t ticks_bind_res = 0;
    uint64_t ticks_dyn = 0;
    uint64_t ticks_vb_ib = 0;
    std::atomic<uint32_t> closed{0};

    static uint64_t HashMix(uint64_t h, const void* data, size_t len) noexcept {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < len; ++i) {
            h ^= p[i];
            h *= 1099511628211ULL;
        }
        return h;
    }

    template <typename T>
    static uint64_t HashVal(uint64_t h, const T& v) noexcept {
        return HashMix(h, &v, sizeof(T));
    }

    static uint64_t HashUserData(const Shader::PushData& pd, size_t sw_size) noexcept {
        uint64_t h = 14695981039346656037ULL;
        h = HashVal(h, pd);
        const uint64_t n = static_cast<uint64_t>(sw_size);
        return HashVal(h, n);
    }

    static uint64_t HashDynState(const DynamicState& ds) noexcept {
        uint64_t h = 14695981039346656037ULL;
        const u32 vp_cnt = static_cast<u32>(ds.viewports.size());
        h = HashVal(h, vp_cnt);
        if (vp_cnt) {
            h = HashMix(h, ds.viewports.data(), vp_cnt * sizeof(vk::Viewport));
        }
        const u32 sc_cnt = static_cast<u32>(ds.scissors.size());
        h = HashVal(h, sc_cnt);
        if (sc_cnt) {
            h = HashMix(h, ds.scissors.data(), sc_cnt * sizeof(vk::Rect2D));
        }
        h = HashVal(h, ds.depth_test_enabled);
        h = HashVal(h, ds.depth_write_enabled);
        h = HashVal(h, ds.depth_compare_op);
        h = HashVal(h, ds.cull_mode);
        h = HashVal(h, ds.front_face);
        h = HashVal(h, ds.color_write_masks);
        h = HashVal(h, ds.primitive_restart_enable);
        h = HashVal(h, ds.rasterizer_discard_enable);
        return h;
    }

    void BreakRun() noexcept {
        total.BreakRun();
        up.BreakRun();
        unm.BreakRun();
    }

    void RecordDraw(const GraphicsPipeline* pipe, bool rs_valid, u64 cur_rt_gen, u64 cur_tc_epoch,
                    u64 cur_rp_gen, u32 cur_mrt_mask, const std::array<u8, 8>& cur_color_samples,
                    size_t bb_size, const Shader::PushData& pd, size_t sw_size,
                    const DynamicState& ds, bool is_up) noexcept {
        RunCounters& sub = is_up ? up : unm;
        ++sub.draws;
        const bool query_nonzero =
            (me1_orbis_b1_cp_query_state && me1_orbis_b1_cp_query_state() != 0u);
        if (!pipe || !rs_valid || bb_size != 0 || query_nonzero) {
            BreakRun();
            return;
        }
        const uint64_t ud_h = HashUserData(pd, sw_size);
        const uint64_t dyn_h = HashDynState(ds);
        total.RecordKey(pipe, cur_rt_gen, cur_tc_epoch, cur_rp_gen, cur_mrt_mask,
                        cur_color_samples, ud_h, dyn_h);
        sub.RecordKey(pipe, cur_rt_gen, cur_tc_epoch, cur_rp_gen, cur_mrt_mask,
                      cur_color_samples, ud_h, dyn_h);
        (is_up ? unm : up).BreakRun();
    }

    void EmitClose() noexcept {
        if (closed.exchange(1u, std::memory_order_acq_rel) != 0u) {
            return;
        }
        BreakRun();
        char line[768];
        const int n = std::snprintf(
            line, sizeof(line),
            "[ORBIS_B2_QUOTA] draws=%llu same_key=%llu runs=%llu max_run=%llu ge4=%llu "
            "ticks(filter=%llu pipe=%llu prep=%llu bind_res=%llu dyn=%llu vb_ib=%llu) "
            "ns(filter=%llu pipe=%llu prep=%llu bind_res=%llu dyn=%llu vb_ib=%llu) "
            "up(draws=%llu same_key=%llu runs=%llu max_run=%llu ge4=%llu) "
            "unm(draws=%llu same_key=%llu runs=%llu max_run=%llu ge4=%llu)\n",
            (unsigned long long)draws, (unsigned long long)total.same_key,
            (unsigned long long)total.runs, (unsigned long long)total.max_run,
            (unsigned long long)total.ge4,
            (unsigned long long)ticks_filter, (unsigned long long)ticks_pipe,
            (unsigned long long)ticks_prep, (unsigned long long)ticks_bind_res,
            (unsigned long long)ticks_dyn, (unsigned long long)ticks_vb_ib,
            (unsigned long long)T8::CpProf::TicksToNs(ticks_filter),
            (unsigned long long)T8::CpProf::TicksToNs(ticks_pipe),
            (unsigned long long)T8::CpProf::TicksToNs(ticks_prep),
            (unsigned long long)T8::CpProf::TicksToNs(ticks_bind_res),
            (unsigned long long)T8::CpProf::TicksToNs(ticks_dyn),
            (unsigned long long)T8::CpProf::TicksToNs(ticks_vb_ib),
            (unsigned long long)up.draws, (unsigned long long)up.same_key,
            (unsigned long long)up.runs, (unsigned long long)up.max_run,
            (unsigned long long)up.ge4,
            (unsigned long long)unm.draws, (unsigned long long)unm.same_key,
            (unsigned long long)unm.runs, (unsigned long long)unm.max_run,
            (unsigned long long)unm.ge4);
        if (n > 0 && static_cast<size_t>(n) < sizeof(line)) {
            if (lift_session_append_profile) {
                (void)lift_session_append_profile(line, static_cast<unsigned long>(n), 0);
            }
            std::fprintf(stderr, "%s", line);
        }
    }
};

static B2QuotaState g_b2_quota;

extern "C" void me1_orbis_b2_quota_on_close(void) {
    g_b2_quota.EmitClose();
}
#endif

void Rasterizer::EliminateFastClear() {
    T8_CP_PROF_SCOPE(Rasterizer_EliminateFastClear);
    Candidate115::Preparation preparation115{scheduler};
    InvalidateRenderStateCache();
    const auto& col_buf = T8_REGS().color_buffers[0];
    if (!col_buf || !col_buf.info.fast_clear) {
        return;
    }
    VideoCore::TextureCache::ImageDesc desc(col_buf, T8_LAST_CB_EXTENT(0));
    const auto image_id = texture_cache.FindImage(desc);
    const auto& image_view = texture_cache.FindRenderTarget(image_id, desc);
    if (!texture_cache.IsMetaCleared(col_buf.CmaskAddress(), col_buf.view.slice_start)) {
        return;
    }
    for (u32 slice = col_buf.view.slice_start; slice <= col_buf.view.slice_max; ++slice) {
        texture_cache.TouchMeta(col_buf.CmaskAddress(), slice, false);
    }
    auto& image = texture_cache.GetImage(image_id);
    const auto clear_value = LiverpoolToVK::ColorBufferClearValue(col_buf);

    ScopeMarkerBegin(fmt::format("EliminateFastClear:MRT={:#x}:M={:#x}", col_buf.Address(),
                                 col_buf.CmaskAddress()));
    image.Clear(clear_value, desc.view_info.range);
    ScopeMarkerEnd();
}

#ifdef T8_DRAW_PIPE
#include <cstdio>
extern "C" void me2_rlog_line(const char *s) __attribute__((weak));
void Rasterizer::RecordDraw(bool is_indexed, u32 index_offset, const GraphicsPipeline* pipeline) {
    static unsigned me2_draw_cnt = 0;
    const unsigned me2_draw_id = ++me2_draw_cnt;
    if (me2_draw_id <= 5 && me2_rlog_line) {
        char mb[80];
        std::snprintf(mb, sizeof mb, "ME2_DRAW #%u enter idx=%d", me2_draw_id, (int)is_indexed);
        me2_rlog_line(mb);
    }
    FlushPeriodically();
    Candidate115::Preparation preparation115{scheduler};
    T1285::Preparation snapshot_preparation;
    RENDERER_TRACE;

    scheduler.PopPendingOperationsCached();

    const auto& regs = T8_REGS();
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    u64 p1_prep_ticks = 0;
    u64 p1_bindres_ticks = 0;
    u64 p1_dyn_ticks = 0;
    const u64 p1_t_prep0 = T8::CpProf::ReadTicks();
#endif
#if ME1_ORBIS_RHI_B1_ACTIVE
    {
        const uint64_t t0 = T8::CpProf::ReadTicks();
        PrepareRenderState(pipeline);
        g_b2_quota.ticks_prep += T8::CpProf::ReadTicks() - t0;
    }
    {
        const uint64_t t0 = T8::CpProf::ReadTicks();
        const bool ok_res = BindResources(pipeline);
        g_b2_quota.ticks_bind_res += T8::CpProf::ReadTicks() - t0;
        if (!ok_res) {
            g_b2_quota.BreakRun();
            return;
        }
    }
#else
    PrepareRenderState(pipeline);
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    const u64 p1_t_prep1 = T8::CpProf::ReadTicks();
    p1_prep_ticks += p1_t_prep1 - p1_t_prep0;
    const u64 p1_t_br0 = p1_t_prep1;
#endif
    if (!BindResources(pipeline)) {
        return;
    }
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    p1_bindres_ticks += T8::CpProf::ReadTicks() - p1_t_br0;
#endif
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    const u64 p1_t_beg0 = T8::CpProf::ReadTicks();
#endif
    const auto state = BeginRendering(pipeline);
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    p1_prep_ticks += T8::CpProf::ReadTicks() - p1_t_beg0;
    const u64 p1_t_vb0 = T8::CpProf::ReadTicks();
#endif

#if ME1_ORBIS_RHI_B1_ACTIVE
    const uint64_t b2_vb_t0 = T8::CpProf::ReadTicks();
#endif
    buffer_cache.BindVertexBuffers(*pipeline, buffer_barriers);
#if ME1_ORBIS_RHI_B1_ACTIVE
    bool b1_active_draw = false;
    u64 b1_ib_addr = 0;
    u32 b1_index_count = 0;
    u32 b1_index_width = 0;
    if (is_indexed) {
        b1_active_draw = TryBindOrbisB1ActiveIndexBuffer(
            regs, pipeline, liverpool, buffer_cache, attachment_feedback_loop,
            b1_ib_addr, b1_index_count, b1_index_width);
        if (b1_active_draw) {
            const u32 b1_ib_bytes = b1_index_count * b1_index_width;
            const auto [vk_buffer, offset] =
                buffer_cache.ObtainBuffer(b1_ib_addr, b1_ib_bytes, false);
            const vk::IndexType b1_idx_type =
                (b1_index_width == 2u) ? vk::IndexType::eUint16 : vk::IndexType::eUint32;
            scheduler.CommandBuffer().bindIndexBuffer(vk_buffer->Handle(), offset, b1_idx_type);
        } else {
            buffer_cache.BindIndexBuffer(index_offset, buffer_barriers);
        }
    }
    g_b2_quota.ticks_vb_ib += T8::CpProf::ReadTicks() - b2_vb_t0;
#else
    if (is_indexed) {
        buffer_cache.BindIndexBuffer(index_offset, buffer_barriers);
    }
#endif

    {
        T8_CP_PROF_SCOPE(Draw_PipeBindRes);
#if ME1_ORBIS_RHI_B1_ACTIVE
        const uint64_t t0 = T8::CpProf::ReadTicks();
#endif
#ifdef ME1_CP_B2_BINDRES_SHADOW
        const u64 b2_sh_em_t0 = T8::CpProf::ReadTicks();
        pipeline->BindResources(set_writes, buffer_barriers, push_data);
        g_b2_bindres_shadow.RecordEmit(T8::CpProf::ReadTicks() - b2_sh_em_t0, b2_sh_true_hit);
#else
        pipeline->BindResources(set_writes, buffer_barriers, push_data);
#endif
#if ME1_ORBIS_RHI_B1_ACTIVE
        g_b2_quota.ticks_bind_res += T8::CpProf::ReadTicks() - t0;
#endif
    }
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    p1_bindres_ticks += T8::CpProf::ReadTicks() - p1_t_vb0;
#endif
    {
        T8_CP_PROF_SCOPE(Draw_UpdateDynState);
#if ME1_ORBIS_RHI_B1_ACTIVE
        const uint64_t t0 = T8::CpProf::ReadTicks();
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
        const u64 p1_t_dyn0 = T8::CpProf::ReadTicks();
#endif
        UpdateDynamicState(pipeline, is_indexed);
        if (me2_td_id <= 3 && me2_rlog_line) { char mb[80]; std::snprintf(mb, sizeof mb, "ME2_TD #%u after_dynamic", me2_td_id); me2_rlog_line(mb); }
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
        p1_dyn_ticks += T8::CpProf::ReadTicks() - p1_t_dyn0;
#endif
#if ME1_ORBIS_RHI_B1_ACTIVE
        g_b2_quota.ticks_dyn += T8::CpProf::ReadTicks() - t0;
#endif
    }
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    bool p1_native_executed = false;
    {
        const u64 p1_t_nat0 = T8::CpProf::ReadTicks();
        const auto& vs_info_p1 = pipeline->GetStage(Shader::LogicalStage::Vertex);
        const auto& fetch_shader_p1 = pipeline->GetFetchShader();
        const auto [p1_vertex_offset, p1_instance_offset] =
            GetDrawOffsets(regs, vs_info_p1, fetch_shader_p1);
        std::array<VideoCore::ImageId, AmdGpu::NUM_COLOR_BUFFERS> np_cb_ids{};
        for (u32 cb = 0; cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
            np_cb_ids[cb] = cb_descs[cb].first;
        }
#ifdef T8_OCCLUSION_QUERY
        const bool oq_active = T8::OcclusionQuery::HasPending(scheduler);
#else
        const bool oq_active = false;
#endif
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
        const u32 p1_dbcc = liverpool->regs.reg_array[DbCountControl];
#else
        const u32 p1_dbcc = 0u;
#endif
        p1_native_executed = g_native_pass_p1_active.TryExecuteDraw(
            this, instance, scheduler, texture_cache, buffer_cache, state,
            np_cb_ids, db_desc.first, !buffer_barriers.empty(), attachment_feedback_loop,
            oq_active, T487::Active(), p1_dbcc, regs, pipeline, is_indexed, index_offset,
            p1_vertex_offset, p1_instance_offset);
        const u64 p1_native_ticks = T8::CpProf::ReadTicks() - p1_t_nat0;
        if (p1_native_executed) {
            g_native_pass_p1_active.RecordCpPhaseTicks(
                p1_prep_ticks, p1_bindres_ticks, p1_dyn_ticks, p1_native_ticks);
            if (rs_cache.valid) {
                rs_cache.rp_gen = scheduler.GetRenderPassGen();
            }
            preparation115.Consumed(scheduler.CurrentTick());
            snapshot_preparation.Consumed(scheduler.CurrentTick());
        }
    }
    if (!p1_native_executed) {
#endif
    scheduler.BeginRendering(state);
    if (me2_td_id <= 3 && me2_rlog_line) { char mb[88]; std::snprintf(mb, sizeof mb, "ME2_TD #%u after_scheduler_begin_rendering", me2_td_id); me2_rlog_line(mb); }
#ifdef T8_OCCLUSION_QUERY
    T8::OcclusionQuery::OnBeginRendering(scheduler);
#endif
    if (rs_cache.valid) {
        rs_cache.rp_gen = scheduler.GetRenderPassGen();
    }
#if ME1_ORBIS_RHI_B1_ACTIVE
    g_b2_quota.RecordDraw(pipeline, rs_cache.valid, rs_cache.rt_gen, rs_cache.tc_epoch,
                          rs_cache.rp_gen, rs_cache.mrt_mask, rs_cache.color_samples,
                          buffer_barriers.size(), push_data, set_writes.size(),
                          scheduler.GetDynamicState(),
                          is_indexed && me1_orbis_b1_cp_last_matched &&
                              me1_orbis_b1_cp_last_matched() != 0u);
#endif
    if (T487::Active()) {
        const auto* ps = pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)];
        T487::Draw(ps ? ps->pgm_hash : 0);
    }

    const auto& vs_info = pipeline->GetStage(Shader::LogicalStage::Vertex);
    const auto& fetch_shader = pipeline->GetFetchShader();
    const auto [vertex_offset, instance_offset] = GetDrawOffsets(regs, vs_info, fetch_shader);

#if ME1_ORBIS_RHI_B1_ACTIVE
    (void)0;
#elif ME1_ORBIS_RHI_B1_SHADOW
    if (is_indexed && me1_orbis_b1_cp_validate_draw) {
        const bool is_index16 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16;
        const bool is_index32 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index32;
        const u32 index_width = is_index16 ? 2u : (is_index32 ? 4u : 0u);
        const VAddr ib_addr = regs.index_base_address.Address<VAddr>() + u64(index_offset) * index_width;
        const u32 prim_type = (regs.primitive_type == AmdGpu::PrimitiveType::TriangleList)
            ? 0u
            : (static_cast<u32>(regs.primitive_type) | 0x100u);
        const u32 prim_restart = scheduler.GetDynamicState().primitive_restart_enable ? 1u : 0u;
        Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> b1_attrs;
        Vulkan::VertexInputs<vk::VertexInputBindingDescription2EXT> b1_bindings;
        Vulkan::VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> b1_divisors;
        Vulkan::VertexInputs<AmdGpu::Buffer> b1_guest_buffers;
        pipeline->GetVertexInputs(b1_attrs, b1_bindings, b1_divisors, b1_guest_buffers,
                                  regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1);
        const u32 vb_count = static_cast<u32>(b1_guest_buffers.size());
        const u64 vb0_addr = vb_count > 0 ? b1_guest_buffers[0].base_address : 0ULL;
        const u32 vb0_stride = vb_count > 0 ? static_cast<u32>(b1_guest_buffers[0].GetStride()) : 0u;
        const u64 ib_bytes = u64(regs.num_indices) * index_width;
        u32 aliasing_or_gpu_mod = attachment_feedback_loop ? 1u : 0u;
        if (ib_bytes > 0 && (buffer_cache.IsRegionGpuModified(ib_addr, ib_bytes) ||
                             (T1285::enabled && !T1285::Untouched(ib_addr, ib_bytes)))) {
            aliasing_or_gpu_mod |= 2u;
        }
        u64 vb_min_addr = 0ULL;
        u64 vb_max_end = 0ULL;
        for (const auto& vb : b1_guest_buffers) {
            const u64 vb_addr = vb.base_address;
            const u64 vb_bytes = vb.GetSize();
            if (vb_addr != 0 && vb_bytes > 0) {
                if (vb_min_addr == 0ULL || vb_addr < vb_min_addr) {
                    vb_min_addr = vb_addr;
                }
                const u64 vb_end = vb_addr + vb_bytes;
                if (vb_end > vb_max_end) {
                    vb_max_end = vb_end;
                }
                if (buffer_cache.IsRegionGpuModified(vb_addr, vb_bytes) ||
                    (T1285::enabled && !T1285::Untouched(vb_addr, vb_bytes))) {
                    aliasing_or_gpu_mod |= 4u;
                }
            }
        }
        const u32 dbcc_active = ((liverpool->regs.reg_array[DbCountControl] & 1u) == 0u) ? 1u : 0u;
        if (me1_orbis_b1_cp_set_extra) {
            me1_orbis_b1_cp_set_extra(vb_min_addr, vb_max_end, dbcc_active);
        }
        me1_orbis_b1_cp_validate_draw(
            ib_addr, regs.num_indices, index_width, prim_type,
            regs.num_instances.NumInstances(), prim_restart, vb_count,
            vb0_addr, vb0_stride, static_cast<s32>(vertex_offset),
            static_cast<u32>(instance_offset), aliasing_or_gpu_mod,
            scheduler.CurrentTick());
    }
#endif

    const auto cmdbuf = scheduler.CommandBuffer();
    scheduler.BindGraphicsPipeline(pipeline->Handle());
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    if (s_occlusion) {
        s_occlusion->BeforeDraw(liverpool->regs.reg_array[DbCountControl]);
    }
#endif
#if ME1_PASS_MAP
    me1_pass_map_on_draw(((liverpool->regs.reg_array[0xA001u] & 1u) == 0u) ? 1u : 0u);
#endif

    if (is_indexed) {
        {
            T8_CP_PROF_SCOPE(Draw_VkCmdDraw);
#if ME1_ORBIS_RHI_B1_ACTIVE
            if (b1_active_draw) {
                cmdbuf.drawIndexed(b1_index_count, 1u, 0, 0, 0);
            } else {
                cmdbuf.drawIndexed(regs.num_indices, regs.num_instances.NumInstances(), 0,
                                   s32(vertex_offset), instance_offset);
            }
#else
            cmdbuf.drawIndexed(regs.num_indices, regs.num_instances.NumInstances(), 0,
                               s32(vertex_offset), instance_offset);
#endif
        }
        preparation115.Consumed(scheduler.CurrentTick());
        snapshot_preparation.Consumed(scheduler.CurrentTick());
    } else {
        {
            T8_CP_PROF_SCOPE(Draw_VkCmdDraw);
            cmdbuf.draw(regs.num_indices, regs.num_instances.NumInstances(), vertex_offset,
                        instance_offset);
        }
        preparation115.Consumed(scheduler.CurrentTick());
        snapshot_preparation.Consumed(scheduler.CurrentTick());
    }
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    Ue3BpActiveOnLeaderDraw(pipeline, regs, set_writes, push_data, is_indexed,
                            attachment_feedback_loop, s32(vertex_offset), instance_offset,
                            bound_images.data(), static_cast<uint32_t>(bound_images.size()));
    Ue3BpDynShadowOnDraw(pipeline, regs, set_writes, is_indexed, attachment_feedback_loop,
                         index_offset, s32(vertex_offset), instance_offset, bound_images.data(),
                         static_cast<uint32_t>(bound_images.size()));
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    }
#endif
    if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) T577Draw(scheduler,(pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)] ? pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)]->pgm_hash : 0));
    if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) t537_work(0);
    r0p_count(1,1); DebugState.IncDrawCall();
    T8::CpProf::RecordDraw();
#ifdef ME1_CP_DIFF_BENCH
    VideoCore::ImageId cp_ab_cb0_id{};
    u32 cp_ab_cb0_mip = 0;
    u32 cp_ab_cb0_slice = 0;
    u32 cp_ab_cb0_samples = 1;
    if (state.num_color_attachments > 0 && cb_descs[0].first) {
        cp_ab_cb0_id = cb_descs[0].first;
        if (g_cp_ab_last_cb0.image_id == cp_ab_cb0_id) {
            cp_ab_cb0_mip = g_cp_ab_last_cb0.mip;
            cp_ab_cb0_slice = g_cp_ab_last_cb0.slice;
            cp_ab_cb0_samples = g_cp_ab_last_cb0.samples;
        } else {
            cp_ab_cb0_mip = cb_descs[0].second.view_info.range.base.level;
            cp_ab_cb0_slice = cb_descs[0].second.view_info.range.base.layer;
            cp_ab_cb0_samples = pipeline->GetGraphicsKey().color_samples[0];
        }
        if (!scheduler.GetDynamicState().rasterizer_discard_enable &&
            cp_ab_cb0_samples == 1 &&
            regs.num_indices >= 3 && regs.num_instances.NumInstances() > 0) {
            g_cp_ab_rt_target = {cp_ab_cb0_id, cp_ab_cb0_mip, cp_ab_cb0_slice, cp_ab_cb0_samples};
        }
    }
    if (g_cp_ab_capture_b || g_cp_ab_record_a_hashes) {
        CpAbOp op{};
        op.kind = CpAbOpKind::Draw;
        op.graphics_pipeline = pipeline;
        op.graphics_key = pipeline->GetGraphicsKey();
        op.vk_pipeline = pipeline->Handle();
        op.render_state = state;
        op.dynamic_state = scheduler.GetDynamicState();
        op.push_data = push_data;
        CpAbCaptureSetWrites(op, set_writes);
        op.buffer_barriers = buffer_barriers;
        if (g_cp_ab_pending_vb.valid) {
            op.has_vb = true;
            op.vb_dyn_input = g_cp_ab_pending_vb.dyn_input;
            op.vb_buffers = g_cp_ab_pending_vb.buffers;
            op.vb_offsets = g_cp_ab_pending_vb.offsets;
            op.vb_sizes = g_cp_ab_pending_vb.sizes;
            op.vb_strides = g_cp_ab_pending_vb.strides;
        }
        if (g_cp_ab_pending_ib.valid) {
            op.has_ib = true;
            op.ib_buffer = g_cp_ab_pending_ib.buffer;
            op.ib_offset = g_cp_ab_pending_ib.offset;
            op.ib_index_type = g_cp_ab_pending_ib.index_type;
        }
        op.db_count_control = liverpool->regs.reg_array[DbCountControl];
        op.is_indexed = is_indexed;
        op.num_indices = regs.num_indices;
        op.num_instances = regs.num_instances.NumInstances();
        op.vertex_offset = s32(vertex_offset);
        op.instance_offset = instance_offset;
        op.cb0_image_id = cp_ab_cb0_id;
        op.cb0_mip = cp_ab_cb0_mip;
        op.cb0_slice = cp_ab_cb0_slice;
        op.cb0_samples = cp_ab_cb0_samples;
        CpAbRecordCapturedOp(std::move(op));
    }
    g_cp_ab_pending_vb.valid = false;
    g_cp_ab_pending_ib.valid = false;
#endif

    ResetBindings();
}
#endif

extern "C" void me2_rlog_line(const char *s) __attribute__((weak));
static thread_local bool g_me2_has_null_vs_guest_buf = false;
void Rasterizer::Draw(bool is_indexed, u32 index_offset) {
    static unsigned me2_top_draw = 0;
    const unsigned me2_td_id = ++me2_top_draw;
    if (me2_td_id <= 5 && me2_rlog_line) {
        char mb[80];
        std::snprintf(mb, sizeof mb, "ME2_TOP_DRAW #%u idx=%d", me2_td_id, (int)is_indexed);
        me2_rlog_line(mb);
    }
    T8_CP_PROF_SCOPE(Rasterizer_Draw);
#ifdef LIFT_PC_SAMPLER
    DrawRepeatSample repeat_sample;
#endif
    g_t8_draws.fetch_add(1, std::memory_order_relaxed);
#if ME1_ORBIS_RHI_B1_ACTIVE
    ++g_b2_quota.draws;
#endif
#ifdef T8_DRAW_PIPE
    if (draw_pipe) {
        T8::Profile::CpScope pm4_timer{T8::Profile::cp_pm4_ns};
#if ME1_ORBIS_RHI_B1_ACTIVE
        {
            const uint64_t t0 = T8::CpProf::ReadTicks();
            const bool keep = FilterDraw();
            g_b2_quota.ticks_filter += T8::CpProf::ReadTicks() - t0;
            if (!keep) {
                g_b2_quota.BreakRun();
                return;
            }
        }
        const GraphicsPipeline* pipeline = nullptr;
        {
            const uint64_t t0 = T8::CpProf::ReadTicks();
            pipeline = pipeline_cache.GetGraphicsPipeline();
            g_b2_quota.ticks_pipe += T8::CpProf::ReadTicks() - t0;
        }
#else
        if (!FilterDraw()) {
            return;
        }
        const GraphicsPipeline* pipeline = pipeline_cache.GetGraphicsPipeline();
#endif
#ifdef LIFT_PC_SAMPLER
        repeat_sample.pipeline = pipeline;
        repeat_sample.SampleStages();
#endif
        if (!pipeline) {
#if ME1_ORBIS_RHI_B1_ACTIVE
            g_b2_quota.BreakRun();
#endif
            return;
        }
        if (PostDraw(is_indexed, index_offset, pipeline)) {
            return;
        }
        DrainDrawPipe(DrawPipe::ReasonDraw);
        RecordDraw(is_indexed, index_offset, pipeline);
        return;
    }
#endif
    FlushPeriodically();
    Candidate115::Preparation preparation115{scheduler};
    T1285::Preparation snapshot_preparation;
    T8::Profile::CpScope pm4_timer{T8::Profile::cp_pm4_ns};
    RENDERER_TRACE;

    scheduler.PopPendingOperationsCached();

#if ME1_ORBIS_RHI_B1_ACTIVE
    {
        const uint64_t t0 = T8::CpProf::ReadTicks();
        const bool keep = FilterDraw();
        g_b2_quota.ticks_filter += T8::CpProf::ReadTicks() - t0;
        if (!keep) {
            g_b2_quota.BreakRun();
            return;
        }
    }

    const auto& regs = T8_REGS();
    const GraphicsPipeline* pipeline = nullptr;
    {
        const uint64_t t0 = T8::CpProf::ReadTicks();
        pipeline = pipeline_cache.GetGraphicsPipeline();
        g_b2_quota.ticks_pipe += T8::CpProf::ReadTicks() - t0;
    }
#else
    if (!FilterDraw()) {
        return;
    }

    const auto& regs = T8_REGS();
    const GraphicsPipeline* pipeline = pipeline_cache.GetGraphicsPipeline();
#endif
#ifdef LIFT_PC_SAMPLER
    repeat_sample.pipeline = pipeline;
    repeat_sample.SampleStages();
#endif
    if (!pipeline) {
#if ME1_ORBIS_RHI_B1_ACTIVE
        g_b2_quota.BreakRun();
#endif
        return;
    }
#ifdef ME1_CP_B2_BINDRES_SHADOW
    g_b2_bindres_shadow.RecordPipePtr(pipeline);
    bool b2_sh_eligible = false;
    bool b2_sh_pred_hit = false;
    B2BindresShadowKey b2_sh_key{};
    g_b2_bindres_shadow.PrepareCheck(
        pipeline, T8_RT_GEN(), scheduler.GetRenderPassGen(), texture_cache.GetEpoch(),
        me1_bc_handle_epoch(), regs, b2_sh_eligible, b2_sh_pred_hit, b2_sh_key);
#endif

#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    u64 p1_prep_ticks = 0;
    u64 p1_bindres_ticks = 0;
    u64 p1_dyn_ticks = 0;
    const u64 p1_t_prep0 = T8::CpProf::ReadTicks();
#endif
#if ME1_ORBIS_RHI_B1_ACTIVE
    {
        const uint64_t t0 = T8::CpProf::ReadTicks();
        CP_UPSTREAM_MEASURE(DrawPrepareState, PrepareRenderState(pipeline));
        g_b2_quota.ticks_prep += T8::CpProf::ReadTicks() - t0;
    }
    {
        const uint64_t t0 = T8::CpProf::ReadTicks();
        const bool ok_res = BindResources(pipeline);
        g_b2_quota.ticks_bind_res += T8::CpProf::ReadTicks() - t0;
        if (!ok_res) {
            g_b2_quota.BreakRun();
            return;
        }
    }
#else
    CP_UPSTREAM_MEASURE(DrawPrepareState, PrepareRenderState(pipeline));
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    const u64 p1_t_prep1 = T8::CpProf::ReadTicks();
    p1_prep_ticks += p1_t_prep1 - p1_t_prep0;
    const u64 p1_t_br0 = p1_t_prep1;
#endif
#ifdef ME1_CP_B2_BINDRES_SHADOW
    const u64 b2_sh_res_t0 = T8::CpProf::ReadTicks();
    const bool b2_sh_ok_res = BindResources(pipeline);
    const u64 b2_sh_res_dt = T8::CpProf::ReadTicks() - b2_sh_res_t0;
    if (!b2_sh_ok_res) {
        g_b2_bindres_shadow.Invalidate();
        return;
    }
    const bool b2_sh_true_hit = g_b2_bindres_shadow.AfterResolve(
        b2_sh_eligible, b2_sh_pred_hit, b2_sh_key, set_writes, push_data,
        buffer_barriers.empty(), b2_sh_res_dt);
#else
    if (!BindResources(pipeline)) {
        return;
    }
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    p1_bindres_ticks += T8::CpProf::ReadTicks() - p1_t_br0;
#endif
#endif
    if (me2_td_id <= 3 && me2_rlog_line) {
        char mb[80];
        std::snprintf(mb, sizeof mb, "ME2_TD #%u after_bindres", me2_td_id);
        me2_rlog_line(mb);
    }
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    const u64 p1_t_beg0 = T8::CpProf::ReadTicks();
#endif
    const auto state = BeginRendering(pipeline);
    if (me2_td_id <= 3 && me2_rlog_line) {
        char mb[80];
        std::snprintf(mb, sizeof mb, "ME2_TD #%u after_begin_rendering", me2_td_id);
        me2_rlog_line(mb);
    }
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    p1_prep_ticks += T8::CpProf::ReadTicks() - p1_t_beg0;
    const u64 p1_t_vb0 = T8::CpProf::ReadTicks();
#endif

#if ME1_ORBIS_RHI_B1_ACTIVE
    const uint64_t b2_vb_t0 = T8::CpProf::ReadTicks();
#endif
    buffer_cache.BindVertexBuffers(*pipeline, buffer_barriers);
#if ME1_ORBIS_RHI_B1_ACTIVE
    bool b1_active_draw = false;
    u64 b1_ib_addr = 0;
    u32 b1_index_count = 0;
    u32 b1_index_width = 0;
    if (is_indexed) {
        b1_active_draw = TryBindOrbisB1ActiveIndexBuffer(
            regs, pipeline, liverpool, buffer_cache, attachment_feedback_loop,
            b1_ib_addr, b1_index_count, b1_index_width);
        if (b1_active_draw) {
            const u32 b1_ib_bytes = b1_index_count * b1_index_width;
            const auto [vk_buffer, offset] =
                buffer_cache.ObtainBuffer(b1_ib_addr, b1_ib_bytes, false);
            const vk::IndexType b1_idx_type =
                (b1_index_width == 2u) ? vk::IndexType::eUint16 : vk::IndexType::eUint32;
            scheduler.CommandBuffer().bindIndexBuffer(vk_buffer->Handle(), offset, b1_idx_type);
        } else {
            buffer_cache.BindIndexBuffer(index_offset, buffer_barriers);
        }
    }
    g_b2_quota.ticks_vb_ib += T8::CpProf::ReadTicks() - b2_vb_t0;
#else
    if (is_indexed) {
        buffer_cache.BindIndexBuffer(index_offset, buffer_barriers);
    }
#endif

    {
        if (me2_td_id <= 3 && me2_rlog_line) {
            char mb[80];
            std::snprintf(mb, sizeof mb, "ME2_TD #%u after_vb", me2_td_id);
            me2_rlog_line(mb);
        }
        T8_CP_PROF_SCOPE(Draw_PipeBindRes);
#if ME1_ORBIS_RHI_B1_ACTIVE
        const uint64_t t0 = T8::CpProf::ReadTicks();
#endif
        pipeline->BindResources(set_writes, buffer_barriers, push_data);
        if (me2_td_id <= 3 && me2_rlog_line) {
            char mb[80];
            std::snprintf(mb, sizeof mb, "ME2_TD #%u after_pipe_bindres", me2_td_id);
            me2_rlog_line(mb);
        }
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
        if (g_ue3_bp_shadow.HasPendingToken()) {
            const uint32_t slot_idx = g_ue3_bp_shadow.pending_slot_idx;
            const me1::Ue3BpShadowSlot* slot =
                (g_ue3_bp_shadow.pending_ordinal > 0u &&
                 slot_idx != me1::Ue3BpShadowState::kSlotNone &&
                 ue3_bp_shadow_acquire_slot)
                    ? ue3_bp_shadow_acquire_slot(slot_idx)
                    : nullptr;
            if (g_ue3_bp_shadow.pending_ordinal > 0u) {
                const auto cp_draw =
                    Ue3BpShadowBuildCpDraw(pipeline, regs, memory, is_indexed, index_offset);
                const uint64_t prev_vb_mis = g_ue3_bp_shadow.vb_mis;
                const uint64_t prev_cb_vs_mis = g_ue3_bp_shadow.cb_vs_mis;
                const uint64_t prev_cb_ps_mis = g_ue3_bp_shadow.cb_ps_mis;
                const uint8_t* cb_blob =
                    ue3_bp_shadow_get_cb_blob ? ue3_bp_shadow_get_cb_blob() : nullptr;
                g_ue3_bp_shadow.OnDraw(Ue3BpShadowBuildKey(pipeline, regs, set_writes), slot,
                                       &cp_draw, cb_blob);
                Ue3BpShadowLogDiagIfNeeded(slot, cp_draw, prev_vb_mis, prev_cb_vs_mis,
                                           prev_cb_ps_mis);
            } else {
                g_ue3_bp_shadow.OnDraw(Ue3BpShadowBuildKey(pipeline, regs, set_writes));
            }
            if (slot != nullptr && ue3_bp_shadow_release_slot) {
                ue3_bp_shadow_release_slot(slot_idx);
            }
        }
#endif
#if ME1_ORBIS_RHI_B1_ACTIVE
        g_b2_quota.ticks_bind_res += T8::CpProf::ReadTicks() - t0;
#endif
    }
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    p1_bindres_ticks += T8::CpProf::ReadTicks() - p1_t_vb0;
#endif
    {
        T8_CP_PROF_SCOPE(Draw_UpdateDynState);
#if ME1_ORBIS_RHI_B1_ACTIVE
        const uint64_t t0 = T8::CpProf::ReadTicks();
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
        const u64 p1_t_dyn0 = T8::CpProf::ReadTicks();
#endif
        UpdateDynamicState(pipeline, is_indexed);
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
        p1_dyn_ticks += T8::CpProf::ReadTicks() - p1_t_dyn0;
#endif
#if ME1_ORBIS_RHI_B1_ACTIVE
        g_b2_quota.ticks_dyn += T8::CpProf::ReadTicks() - t0;
#endif
    }
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    bool p1_native_executed = false;
    {
        const u64 p1_t_nat0 = T8::CpProf::ReadTicks();
        const auto& vs_info_p1 = pipeline->GetStage(Shader::LogicalStage::Vertex);
        const auto& fetch_shader_p1 = pipeline->GetFetchShader();
        const auto [p1_vertex_offset, p1_instance_offset] =
            GetDrawOffsets(regs, vs_info_p1, fetch_shader_p1);
        std::array<VideoCore::ImageId, AmdGpu::NUM_COLOR_BUFFERS> np_cb_ids{};
        for (u32 cb = 0; cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
            np_cb_ids[cb] = cb_descs[cb].first;
        }
#ifdef T8_OCCLUSION_QUERY
        const bool oq_active = T8::OcclusionQuery::HasPending(scheduler);
#else
        const bool oq_active = false;
#endif
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
        const u32 p1_dbcc = liverpool->regs.reg_array[DbCountControl];
#else
        const u32 p1_dbcc = 0u;
#endif
        p1_native_executed = g_native_pass_p1_active.TryExecuteDraw(
            this, instance, scheduler, texture_cache, buffer_cache, state,
            np_cb_ids, db_desc.first, !buffer_barriers.empty(), attachment_feedback_loop,
            oq_active, T487::Active(), p1_dbcc, regs, pipeline, is_indexed, index_offset,
            p1_vertex_offset, p1_instance_offset);
        const u64 p1_native_ticks = T8::CpProf::ReadTicks() - p1_t_nat0;
        if (p1_native_executed) {
            g_native_pass_p1_active.RecordCpPhaseTicks(
                p1_prep_ticks, p1_bindres_ticks, p1_dyn_ticks, p1_native_ticks);
            if (rs_cache.valid) {
                rs_cache.rp_gen = scheduler.GetRenderPassGen();
            }
            preparation115.Consumed(scheduler.CurrentTick());
            snapshot_preparation.Consumed(scheduler.CurrentTick());
        }
    }
    if (!p1_native_executed) {
#endif
    scheduler.BeginRendering(state);
#ifdef T8_OCCLUSION_QUERY
    T8::OcclusionQuery::OnBeginRendering(scheduler);
#endif
    if (rs_cache.valid) {
        rs_cache.rp_gen = scheduler.GetRenderPassGen();
    }
#if ME1_ORBIS_RHI_B1_ACTIVE
    g_b2_quota.RecordDraw(pipeline, rs_cache.valid, rs_cache.rt_gen, rs_cache.tc_epoch,
                          rs_cache.rp_gen, rs_cache.mrt_mask, rs_cache.color_samples,
                          buffer_barriers.size(), push_data, set_writes.size(),
                          scheduler.GetDynamicState(),
                          is_indexed && me1_orbis_b1_cp_last_matched &&
                              me1_orbis_b1_cp_last_matched() != 0u);
#endif
    if (T487::Active()) {
        const auto* ps = pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)];
        T487::Draw(ps ? ps->pgm_hash : 0);
    }

    const auto& vs_info = pipeline->GetStage(Shader::LogicalStage::Vertex);
    const auto& fetch_shader = pipeline->GetFetchShader();
    const auto [vertex_offset, instance_offset] = GetDrawOffsets(regs, vs_info, fetch_shader);

#if ME1_ORBIS_RHI_B1_ACTIVE
    (void)0;
#elif ME1_ORBIS_RHI_B1_SHADOW
    if (is_indexed && me1_orbis_b1_cp_validate_draw) {
        const bool is_index16 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16;
        const bool is_index32 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index32;
        const u32 index_width = is_index16 ? 2u : (is_index32 ? 4u : 0u);
        const VAddr ib_addr = regs.index_base_address.Address<VAddr>() + u64(index_offset) * index_width;
        const u32 prim_type = (regs.primitive_type == AmdGpu::PrimitiveType::TriangleList)
            ? 0u
            : (static_cast<u32>(regs.primitive_type) | 0x100u);
        const u32 prim_restart = scheduler.GetDynamicState().primitive_restart_enable ? 1u : 0u;
        Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> b1_attrs;
        Vulkan::VertexInputs<vk::VertexInputBindingDescription2EXT> b1_bindings;
        Vulkan::VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> b1_divisors;
        Vulkan::VertexInputs<AmdGpu::Buffer> b1_guest_buffers;
        pipeline->GetVertexInputs(b1_attrs, b1_bindings, b1_divisors, b1_guest_buffers,
                                  regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1);
        const u32 vb_count = static_cast<u32>(b1_guest_buffers.size());
        const u64 vb0_addr = vb_count > 0 ? b1_guest_buffers[0].base_address : 0ULL;
        const u32 vb0_stride = vb_count > 0 ? static_cast<u32>(b1_guest_buffers[0].GetStride()) : 0u;
        const u64 ib_bytes = u64(regs.num_indices) * index_width;
        u32 aliasing_or_gpu_mod = attachment_feedback_loop ? 1u : 0u;
        if (ib_bytes > 0 && (buffer_cache.IsRegionGpuModified(ib_addr, ib_bytes) ||
                             (T1285::enabled && !T1285::Untouched(ib_addr, ib_bytes)))) {
            aliasing_or_gpu_mod |= 2u;
        }
        u64 vb_min_addr = 0ULL;
        u64 vb_max_end = 0ULL;
        for (const auto& vb : b1_guest_buffers) {
            const u64 vb_addr = vb.base_address;
            const u64 vb_bytes = vb.GetSize();
            if (vb_addr != 0 && vb_bytes > 0) {
                if (vb_min_addr == 0ULL || vb_addr < vb_min_addr) {
                    vb_min_addr = vb_addr;
                }
                const u64 vb_end = vb_addr + vb_bytes;
                if (vb_end > vb_max_end) {
                    vb_max_end = vb_end;
                }
                if (buffer_cache.IsRegionGpuModified(vb_addr, vb_bytes) ||
                    (T1285::enabled && !T1285::Untouched(vb_addr, vb_bytes))) {
                    aliasing_or_gpu_mod |= 4u;
                }
            }
        }
        const u32 dbcc_active = ((liverpool->regs.reg_array[DbCountControl] & 1u) == 0u) ? 1u : 0u;
        if (me1_orbis_b1_cp_set_extra) {
            me1_orbis_b1_cp_set_extra(vb_min_addr, vb_max_end, dbcc_active);
        }
        me1_orbis_b1_cp_validate_draw(
            ib_addr, regs.num_indices, index_width, prim_type,
            regs.num_instances.NumInstances(), prim_restart, vb_count,
            vb0_addr, vb0_stride, static_cast<s32>(vertex_offset),
            static_cast<u32>(instance_offset), aliasing_or_gpu_mod,
            scheduler.CurrentTick());
    }
#endif

    const auto cmdbuf = scheduler.CommandBuffer();
    CP_UPSTREAM_MEASURE(DrawBindPipeline, scheduler.BindGraphicsPipeline(pipeline->Handle()));
    if (me2_td_id <= 3 && me2_rlog_line) { char mb[80]; std::snprintf(mb, sizeof mb, "ME2_TD #%u after_bind_pipeline", me2_td_id); me2_rlog_line(mb); }
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    if (s_occlusion) {
        s_occlusion->BeforeDraw(liverpool->regs.reg_array[DbCountControl]);
    }
#endif
#if ME1_NATIVE_PASS_SHADOW && NATIVE_PASS_CORE_ENABLED
    {
        std::array<VideoCore::ImageId, AmdGpu::NUM_COLOR_BUFFERS> np_cb_ids{};
        for (u32 cb = 0; cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
            np_cb_ids[cb] = cb_descs[cb].first;
        }
        g_native_pass_shadow.OnDraw(this, instance, scheduler, texture_cache, buffer_cache, state,
                                    np_cb_ids, db_desc.first, !buffer_barriers.empty(),
                                    regs, pipeline, is_indexed, index_offset, vertex_offset,
                                    instance_offset);
    }
#endif
#if ME1_PASS_MAP
    me1_pass_map_on_draw(((liverpool->regs.reg_array[0xA001u] & 1u) == 0u) ? 1u : 0u);
#endif

    bool me2_pf_logged = false;
    {
        static uintptr_t me2_seen_pipes[64]{};
        static unsigned me2_seen_n = 0;
        const uintptr_t pv = reinterpret_cast<uintptr_t>(static_cast<VkPipeline>(pipeline->Handle()));
        bool seen = false;
        for (unsigned si = 0; si < me2_seen_n; ++si) {
            if (me2_seen_pipes[si] == pv) { seen = true; break; }
        }
        if (!seen && me2_seen_n < 64 && me2_rlog_line) {
            me2_seen_pipes[me2_seen_n++] = pv;
            me2_pf_logged = true;
            const auto& k = pipeline->GetGraphicsKey();
            char pb[220];
            std::snprintf(pb, sizeof pb,
                "ME2_PIPE_FIRST #%u td=%u pipe=%llx hvs=%llx hfs=%llx idx=%d v=%u inst=%u prim=%u nca=%u zf=%u sf=%u",
                me2_seen_n, me2_td_id, (unsigned long long)pv,
                (unsigned long long)k.stage_hashes[u32(Shader::LogicalStage::Vertex)],
                (unsigned long long)k.stage_hashes[u32(Shader::LogicalStage::Fragment)],
                (int)is_indexed, regs.num_indices, regs.num_instances.NumInstances(),
                (unsigned)k.prim_type, (unsigned)k.num_color_attachments,
                (unsigned)k.z_format, (unsigned)k.stencil_format);
            me2_rlog_line(pb);
            for (size_t wi = 0; wi < set_writes.size() && wi < 8; ++wi) {
                const auto& w = set_writes[wi];
                const unsigned long long h = w.pBufferInfo
                    ? (unsigned long long)reinterpret_cast<uintptr_t>(static_cast<VkBuffer>(w.pBufferInfo->buffer))
                    : (w.pImageInfo
                        ? (unsigned long long)reinterpret_cast<uintptr_t>(static_cast<VkImageView>(w.pImageInfo->imageView))
                        : 0ULL);
                std::snprintf(pb, sizeof pb, "  ME2_PF_SW[%zu] b=%u t=%u h=%llx ng=%d", wi, w.dstBinding, (unsigned)w.descriptorType, h, (int)g_me2_has_null_vs_guest_buf);
                me2_rlog_line(pb);
            }
        }
    }
    bool me2_skip_null_vs = false;
#ifdef LIFT_PROFILE_ME2
    (void)g_me2_has_null_vs_guest_buf;
#endif
    if (is_indexed) {
        if (me2_td_id <= 3 && me2_rlog_line) { char mb[80]; std::snprintf(mb, sizeof mb, "ME2_TD #%u before_draw_indexed", me2_td_id); me2_rlog_line(mb); }
        if (!me2_skip_null_vs) {
            T8_CP_PROF_SCOPE(Draw_VkCmdDraw);
#if ME1_ORBIS_RHI_B1_ACTIVE
            if (b1_active_draw) {
                cmdbuf.drawIndexed(b1_index_count, 1u, 0, 0, 0);
            } else {
                cmdbuf.drawIndexed(regs.num_indices, regs.num_instances.NumInstances(), 0,
                                   s32(vertex_offset), instance_offset);
            }
#else
            cmdbuf.drawIndexed(regs.num_indices, regs.num_instances.NumInstances(), 0,
                               s32(vertex_offset), instance_offset);
#endif
        }
        if (me2_pf_logged && me2_rlog_line) { me2_rlog_line("ME2_PIPE_FIRST_OK idx=1"); }
        if (me2_td_id <= 3 && me2_rlog_line) { char mb[80]; std::snprintf(mb, sizeof mb, "ME2_TD #%u after_draw_indexed", me2_td_id); me2_rlog_line(mb); }
    preparation115.Consumed(scheduler.CurrentTick());
        snapshot_preparation.Consumed(scheduler.CurrentTick());
    } else {
        if (me2_td_id <= 5 && me2_rlog_line) {
            const auto& k = pipeline->GetGraphicsKey();
            const auto& ds = scheduler.GetDynamicState();
            char mb[320];
            std::snprintf(mb, sizeof mb,
                "ME2_TD #%u before_draw cmd=%llx pipe=%llx v=%u inst=%u fv=%u fi=%u "
                "prim=%u poly=%u clip=%u prov=%u dclip=%u dclamp=%u pcp=%u "
                "nca=%u mrt=%x cbm=%x lop=%u ns=%u ds=%u cs0=%u zf=%u sf=%u wm0=%x "
                "cb0f=%u cb0n=%u bl0=%u st_nca=%u st_w=%u st_h=%u st_d=%d st_s=%d "
                "dtest=%d stest=%d db=%d pr=%d rk=%d",
                me2_td_id,
                (unsigned long long)reinterpret_cast<uintptr_t>(static_cast<VkCommandBuffer>(cmdbuf)),
                (unsigned long long)reinterpret_cast<uintptr_t>(static_cast<VkPipeline>(pipeline->Handle())),
                regs.num_indices, regs.num_instances.NumInstances(), vertex_offset, instance_offset,
                (unsigned)k.prim_type, (unsigned)k.polygon_mode, (unsigned)k.clip_space,
                (unsigned)k.provoking_vtx_last, (unsigned)k.depth_clip_enable,
                (unsigned)k.depth_clamp_enable, (unsigned)k.patch_control_points,
                (unsigned)k.num_color_attachments, (unsigned)k.mrt_mask,
                (unsigned)k.cb_shader_mask.raw, (unsigned)k.logic_op,
                (unsigned)k.num_samples, (unsigned)k.depth_samples, (unsigned)k.color_samples[0],
                (unsigned)k.z_format, (unsigned)k.stencil_format, (unsigned)static_cast<u32>(k.write_masks[0]),
                (unsigned)k.color_buffers[0].data_format, (unsigned)k.color_buffers[0].num_format,
                (unsigned)k.blend_controls[0].enable,
                (unsigned)state.num_color_attachments, (unsigned)state.width, (unsigned)state.height,
                (int)state.depth_stencil_attachment.has_depth, (int)state.depth_stencil_attachment.has_stencil,
                (int)ds.depth_test_enabled, (int)ds.stencil_test_enabled,
                (int)ds.depth_bounds_test_enabled, (int)ds.primitive_restart_enable,
                (int)ds.rasterizer_discard_enable);
            me2_rlog_line(mb);
            u32 bc0_raw = 0;
            std::memcpy(&bc0_raw, &k.blend_controls[0], sizeof bc0_raw);
            std::snprintf(mb, sizeof mb,
                "ME2_TD #%u extra hvs=%llx hfs=%llx bc0=%08x cull=%u ff=%u dbias=%d lw=%.1f "
                "iv0=%llx vbf0=%u vbf1=%u vp=%.0f,%.0f,%.0fx%.0f sc=%d,%d,%ux%u",
                me2_td_id,
                (unsigned long long)k.stage_hashes[u32(Shader::LogicalStage::Vertex)],
                (unsigned long long)k.stage_hashes[u32(Shader::LogicalStage::Fragment)],
                bc0_raw,
                (unsigned)static_cast<u32>(ds.cull_mode), (unsigned)ds.front_face,
                (int)ds.depth_bias_enabled, ds.line_width,
                (unsigned long long)reinterpret_cast<uintptr_t>(static_cast<VkImageView>(state.color_attachments[0].image_view)),
                (unsigned)static_cast<u32>(k.vertex_buffer_formats[0]),
                (unsigned)static_cast<u32>(k.vertex_buffer_formats[1]),
                ds.viewports.empty() ? -1.f : ds.viewports[0].x,
                ds.viewports.empty() ? -1.f : ds.viewports[0].y,
                ds.viewports.empty() ? -1.f : ds.viewports[0].width,
                ds.viewports.empty() ? -1.f : ds.viewports[0].height,
                ds.scissors.empty() ? -1 : ds.scissors[0].offset.x,
                ds.scissors.empty() ? -1 : ds.scissors[0].offset.y,
                ds.scissors.empty() ? 0u : ds.scissors[0].extent.width,
                ds.scissors.empty() ? 0u : ds.scissors[0].extent.height);
            me2_rlog_line(mb);
            const auto& vs_s = pipeline->GetStage(Shader::LogicalStage::Vertex);
            const auto& fs_s = pipeline->GetStage(Shader::LogicalStage::Fragment);
            std::snprintf(mb, sizeof mb,
                "ME2_TD #%u binds sw=%zu bb=%zu vs_b=%zu vs_i=%zu vs_s=%zu fs_b=%zu fs_i=%zu fs_s=%zu",
                me2_td_id, set_writes.size(), buffer_barriers.size(),
                vs_s.buffers.size(), vs_s.images.size(), vs_s.samplers.size(),
                fs_s.buffers.size(), fs_s.images.size(), fs_s.samplers.size());
            me2_rlog_line(mb);
            if (me2_td_id <= 3) {
                for (size_t wi = 0; wi < set_writes.size() && wi < 8; ++wi) {
                    const auto& w = set_writes[wi];
                    if (w.pBufferInfo) {
                        std::snprintf(mb, sizeof mb, "ME2_TD #%u sw[%zu] b=%u t=%u buf=%llx off=%llu rng=%llu",
                            me2_td_id, wi, w.dstBinding, (unsigned)w.descriptorType,
                            (unsigned long long)reinterpret_cast<uintptr_t>(static_cast<VkBuffer>(w.pBufferInfo->buffer)),
                            (unsigned long long)w.pBufferInfo->offset,
                            (unsigned long long)w.pBufferInfo->range);
                    } else if (w.pImageInfo) {
                        std::snprintf(mb, sizeof mb, "ME2_TD #%u sw[%zu] b=%u t=%u iv=%llx samp=%llx lay=%u",
                            me2_td_id, wi, w.dstBinding, (unsigned)w.descriptorType,
                            (unsigned long long)reinterpret_cast<uintptr_t>(static_cast<VkImageView>(w.pImageInfo->imageView)),
                            (unsigned long long)reinterpret_cast<uintptr_t>(static_cast<VkSampler>(w.pImageInfo->sampler)),
                            (unsigned)w.pImageInfo->imageLayout);
                    } else {
                        std::snprintf(mb, sizeof mb, "ME2_TD #%u sw[%zu] b=%u t=%u null",
                            me2_td_id, wi, w.dstBinding, (unsigned)w.descriptorType);
                    }
                    me2_rlog_line(mb);
                }
            }
        }
        if (!me2_skip_null_vs) {
            T8_CP_PROF_SCOPE(Draw_VkCmdDraw);
            cmdbuf.draw(regs.num_indices, regs.num_instances.NumInstances(), vertex_offset,
                        instance_offset);
        }
        if (me2_pf_logged && me2_rlog_line) { me2_rlog_line("ME2_PIPE_FIRST_OK idx=0"); }
        if (me2_td_id <= 5 && me2_rlog_line) { char mb[80]; std::snprintf(mb, sizeof mb, "ME2_TD #%u after_draw", me2_td_id); me2_rlog_line(mb); }
        if ((me2_td_id == 10 || me2_td_id == 50 || me2_td_id == 100 || me2_td_id == 500 || me2_td_id == 1000) && me2_rlog_line) {
            char mb[80]; std::snprintf(mb, sizeof mb, "ME2_TOP_DRAW_MILESTONE #%u", me2_td_id); me2_rlog_line(mb);
        }
    preparation115.Consumed(scheduler.CurrentTick());
        snapshot_preparation.Consumed(scheduler.CurrentTick());
    }
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    Ue3BpActiveOnLeaderDraw(pipeline, regs, set_writes, push_data, is_indexed,
                            attachment_feedback_loop, s32(vertex_offset), instance_offset,
                            bound_images.data(), static_cast<uint32_t>(bound_images.size()));
    Ue3BpDynShadowOnDraw(pipeline, regs, set_writes, is_indexed, attachment_feedback_loop,
                         index_offset, s32(vertex_offset), instance_offset, bound_images.data(),
                         static_cast<uint32_t>(bound_images.size()));
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    }
#endif
    if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) T577Draw(scheduler,(pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)] ? pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)]->pgm_hash : 0));
    if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) t537_work(0);
    r0p_count(1,1); DebugState.IncDrawCall();
    T8::CpProf::RecordDraw();
#ifdef ME1_CP_DIFF_BENCH
    VideoCore::ImageId cp_ab_cb0_id{};
    u32 cp_ab_cb0_mip = 0;
    u32 cp_ab_cb0_slice = 0;
    u32 cp_ab_cb0_samples = 1;
    if (state.num_color_attachments > 0 && cb_descs[0].first) {
        cp_ab_cb0_id = cb_descs[0].first;
        if (g_cp_ab_last_cb0.image_id == cp_ab_cb0_id) {
            cp_ab_cb0_mip = g_cp_ab_last_cb0.mip;
            cp_ab_cb0_slice = g_cp_ab_last_cb0.slice;
            cp_ab_cb0_samples = g_cp_ab_last_cb0.samples;
        } else {
            cp_ab_cb0_mip = cb_descs[0].second.view_info.range.base.level;
            cp_ab_cb0_slice = cb_descs[0].second.view_info.range.base.layer;
            cp_ab_cb0_samples = pipeline->GetGraphicsKey().color_samples[0];
        }
        if (!scheduler.GetDynamicState().rasterizer_discard_enable &&
            cp_ab_cb0_samples == 1 &&
            regs.num_indices >= 3 && regs.num_instances.NumInstances() > 0) {
            g_cp_ab_rt_target = {cp_ab_cb0_id, cp_ab_cb0_mip, cp_ab_cb0_slice, cp_ab_cb0_samples};
        }
    }
    if (g_cp_ab_capture_b || g_cp_ab_record_a_hashes) {
        CpAbOp op{};
        op.kind = CpAbOpKind::Draw;
        op.graphics_pipeline = pipeline;
        op.graphics_key = pipeline->GetGraphicsKey();
        op.vk_pipeline = pipeline->Handle();
        op.render_state = state;
        op.dynamic_state = scheduler.GetDynamicState();
        op.push_data = push_data;
        CpAbCaptureSetWrites(op, set_writes);
        op.buffer_barriers = buffer_barriers;
        if (g_cp_ab_pending_vb.valid) {
            op.has_vb = true;
            op.vb_dyn_input = g_cp_ab_pending_vb.dyn_input;
            op.vb_buffers = g_cp_ab_pending_vb.buffers;
            op.vb_offsets = g_cp_ab_pending_vb.offsets;
            op.vb_sizes = g_cp_ab_pending_vb.sizes;
            op.vb_strides = g_cp_ab_pending_vb.strides;
        }
        if (g_cp_ab_pending_ib.valid) {
            op.has_ib = true;
            op.ib_buffer = g_cp_ab_pending_ib.buffer;
            op.ib_offset = g_cp_ab_pending_ib.offset;
            op.ib_index_type = g_cp_ab_pending_ib.index_type;
        }
        op.db_count_control = liverpool->regs.reg_array[DbCountControl];
        op.is_indexed = is_indexed;
        op.num_indices = regs.num_indices;
        op.num_instances = regs.num_instances.NumInstances();
        op.vertex_offset = s32(vertex_offset);
        op.instance_offset = instance_offset;
        op.cb0_image_id = cp_ab_cb0_id;
        op.cb0_mip = cp_ab_cb0_mip;
        op.cb0_slice = cp_ab_cb0_slice;
        op.cb0_samples = cp_ab_cb0_samples;
        CpAbRecordCapturedOp(std::move(op));
    }
    g_cp_ab_pending_vb.valid = false;
    g_cp_ab_pending_ib.valid = false;
#endif

    ResetBindings();
}

void Rasterizer::DrawIndirect(bool is_indexed, VAddr arg_address, u32 offset, u32 stride,
                              u32 max_count, VAddr count_address) {
    T8_CP_PROF_SCOPE(Rasterizer_DrawIndirect);
#ifdef ME1_CP_B2_BINDRES_SHADOW
    g_b2_bindres_shadow.Invalidate();
#endif
    T8_DRAIN_DRAW_PIPE(DrawPipe::ReasonDraw);
    FlushPeriodically();
    Candidate115::Preparation preparation115{scheduler};
    T1285::Preparation snapshot_preparation;
    T8::Profile::CpScope pm4_timer{T8::Profile::cp_pm4_ns};
    RENDERER_TRACE;

    scheduler.PopPendingOperationsCached();

    if (!FilterDraw()) {
        return;
    }

    const GraphicsPipeline* pipeline = pipeline_cache.GetGraphicsPipeline();
    if (!pipeline) {
        return;
    }

    PrepareRenderState(pipeline);
    if (!BindResources(pipeline)) {
        return;
    }
    const auto state = BeginRendering(pipeline);

    buffer_cache.BindVertexBuffers(*pipeline, buffer_barriers);
    if (is_indexed) {
        buffer_cache.BindIndexBuffer(0, buffer_barriers);
    }

    const auto& [buffer, base] =
        buffer_cache.ObtainBuffer(arg_address + offset, stride * max_count, false);

    VideoCore::Buffer* count_buffer{};
    u32 count_base{};
    if (count_address != 0) {
        std::tie(count_buffer, count_base) = buffer_cache.ObtainBuffer(count_address, 4, false);
    }

    if (auto barrier = buffer->GetBarrier(vk::AccessFlagBits2::eIndirectCommandRead,
                                          vk::PipelineStageFlagBits2::eDrawIndirect)) {
        buffer_barriers.emplace_back(*barrier);
    }
    if (count_buffer) {
        if (auto barrier = count_buffer->GetBarrier(vk::AccessFlagBits2::eIndirectCommandRead,
                                                    vk::PipelineStageFlagBits2::eDrawIndirect)) {
            buffer_barriers.emplace_back(*barrier);
        }
    }

    pipeline->BindResources(set_writes, buffer_barriers, push_data);
    UpdateDynamicState(pipeline, is_indexed);
    scheduler.BeginRendering(state);
#ifdef T8_OCCLUSION_QUERY
    T8::OcclusionQuery::OnBeginRendering(scheduler);
#endif
    if (rs_cache.valid) {
        rs_cache.rp_gen = scheduler.GetRenderPassGen();
    }
    if (T487::Active()) {
        const auto* ps = pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)];
        T487::Draw(ps ? ps->pgm_hash : 0);
    }

    // We can safely ignore both SGPR UD indices and results of fetch shader parsing, as vertex and
    // instance offsets will be automatically applied by Vulkan from indirect args buffer.

    const auto cmdbuf = scheduler.CommandBuffer();
    scheduler.BindGraphicsPipeline(pipeline->Handle());
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    if (s_occlusion) {
        s_occlusion->BeforeDraw(liverpool->regs.reg_array[DbCountControl]);
    }
#endif
#if ME1_PASS_MAP
    me1_pass_map_on_draw(((liverpool->regs.reg_array[0xA001u] & 1u) == 0u) ? 1u : 0u);
#endif

    if (is_indexed) {
        ASSERT(sizeof(VkDrawIndexedIndirectCommand) == stride);

        if (count_address != 0) {
            cmdbuf.drawIndexedIndirectCount(buffer->Handle(), base, count_buffer->Handle(),
                                            count_base, max_count, stride);
    preparation115.Consumed(scheduler.CurrentTick());
        snapshot_preparation.Consumed(scheduler.CurrentTick());
        } else {
            cmdbuf.drawIndexedIndirect(buffer->Handle(), base, max_count, stride);
    preparation115.Consumed(scheduler.CurrentTick());
        snapshot_preparation.Consumed(scheduler.CurrentTick());
        }
    if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) T577Draw(scheduler,(pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)] ? pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)]->pgm_hash : 0));
        if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) t537_work(0);
        r0p_count(1,1); DebugState.IncDrawCall();
    } else {
        ASSERT(sizeof(VkDrawIndirectCommand) == stride);

        if (count_address != 0) {
            cmdbuf.drawIndirectCount(buffer->Handle(), base, count_buffer->Handle(), count_base,
                                     max_count, stride);
    preparation115.Consumed(scheduler.CurrentTick());
        snapshot_preparation.Consumed(scheduler.CurrentTick());
        } else {
            cmdbuf.drawIndirect(buffer->Handle(), base, max_count, stride);
    preparation115.Consumed(scheduler.CurrentTick());
        snapshot_preparation.Consumed(scheduler.CurrentTick());
        }
    if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) T577Draw(scheduler,(pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)] ? pipeline->GetStages()[u32(Shader::LogicalStage::Fragment)]->pgm_hash : 0));
        if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) t537_work(0);
        r0p_count(1,1); DebugState.IncDrawCall();
        T8::CpProf::RecordDraw();
    }
#ifdef ME1_CP_DIFF_BENCH
    VideoCore::ImageId cp_ab_cb0_id{};
    u32 cp_ab_cb0_mip = 0;
    u32 cp_ab_cb0_slice = 0;
    u32 cp_ab_cb0_samples = 1;
    if (state.num_color_attachments > 0 && cb_descs[0].first) {
        cp_ab_cb0_id = cb_descs[0].first;
        if (g_cp_ab_last_cb0.image_id == cp_ab_cb0_id) {
            cp_ab_cb0_mip = g_cp_ab_last_cb0.mip;
            cp_ab_cb0_slice = g_cp_ab_last_cb0.slice;
            cp_ab_cb0_samples = g_cp_ab_last_cb0.samples;
        } else {
            cp_ab_cb0_mip = cb_descs[0].second.view_info.range.base.level;
            cp_ab_cb0_slice = cb_descs[0].second.view_info.range.base.layer;
            cp_ab_cb0_samples = pipeline->GetGraphicsKey().color_samples[0];
        }
        if (!scheduler.GetDynamicState().rasterizer_discard_enable &&
            cp_ab_cb0_samples == 1) {
            g_cp_ab_rt_target = {cp_ab_cb0_id, cp_ab_cb0_mip, cp_ab_cb0_slice, cp_ab_cb0_samples};
        }
    }
    if (g_cp_ab_capture_b || g_cp_ab_record_a_hashes) {
        CpAbOp op{};
        op.kind = CpAbOpKind::DrawIndirect;
        op.graphics_pipeline = pipeline;
        op.graphics_key = pipeline->GetGraphicsKey();
        op.vk_pipeline = pipeline->Handle();
        op.render_state = state;
        op.dynamic_state = scheduler.GetDynamicState();
        op.push_data = push_data;
        CpAbCaptureSetWrites(op, set_writes);
        op.buffer_barriers = buffer_barriers;
        if (g_cp_ab_pending_vb.valid) {
            op.has_vb = true;
            op.vb_dyn_input = g_cp_ab_pending_vb.dyn_input;
            op.vb_buffers = g_cp_ab_pending_vb.buffers;
            op.vb_offsets = g_cp_ab_pending_vb.offsets;
            op.vb_sizes = g_cp_ab_pending_vb.sizes;
            op.vb_strides = g_cp_ab_pending_vb.strides;
        }
        if (g_cp_ab_pending_ib.valid) {
            op.has_ib = true;
            op.ib_buffer = g_cp_ab_pending_ib.buffer;
            op.ib_offset = g_cp_ab_pending_ib.offset;
            op.ib_index_type = g_cp_ab_pending_ib.index_type;
        }
        op.db_count_control = liverpool->regs.reg_array[DbCountControl];
        op.is_indexed = is_indexed;
        op.indirect_arg_buffer = buffer->Handle();
        op.indirect_arg_base = base;
        op.indirect_count_buffer = count_buffer ? count_buffer->Handle() : vk::Buffer{};
        op.indirect_count_base = count_base;
        op.indirect_max_count = max_count;
        op.indirect_stride = stride;
        op.cb0_image_id = cp_ab_cb0_id;
        op.cb0_mip = cp_ab_cb0_mip;
        op.cb0_slice = cp_ab_cb0_slice;
        op.cb0_samples = cp_ab_cb0_samples;
        CpAbRecordCapturedOp(std::move(op));
    }
    g_cp_ab_pending_vb.valid = false;
    g_cp_ab_pending_ib.valid = false;
#endif

    ResetBindings();
}

void Rasterizer::DispatchDirect() {
#ifdef ME1_CP_B2_BINDRES_SHADOW
    g_b2_bindres_shadow.Invalidate();
#endif
    T8_CP_PROF_SCOPE(Rasterizer_DispatchDirect);
    T8_DRAIN_DRAW_PIPE(DrawPipe::ReasonCompute);
    FlushPeriodically();
    Candidate115::Preparation preparation115{scheduler};
    T1285::Preparation snapshot_preparation;
    T8::Profile::CpScope pm4_timer{T8::Profile::cp_pm4_ns};
    RENDERER_TRACE;

    scheduler.PopPendingOperationsCached();

    const auto& cs_program = liverpool->GetCsRegs();
    const ComputePipeline* pipeline = pipeline_cache.GetComputePipeline();
    if (!pipeline) {
        return;
    }

    const auto& cs = pipeline->GetStage(Shader::LogicalStage::Compute);
    if (ExecuteShaderHLE(cs, T8_REGS(), cs_program, *this)) {
        return;
    }

    if (!BindResources(pipeline)) {
        return;
    }

#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    g_native_pass_p1_active.FlushOpenPass1();
#endif
    scheduler.EndRendering();
    pipeline->BindResources(set_writes, buffer_barriers, push_data);

    const auto cmdbuf = scheduler.CommandBuffer();
    Pipeline::InvalidateDescriptorSetCache();
    cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline->Handle());
    if (T487::Active()) T487::BeginCompute(scheduler,cs.pgm_hash,-1);
    Blackbox116::Capture(scheduler.CurrentTick(),scheduler.GetMasterSemaphore()->KnownGpuTick(),pipeline->Handle(),pipeline->GetStage(Shader::LogicalStage::Compute).pgm_hash,set_writes,push_data,false,cs_program.dim_x,cs_program.dim_y,cs_program.dim_z,vk::Buffer{},0,0,std::ranges::any_of(pipeline->GetStage(Shader::LogicalStage::Compute).buffers,[](const auto& d){return d.buffer_type==Shader::BufferType::BdaPagetable;}));
    cmdbuf.dispatch(cs_program.dim_x, cs_program.dim_y, cs_program.dim_z);
    {
        VAddr fill_addr = 0;
        u64 fill_size = 0;
        u8 fill_byte = 0;
        if (DetectUniformStencilFill(cs, cs_program, fill_addr, fill_size, fill_byte)) {
            const u64 clamped_size = memory->ClampRangeSize(fill_addr, fill_size);
            if (clamped_size > 0) {
                texture_cache.MarkUniformStencilFill(fill_addr, clamped_size, fill_byte);
            }
        }
    }
    Candidate115::AfterDispatch(cmdbuf);
    preparation115.Consumed(scheduler.CurrentTick());
        snapshot_preparation.Consumed(scheduler.CurrentTick());
    if (T487::Active()) T487::EndCompute(scheduler);
    if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) T577Mark(scheduler,0,pipeline->GetStage(Shader::LogicalStage::Compute).pgm_hash);
    if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) t537_work(1);
    DebugState.IncDispatch();
    T8::CpProf::RecordDispatch();
#ifdef ME1_CP_DIFF_BENCH
    if (g_cp_ab_capture_b || g_cp_ab_record_a_hashes) {
        CpAbOp op{};
        op.kind = CpAbOpKind::DispatchDirect;
        op.compute_pipeline = pipeline;
        op.cs_pgm_hash = pipeline->GetStage(Shader::LogicalStage::Compute).pgm_hash;
        op.vk_pipeline = pipeline->Handle();
        op.push_data = push_data;
        CpAbCaptureSetWrites(op, set_writes);
        op.buffer_barriers = buffer_barriers;
        op.dim_x = cs_program.dim_x;
        op.dim_y = cs_program.dim_y;
        op.dim_z = cs_program.dim_z;
        CpAbRecordCapturedOp(std::move(op));
    }
    g_cp_ab_pending_vb.valid = false;
    g_cp_ab_pending_ib.valid = false;
#endif

    ResetBindings();
}

void Rasterizer::DispatchIndirect(VAddr address, u32 offset, u32 size) {
#ifdef ME1_CP_B2_BINDRES_SHADOW
    g_b2_bindres_shadow.Invalidate();
#endif
    T8_CP_PROF_SCOPE(Rasterizer_DispatchIndirect);
    T8_DRAIN_DRAW_PIPE(DrawPipe::ReasonCompute);
    FlushPeriodically();
    Candidate115::Preparation preparation115{scheduler};
    T1285::Preparation snapshot_preparation;
    T8::Profile::CpScope pm4_timer{T8::Profile::cp_pm4_ns};
    RENDERER_TRACE;

    scheduler.PopPendingOperationsCached();

    const auto& cs_program = liverpool->GetCsRegs();
    const ComputePipeline* pipeline = pipeline_cache.GetComputePipeline();
    if (!pipeline) {
        return;
    }

    if (!BindResources(pipeline)) {
        return;
    }

    const auto [buffer, base] = buffer_cache.ObtainBuffer(address + offset, size, false);

    if (auto barrier = buffer->GetBarrier(vk::AccessFlagBits2::eIndirectCommandRead,
                                          vk::PipelineStageFlagBits2::eDrawIndirect)) {
        buffer_barriers.emplace_back(*barrier);
    }

#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    g_native_pass_p1_active.FlushOpenPass1();
#endif
    scheduler.EndRendering();
    pipeline->BindResources(set_writes, buffer_barriers, push_data);

    const auto cmdbuf = scheduler.CommandBuffer();
    Pipeline::InvalidateDescriptorSetCache();
    cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline->Handle());
    if (T487::Active()) T487::BeginCompute(scheduler,pipeline->GetStage(Shader::LogicalStage::Compute).pgm_hash,-1);
    Blackbox116::Capture(scheduler.CurrentTick(),scheduler.GetMasterSemaphore()->KnownGpuTick(),pipeline->Handle(),pipeline->GetStage(Shader::LogicalStage::Compute).pgm_hash,set_writes,push_data,true,0,0,0,buffer->Handle(),base,size,std::ranges::any_of(pipeline->GetStage(Shader::LogicalStage::Compute).buffers,[](const auto& d){return d.buffer_type==Shader::BufferType::BdaPagetable;}));
    cmdbuf.dispatchIndirect(buffer->Handle(), base);
    Candidate115::AfterDispatch(cmdbuf);
    preparation115.Consumed(scheduler.CurrentTick());
        snapshot_preparation.Consumed(scheduler.CurrentTick());
    if (T487::Active()) T487::EndCompute(scheduler);
    if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) T577Mark(scheduler,0,pipeline->GetStage(Shader::LogicalStage::Compute).pgm_hash);
    if constexpr (ME1_RENDERER_OBJECT_DIAGNOSTICS) t537_work(1);
    DebugState.IncDispatch();
    T8::CpProf::RecordDispatch();
#ifdef ME1_CP_DIFF_BENCH
    if (g_cp_ab_capture_b || g_cp_ab_record_a_hashes) {
        CpAbOp op{};
        op.kind = CpAbOpKind::DispatchDirect;
        op.compute_pipeline = pipeline;
        op.cs_pgm_hash = pipeline->GetStage(Shader::LogicalStage::Compute).pgm_hash;
        op.vk_pipeline = pipeline->Handle();
        op.push_data = push_data;
        CpAbCaptureSetWrites(op, set_writes);
        op.buffer_barriers = buffer_barriers;
        op.dim_x = cs_program.dim_x;
        op.dim_y = cs_program.dim_y;
        op.dim_z = cs_program.dim_z;
        CpAbRecordCapturedOp(std::move(op));
    }
    g_cp_ab_pending_vb.valid = false;
    g_cp_ab_pending_ib.valid = false;
#endif

    ResetBindings();
}

void Rasterizer::FlushPeriodically() {
    if (submit_draw_interval == 0) {
        return;
    }
    if (const u64 tick = scheduler.CurrentTick(); tick != last_submit_tick) {
        last_submit_tick = tick;
        draws_since_submit = 0;
    }
    if (++draws_since_submit >= submit_draw_interval) {
        Flush();
    }
}

u64 Rasterizer::Flush() {
    T8_CP_PROF_SCOPE(Rasterizer_Flush);
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    g_ue3_bp_active.MarkRenderPassDirty();
#endif
#if ME1_NATIVE_PASS_SHADOW && NATIVE_PASS_CORE_ENABLED
    g_native_pass_shadow.OnFlushOrFinish();
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    g_native_pass_p1_active.OnFlushOrFinish();
#endif
#ifdef ME1_CP_B2_BINDRES_SHADOW
    g_b2_bindres_shadow.Invalidate();
#endif
#if ME1_ORBIS_RHI_B1_ACTIVE
    g_b2_quota.BreakRun();
#endif
    T8_DRAIN_DRAW_PIPE();
#ifdef ME1_CP_DIFF_BENCH
    if (g_cp_ab_capture_b) {
        CpAbOp op{};
        op.kind = CpAbOpKind::Flush;
        g_cp_ab_ops_b.push_back(std::move(op));
    }
#endif
    const u64 current_tick = scheduler.CurrentTick();
    SubmitInfo info{};
    scheduler.Flush(info);
#ifdef ME1_ISMAPPED_FLAT
    {
        static std::atomic<u64> s_ismapped_flush_count{0};
        if ((s_ismapped_flush_count.fetch_add(1, std::memory_order_relaxed) % 300ULL) == 0ULL &&
            lift_session_log_line) {
            char buf[160];
            std::snprintf(buf, sizeof(buf),
                          "[ISMAPPED_FLAT] fast=%llu slow=%llu count=%u overflow=%u gen=%llu",
                          static_cast<unsigned long long>(ismapped_fast_hits.load(std::memory_order_relaxed)),
                          static_cast<unsigned long long>(ismapped_slow_hits.load(std::memory_order_relaxed)),
                          static_cast<unsigned>(mapped_flat_count.load(std::memory_order_relaxed)),
                          mapped_flat_overflow.load(std::memory_order_relaxed) ? 1u : 0u,
                          static_cast<unsigned long long>(mapped_gen.load(std::memory_order_relaxed)));
            lift_session_log_line(buf);
        }
    }
#endif
#if ME1_ORBIS_RHI_B1_SHADOW
    if (me1_orbis_b1_update_gpu_tick) {
        if (auto* sem = scheduler.GetMasterSemaphore()) {
            sem->Refresh();
            me1_orbis_b1_update_gpu_tick(sem->KnownGpuTick());
        }
    }
#endif
    return current_tick;
}

void Rasterizer::Finish() {
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    g_ue3_bp_active.MarkRenderPassDirty();
#endif
#if ME1_NATIVE_PASS_SHADOW && NATIVE_PASS_CORE_ENABLED
    g_native_pass_shadow.OnFlushOrFinish();
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    g_native_pass_p1_active.OnFlushOrFinish();
#endif
    T8_DRAIN_DRAW_PIPE();
    scheduler.Finish();
#if ME1_ORBIS_RHI_B1_SHADOW
    if (me1_orbis_b1_update_gpu_tick) {
        if (auto* sem = scheduler.GetMasterSemaphore()) {
            sem->Refresh();
            me1_orbis_b1_update_gpu_tick(sem->KnownGpuTick());
        }
    }
#endif
}

void Rasterizer::OnSubmit() {
    T8_CP_PROF_SCOPE(Rasterizer_OnSubmit);
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
    Ue3BpShadowOnSubmit();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    Ue3BpActiveOnSubmit();
#endif
#if defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS
    g_ue3_native_depth.OnSubmit();
#endif
    g_ue3_native_occl.OnSubmit();
#ifdef ME1_MAINT8_DIRECT_COPY
    g_maint8_copy.OnSubmit(instance.IsMaintenance8Supported());
#endif
#if defined(ME1_DEPTH_TO_R32_PASS) && ME1_DEPTH_TO_R32_PASS
    Me1Host::OnDepthToR32Frame();
#endif
#if ME1_NATIVE_PASS_SHADOW && NATIVE_PASS_CORE_ENABLED
    g_native_pass_shadow.OnFrameSubmit();
#endif
#if ME1_NATIVE_PASS_P1_ACTIVE && NATIVE_PASS_CORE_ENABLED
    g_native_pass_p1_active.OnFrameSubmit();
#endif
#ifdef ME1_CP_B2_BINDRES_SHADOW
    g_b2_bindres_shadow.Invalidate();
#endif
#if ME1_ORBIS_RHI_B1_ACTIVE
    g_b2_quota.BreakRun();
#endif
#ifdef ME1_CP_DIFF_BENCH
    if (g_cp_ab_capture_b) {
        CpAbOp op{};
        op.kind = CpAbOpKind::OnSubmit;
        g_cp_ab_ops_b.push_back(std::move(op));
    }
#endif
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    if (s_occlusion) {
        s_occlusion->OnFrameBoundary();
    }
#endif
    T8_DRAIN_DRAW_PIPE(DrawPipe::ReasonSubmissionEnd);
    const auto& journal_counts115=T1285::counts;
    Journal115::Publish({uint64_t(Candidate115::a),uint64_t(Candidate115::b),uint64_t(T1285::enabled),
        Candidate115::preparations.load(),Candidate115::kept_retirements.load(),Candidate115::rotations.load(),
        Candidate115::barriers.load(),Candidate115::invalid_destinations.load(),journal_counts115.considered,
        journal_counts115.copied,journal_counts115.bytes,journal_counts115.excluded,journal_counts115.dirty,
        journal_counts115.image,journal_counts115.pressure,uint64_t(T1285::uncertain)});
    static uint64_t coverage_submits115{};
    if((++coverage_submits115 % 1024)==0) Candidate115::Evidence(
        "115 coverage submits=%llu A=%u B=%u preparations=%llu kept_retirements=%llu arena_rotations=%llu barriers=%llu invalid_destinations=%llu\n",
        (unsigned long long)coverage_submits115,Candidate115::a,Candidate115::b,
        (unsigned long long)Candidate115::preparations.load(),(unsigned long long)Candidate115::kept_retirements.load(),
        (unsigned long long)Candidate115::rotations.load(),(unsigned long long)Candidate115::barriers.load(),
        (unsigned long long)Candidate115::invalid_destinations.load());
    if(T1285::enabled && (++T1285::counts.submits % 1024)==0) {
        const auto& c=T1285::counts;
        LOG_INFO(Render_Vulkan,"T1285 aggregate submits={} considered={} copied={} bytes={} excluded={} dirty={} image={} pressure={} high_offset={} max_copy={} history_bytes={} uncertain={} pool_bytes=4194304 extra_pool_bytes=4194304",
            c.submits,c.considered,c.copied,c.bytes,c.excluded,c.dirty,c.image,c.pressure,
            c.high_offset,c.max_copy,T1285::writes.capacity()*sizeof(T1285::Range),T1285::uncertain);
    }
    if (fault_process_pending) {
        fault_process_pending = false;
        buffer_cache.ProcessFaultBuffer();
    }
    texture_cache.ProcessDownloadImages();
    texture_cache.RunGarbageCollector();
    buffer_cache.RunGarbageCollector();
}

#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
bool Rasterizer::OcclusionDump(VAddr address, u32 num_dbs, u32 stride) {
#if defined(T8_DRAW_PIPE) && (defined(T8_DRAW_PIPE_EOS) || defined(T8_DRAW_PIPE_COHERENCE) || defined(T8_OCCLUSION_QUERY) || (defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM))
    if (draw_pipe && !DrawPipe::OnStageB() && liverpool && liverpool->IsOnGpuThread()) {
        struct OcclusionDumpArgs {
            Rasterizer* self;
            VAddr address;
            u32 num_dbs;
            u32 stride;
        };
        const OcclusionDumpArgs args{this, address, num_dbs, stride};
        if (RunInOrder(
                [](void* raw) {
                    const auto* a = static_cast<const OcclusionDumpArgs*>(raw);
                    a->self->OcclusionDump(a->address, a->num_dbs, a->stride);
                },
                &args, sizeof(args)) != 0) {
            return true;
        }
    }
#endif
#ifdef ME1_CP_DIFF_BENCH
    if (g_cp_ab_capture_b || g_cp_ab_record_a_hashes) {
        CpAbOp op{};
        op.kind = CpAbOpKind::OcclusionDump;
        op.occl_address = address;
        op.occl_num_dbs = num_dbs;
        op.occl_stride = stride;
        CpAbRecordCapturedOp(std::move(op));
    }
#endif
    return s_occlusion ? s_occlusion->Dump(address, num_dbs, stride) : false;
}

void Rasterizer::OnFence() {
#if defined(T8_DRAW_PIPE) && (defined(T8_DRAW_PIPE_EOS) || defined(T8_DRAW_PIPE_COHERENCE) || defined(T8_OCCLUSION_QUERY) || (defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM))
    if (draw_pipe && !DrawPipe::OnStageB() && liverpool && liverpool->IsOnGpuThread()) {
        struct OnFenceArgs {
            Rasterizer* self;
        };
        const OnFenceArgs args{this};
        if (RunInOrder(
                [](void* raw) {
                    static_cast<const OnFenceArgs*>(raw)->self->OnFence();
                },
                &args, sizeof(args)) != 0) {
            return;
        }
    }
#endif
    if (s_occlusion) {
        s_occlusion->OnFence();
    }
}

OcclusionCounter::Stats Rasterizer::TakeOcclusionStats() {
    return s_occlusion ? s_occlusion->TakeStats() : OcclusionCounter::Stats{};
}
#endif

#if defined(ME1_BINDRES_IMG_REUSE_SHADOW) || defined(ME1_BINDRES_IMG_REUSE)
namespace {

struct BindresImgReuseImage {
    VideoCore::ImageId image_id{};
    u64 image_uid{};
    vk::ImageView vk_view{VK_NULL_HANDLE};
    vk::ImageLayout expected_layout{vk::ImageLayout::eShaderReadOnlyOptimal};
    VideoCore::SubresourceRange range{};
    VAddr guest_addr{};
    u64 guest_size{};
    bool is_null{false};
};

struct BindresImgReuseStage {
    const Shader::Info* stage_ptr{};
    u32 flat_min_dwords{0};
    u16 num_images{0};
    u16 num_image_bindings{0};
    u16 num_samplers{0};
    u32 unified_delta{0};
    std::array<std::array<u64, 4>, Shader::NUM_IMAGES> raw_tsharp_words{};
    std::array<std::array<u64, 2>, Shader::NUM_SAMPLERS> raw_ssharp_words{};
    std::array<u8, Shader::NUM_IMAGES> array_sizes{};
    std::array<BindresImgReuseImage, Shader::NUM_IMAGES> images{};
    std::array<vk::Sampler, Shader::NUM_SAMPLERS> samplers{};
};

struct BindresImgReuseSlice {
    const Shader::Info* stage{};
    u32 prev_image_infos{0};
    u32 post_image_infos{0};
    u32 prev_bound_images{0};
    u32 post_bound_images{0};
    u32 prev_set_writes{0};
    u32 post_set_writes{0};
    u32 prev_unified{0};
    u32 post_unified{0};
};

struct BindresImgReuseCache {
    const void* owner{};
    const Pipeline* pipeline{};
    u64 tc_epoch{0};
    VAddr ta_bc_addr{0};
    u8 num_stages{0};
    u16 total_images{0};
    u16 total_samplers{0};
    bool valid{false};
    std::array<BindresImgReuseStage, 6> stages{};

    u64 draws{0};
    u64 draws_since_log{0};
    u64 pred_hit{0};
    u64 true_hit{0};
    u64 false_hit{0};
    u64 miss_pipe{0};
    u64 miss_tc{0};
    u64 miss_ud{0};
    u64 miss_srt{0};
    u64 miss_other{0};
    u32 mm_mask{0};
};

BindresImgReuseCache g_bindres_img_reuse{};

enum class BindresImgReusePred : u8 {
    Hit,
    MissPipe,
    MissTc,
    MissUd,
    MissSrt,
    MissOther,
};

void BindresImgReuseMaybeLog() noexcept {
    constexpr u64 kWindowDraws = 200000ULL;
    if (++g_bindres_img_reuse.draws_since_log < kWindowDraws) {
        return;
    }
    g_bindres_img_reuse.draws_since_log = 0;
    if (!lift_session_log_line) {
        return;
    }
    char buf[512];
#ifdef ME1_BINDRES_IMG_REUSE_SHADOW
    const char* mode = "shadow";
#else
    const char* mode = "active";
#endif
    std::snprintf(
        buf, sizeof(buf),
        "[BINDRES_IMG_REUSE] mode=%s draws=%llu pred_hit=%llu true_hit=%llu false_hit=%llu "
        "miss_pipe=%llu miss_tc=%llu miss_ud=%llu miss_srt=%llu miss_other=%llu mm_mask=0x%x",
        mode,
        static_cast<unsigned long long>(g_bindres_img_reuse.draws),
        static_cast<unsigned long long>(g_bindres_img_reuse.pred_hit),
        static_cast<unsigned long long>(g_bindres_img_reuse.true_hit),
        static_cast<unsigned long long>(g_bindres_img_reuse.false_hit),
        static_cast<unsigned long long>(g_bindres_img_reuse.miss_pipe),
        static_cast<unsigned long long>(g_bindres_img_reuse.miss_tc),
        static_cast<unsigned long long>(g_bindres_img_reuse.miss_ud),
        static_cast<unsigned long long>(g_bindres_img_reuse.miss_srt),
        static_cast<unsigned long long>(g_bindres_img_reuse.miss_other),
        g_bindres_img_reuse.mm_mask);
    lift_session_log_line(buf);
}

[[nodiscard]] BindresImgReusePred BindresImgReusePredict(
    const void* owner, const Pipeline* pipeline, u64 tc_epoch, VAddr ta_bc_addr,
    VideoCore::TextureCache& texture_cache) noexcept {
    const auto& c = g_bindres_img_reuse;
    if (pipeline->IsCompute()) {
        return BindresImgReusePred::MissOther;
    }
    if (!c.valid || c.owner != owner || c.pipeline != pipeline) {
        return BindresImgReusePred::MissPipe;
    }
    if (c.tc_epoch != tc_epoch) {
        return BindresImgReusePred::MissTc;
    }
    if (c.total_samplers > 0 && c.ta_bc_addr != ta_bc_addr) {
        return BindresImgReusePred::MissOther;
    }
    for (u8 s = 0; s < c.num_stages; ++s) {
        const auto& cs = c.stages[s];
        const auto flat = cs.stage_ptr->FlatUserData();
        if (flat.size() < cs.flat_min_dwords) {
            return BindresImgReusePred::MissOther;
        }
        const u32* const flat_ptr = flat.data();
        for (u16 i = 0; i < cs.num_images; ++i) {
            const auto& img_desc = cs.stage_ptr->images[i];
            std::array<u64, 2> lo{};
            std::memcpy(lo.data(), flat_ptr + img_desc.sharp_idx, 16);
            if (lo[0] != cs.raw_tsharp_words[i][0] || lo[1] != cs.raw_tsharp_words[i][1]) {
                return img_desc.sharp_idx < Shader::NUM_USER_DATA_REGS
                           ? BindresImgReusePred::MissUd
                           : BindresImgReusePred::MissSrt;
            }
            if (!img_desc.is_r128) {
                std::array<u64, 2> hi{};
                std::memcpy(hi.data(), flat_ptr + img_desc.sharp_idx + 4, 16);
                if (hi[0] != cs.raw_tsharp_words[i][2] || hi[1] != cs.raw_tsharp_words[i][3]) {
                    return img_desc.sharp_idx < Shader::NUM_USER_DATA_REGS
                               ? BindresImgReusePred::MissUd
                               : BindresImgReusePred::MissSrt;
                }
            }
        }
        for (u16 j = 0; j < cs.num_samplers; ++j) {
            const auto& smp = cs.stage_ptr->samplers[j];
            if (smp.is_inline_sampler) {
                continue;
            }
            std::array<u64, 2> sw{};
            std::memcpy(sw.data(), flat_ptr + smp.sharp_idx, 16);
            if (sw[0] != cs.raw_ssharp_words[j][0] || sw[1] != cs.raw_ssharp_words[j][1]) {
                return smp.sharp_idx < Shader::NUM_USER_DATA_REGS
                           ? BindresImgReusePred::MissUd
                           : BindresImgReusePred::MissSrt;
            }
        }
    }
    for (u8 s = 0; s < c.num_stages; ++s) {
        const auto& cs = c.stages[s];
        for (u16 k = 0; k < cs.num_image_bindings; ++k) {
            const auto& ri = cs.images[k];
            if (ri.is_null) {
                continue;
            }
            if (!texture_cache.IsUpToDate(ri.image_id)) {
                return BindresImgReusePred::MissOther;
            }
            const auto& img = texture_cache.GetImage(ri.image_id);
            if (img.image_uid != ri.image_uid || img.binding.needs_rebind ||
                img.binding.is_target || img.binding.force_general ||
                img.backing->state.layout != ri.expected_layout) {
                return BindresImgReusePred::MissOther;
            }
        }
    }
    return BindresImgReusePred::Hit;
}

#ifndef ME1_BINDRES_IMG_REUSE_SHADOW
template <typename ImageInfosT, typename BoundImagesT, typename SetWritesT>
void BindresImgReuseReplayStage(const BindresImgReuseStage& cs, Shader::Backend::Bindings& binding,
                                VideoCore::TextureCache& texture_cache, u64 current_tick,
                                ImageInfosT& image_infos, BoundImagesT& bound_images,
                                SetWritesT& set_writes, u32& set_write_index) noexcept {
    const u32 first_image_idx = static_cast<u32>(image_infos.size());
    for (u16 k = 0; k < cs.num_image_bindings; ++k) {
        const auto& ri = cs.images[k];
        if (ri.is_null) {
            image_infos.emplace_back(VK_NULL_HANDLE, VK_NULL_HANDLE, vk::ImageLayout::eGeneral);
            continue;
        }
        auto& img = texture_cache.GetImage(ri.image_id);
        img.tick_accessed_last = current_tick;
        img.binding.is_bound = 1u;
        T1285::Written(ri.guest_addr, ri.guest_size);
        bound_images.emplace_back(ri.image_id);
        img.Transit(ri.expected_layout, vk::AccessFlagBits2::eShaderRead, ri.range);
        img.usage.texture |= 1u;
        image_infos.emplace_back(VK_NULL_HANDLE, ri.vk_view, img.backing->state.layout);
    }

    u32 image_info_idx = first_image_idx;
    for (u16 i = 0; i < cs.num_images; ++i) {
        const u32 array_size = cs.array_sizes[i];
        auto& set_write = set_writes[set_write_index++];
        set_write.dstSet = VK_NULL_HANDLE;
        set_write.dstBinding = binding.unified;
        set_write.dstArrayElement = 0;
        set_write.descriptorCount = array_size;
        set_write.descriptorType = vk::DescriptorType::eSampledImage;
        set_write.pImageInfo = &image_infos[image_info_idx];
        image_info_idx += array_size;
        binding.unified += array_size;
    }

    for (u16 j = 0; j < cs.num_samplers; ++j) {
        image_infos.emplace_back(cs.samplers[j], VK_NULL_HANDLE, vk::ImageLayout::eGeneral);
        auto& set_write = set_writes[set_write_index++];
        set_write.dstSet = VK_NULL_HANDLE;
        set_write.dstBinding = binding.unified++;
        set_write.dstArrayElement = 0;
        set_write.descriptorCount = 1;
        set_write.descriptorType = vk::DescriptorType::eSampler;
        set_write.pImageInfo = &image_infos.back();
    }
}
#else
template <typename SlicesT, typename ImageInfosT, typename BoundImagesT, typename SetWritesT>
u32 BindresImgReuseVerifyShadow(const SlicesT& slices, const ImageInfosT& image_infos,
                                const BoundImagesT& bound_images,
                                const SetWritesT& set_writes) noexcept {
    const auto& c = g_bindres_img_reuse;
    u32 mm = 0;
    if (slices.size() != c.num_stages) {
        return 0x01u;
    }
    for (u8 s = 0; s < c.num_stages; ++s) {
        const auto& sl = slices[s];
        const auto& cs = c.stages[s];
        if (sl.stage != cs.stage_ptr) {
            mm |= 0x01u;
            continue;
        }
        if ((sl.post_unified - sl.prev_unified) != cs.unified_delta) {
            mm |= 0x02u;
        }
        u32 bound_cursor = sl.prev_bound_images;
        for (u16 k = 0; k < cs.num_image_bindings; ++k) {
            const auto& ri = cs.images[k];
            if (ri.is_null) {
                continue;
            }
            if (bound_cursor >= sl.post_bound_images || bound_images[bound_cursor] != ri.image_id) {
                mm |= 0x04u;
                break;
            }
            ++bound_cursor;
        }
        if (bound_cursor != sl.post_bound_images) {
            mm |= 0x04u;
        }

        const u32 expected_infos =
            static_cast<u32>(cs.num_image_bindings) + static_cast<u32>(cs.num_samplers);
        if ((sl.post_image_infos - sl.prev_image_infos) != expected_infos) {
            mm |= 0x08u;
        } else {
            for (u16 k = 0; k < cs.num_image_bindings; ++k) {
                const auto& act = image_infos[sl.prev_image_infos + k];
                const auto& ri = cs.images[k];
                const vk::ImageView exp_view = ri.is_null ? VK_NULL_HANDLE : ri.vk_view;
                const vk::ImageLayout exp_layout =
                    ri.is_null ? vk::ImageLayout::eGeneral : ri.expected_layout;
                if (act.sampler != VK_NULL_HANDLE || act.imageView != exp_view ||
                    act.imageLayout != exp_layout) {
                    mm |= 0x10u;
                    break;
                }
            }
            for (u16 j = 0; j < cs.num_samplers; ++j) {
                const auto& act = image_infos[sl.prev_image_infos + cs.num_image_bindings + j];
                if (act.sampler != cs.samplers[j] || act.imageView != VK_NULL_HANDLE ||
                    act.imageLayout != vk::ImageLayout::eGeneral) {
                    mm |= 0x20u;
                    break;
                }
            }
        }

        const u32 expected_writes =
            static_cast<u32>(cs.num_images) + static_cast<u32>(cs.num_samplers);
        if ((sl.post_set_writes - sl.prev_set_writes) != expected_writes) {
            mm |= 0x40u;
        } else {
            u32 exp_binding = sl.prev_unified;
            u32 info_off = 0;
            for (u16 i = 0; i < cs.num_images; ++i) {
                const auto& sw = set_writes[sl.prev_set_writes + i];
                const u32 arr_sz = cs.array_sizes[i];
                if (sw.dstBinding != exp_binding || sw.descriptorCount != arr_sz ||
                    sw.descriptorType != vk::DescriptorType::eSampledImage ||
                    sw.pImageInfo != &image_infos[sl.prev_image_infos + info_off]) {
                    mm |= 0x80u;
                    break;
                }
                exp_binding += arr_sz;
                info_off += arr_sz;
            }
            for (u16 j = 0; j < cs.num_samplers; ++j) {
                const auto& sw = set_writes[sl.prev_set_writes + cs.num_images + j];
                const u32 smp_info_idx = sl.prev_image_infos + cs.num_image_bindings + j;
                if (sw.dstBinding != exp_binding || sw.descriptorCount != 1u ||
                    sw.descriptorType != vk::DescriptorType::eSampler ||
                    sw.pImageInfo != &image_infos[smp_info_idx]) {
                    mm |= 0x100u;
                    break;
                }
                ++exp_binding;
            }
        }
    }
    return mm;
}
#endif

template <typename SlicesT, typename ImageInfosT, typename BoundImagesT, typename SetWritesT>
void BindresImgReuseCapture(const void* owner, const Pipeline* pipeline, bool uses_dma,
                            VAddr ta_bc_addr, const SlicesT& slices,
                            VideoCore::TextureCache& texture_cache,
                            const ImageInfosT& image_infos, const BoundImagesT& bound_images,
                            const SetWritesT& set_writes) noexcept {
    auto& c = g_bindres_img_reuse;
    c.valid = false;
    if (pipeline->IsCompute() || uses_dma || slices.empty() || slices.size() > c.stages.size()) {
        return;
    }

    u16 total_images = 0;
    u16 total_samplers = 0;
    for (std::size_t s = 0; s < slices.size(); ++s) {
        const auto& sl = slices[s];
        const auto& stage = *sl.stage;
        const std::size_t num_images = stage.images.size();
        const std::size_t num_samplers = stage.samplers.size();
        if (num_images > Shader::NUM_IMAGES || num_samplers > Shader::NUM_SAMPLERS) {
            return;
        }
        const u32 num_writes = sl.post_set_writes - sl.prev_set_writes;
        if (num_writes != static_cast<u32>(num_images + num_samplers)) {
            return;
        }
        const u32 num_infos = sl.post_image_infos - sl.prev_image_infos;
        if (num_infos < static_cast<u32>(num_samplers)) {
            return;
        }
        const u32 num_image_bindings = num_infos - static_cast<u32>(num_samplers);
        if (num_image_bindings > Shader::NUM_IMAGES) {
            return;
        }

        auto& cs = c.stages[s];
        cs.stage_ptr = sl.stage;
        cs.flat_min_dwords = 0;
        cs.num_images = static_cast<u16>(num_images);
        cs.num_image_bindings = static_cast<u16>(num_image_bindings);
        cs.num_samplers = static_cast<u16>(num_samplers);
        cs.unified_delta = sl.post_unified - sl.prev_unified;

        const auto flat = stage.FlatUserData();
        const u32* const flat_ptr = flat.data();
        u32 binding_cursor = 0;
        u32 bound_cursor = sl.prev_bound_images;

        for (u16 i = 0; i < cs.num_images; ++i) {
            const auto& img_desc = stage.images[i];
            if (img_desc.is_written) {
                return;
            }
            const u32 need_dw = img_desc.sharp_idx + (img_desc.is_r128 ? 4u : 8u);
            if (flat.size() < need_dw) {
                return;
            }
            if (need_dw > cs.flat_min_dwords) {
                cs.flat_min_dwords = need_dw;
            }
            cs.raw_tsharp_words[i] = {0, 0, 0, 0};
            std::memcpy(cs.raw_tsharp_words[i].data(), flat_ptr + img_desc.sharp_idx,
                        img_desc.is_r128 ? 16 : 32);

            const u32 arr_sz = set_writes[sl.prev_set_writes + i].descriptorCount;
            if (arr_sz == 0 || arr_sz > 255u || binding_cursor + arr_sz > num_image_bindings) {
                return;
            }
            cs.array_sizes[i] = static_cast<u8>(arr_sz);

            const auto tsharp = img_desc.GetSharp(stage);
            const bool is_zero_tsharp =
                (tsharp.Address() == 0 || tsharp.GetDataFmt() == AmdGpu::DataFormat::FormatInvalid);
            const VideoCore::ImageViewInfo base_view_info{tsharp, img_desc};

            for (u32 m = 0; m < arr_sz; ++m) {
                const u32 k = binding_cursor + m;
                const auto& info = image_infos[sl.prev_image_infos + k];
                if (info.imageView == VK_NULL_HANDLE) {
                    if (!is_zero_tsharp) {
                        return;
                    }
                    cs.images[k] = BindresImgReuseImage{.is_null = true};
                    continue;
                }
                if (bound_cursor >= sl.post_bound_images) {
                    return;
                }
                const VideoCore::ImageId image_id = bound_images[bound_cursor++];
                const auto& img = texture_cache.GetImage(image_id);
                if (img.binding.needs_rebind || img.binding.is_target ||
                    img.binding.force_general) {
                    return;
                }
                const vk::ImageLayout expected =
                    img.info.props.is_depth ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
                                            : vk::ImageLayout::eShaderReadOnlyOptimal;
                if (img.backing->state.layout != expected) {
                    return;
                }
                VideoCore::SubresourceRange range = base_view_info.range;
                if (img_desc.mip_fallback_mode == Shader::MipStorageFallbackMode::ConstantIndex) {
                    range.base.level += img_desc.constant_mip_index;
                    range.extent.levels = 1;
                } else if (img_desc.mip_fallback_mode ==
                           Shader::MipStorageFallbackMode::DynamicIndex) {
                    range.base.level += m;
                    range.extent.levels = 1;
                }
                if (range.base.level + range.extent.levels > img.info.resources.levels ||
                    range.base.layer + range.extent.layers > img.info.resources.layers) {
                    return;
                }
                cs.images[k] = BindresImgReuseImage{
                    .image_id = image_id,
                    .image_uid = img.image_uid,
                    .vk_view = info.imageView,
                    .expected_layout = expected,
                    .range = range,
                    .guest_addr = img.info.guest_address,
                    .guest_size = img.info.guest_size,
                    .is_null = false,
                };
            }
            binding_cursor += arr_sz;
        }
        if (binding_cursor != num_image_bindings || bound_cursor != sl.post_bound_images) {
            return;
        }

        for (u16 j = 0; j < cs.num_samplers; ++j) {
            const auto& smp = stage.samplers[j];
            if (smp.is_inline_sampler) {
                cs.raw_ssharp_words[j] = {0, 0};
            } else {
                const u32 need_dw = smp.sharp_idx + 4u;
                if (flat.size() < need_dw) {
                    return;
                }
                if (need_dw > cs.flat_min_dwords) {
                    cs.flat_min_dwords = need_dw;
                }
                std::memcpy(cs.raw_ssharp_words[j].data(), flat_ptr + smp.sharp_idx, 16);
            }
            cs.samplers[j] = image_infos[sl.prev_image_infos + num_image_bindings + j].sampler;
        }

        total_images += cs.num_images;
        total_samplers += cs.num_samplers;
    }

    c.owner = owner;
    c.pipeline = pipeline;
    c.tc_epoch = texture_cache.GetEpoch();
    c.ta_bc_addr = ta_bc_addr;
    c.num_stages = static_cast<u8>(slices.size());
    c.total_images = total_images;
    c.total_samplers = total_samplers;
    c.valid = true;
}

} // namespace
#endif // ME1_BINDRES_IMG_REUSE_SHADOW || ME1_BINDRES_IMG_REUSE

extern "C" void me2_rlog_line(const char *s) __attribute__((weak));
bool Rasterizer::BindResources(const Pipeline* pipeline) {
    g_me2_has_null_vs_guest_buf = false;
    static unsigned me2_br_id = 0;
    const unsigned me2_br = ++me2_br_id;
    const bool me2_br_trace = me2_br <= 3 && me2_rlog_line;
    struct Me2BindTraceExit {
        bool active; unsigned id;
        ~Me2BindTraceExit() { if (active) { char b[80]; std::snprintf(b, sizeof b, "ME2_BINDRES #%u exit", id); me2_rlog_line(b); } }
    } me2_br_exit{me2_br_trace, me2_br};
    if (me2_br_trace) { char b[80]; std::snprintf(b, sizeof b, "ME2_BINDRES #%u enter", me2_br); me2_rlog_line(b); }
    T8_CP_PROF_SCOPE(Rasterizer_BindResources);
#ifdef LIFT_PC_SAMPLER
    ++texture_bind_sequence;
#endif
    T1285::consumer=false;
    if (IsComputeImageCopy(pipeline) || IsComputeMetaClear(pipeline) ||
        IsComputeImageClear(pipeline)) {
        return false;
    }

    // Recompute before every draw/dispatch across ALL stages. With any writable
    // binding we conservatively exclude the whole consumer, including disjoint ones.
    T1285::consumer=false;
    if (T1285::enabled) {
        bool safe=true;
        for (const auto* info : pipeline->GetStages()) {
            if (!info) continue;
            if (info->uses_dma) T1285::uncertain=true; // unbounded writes, sticky
            if (info->uses_dma || !info->images.empty()) safe=false;
            for (const auto& desc : info->buffers)
                if (desc.IsSpecial() || desc.is_written || desc.is_formatted) safe=false;
        }
        T1285::consumer=safe && !T1285::uncertain;
        if (!T1285::consumer) ++T1285::counts.excluded;
    }
    const bool snapshot_consumer=T1285::consumer;
    T1285::consumer=false;
    set_write_index = 0;
    set_writes.clear();
    buffer_barriers.clear();
    buffer_infos.clear();
    image_infos.clear();

    // Size the reusable descriptor-write storage once per bind. Growing the
    // vector stage by stage can reallocate several times on the first draw of
    // a larger pipeline, even though the Rasterizer retains this vector.
    std::size_t descriptor_write_count = 0;
    for (const auto* stage : pipeline->GetStages()) {
        if (stage) {
            descriptor_write_count += stage->buffers.size() + stage->images.size() +
                                      stage->samplers.size();
        }
    }
    set_writes.resize(descriptor_write_count);

    bool uses_dma = false;

    // Texture uploads can merge cached buffers. Resolve every stage's textures
    // before taking the buffer handles that the draw/dispatch will consume.
    Shader::Backend::Bindings binding{};
    boost::container::static_vector<std::pair<const Shader::Info*, Shader::Backend::Bindings>, 6>
        buffer_stages;
    push_data = MakeUserData(T8_REGS());
#if defined(ME1_BINDRES_IMG_REUSE_SHADOW) || defined(ME1_BINDRES_IMG_REUSE)
    ++g_bindres_img_reuse.draws;
    const u64 reuse_tc_epoch = texture_cache.GetEpoch();
    const VAddr reuse_ta_bc_addr = T8_REGS().ta_bc_base.Address();
    const BindresImgReusePred reuse_pred =
        BindresImgReusePredict(this, pipeline, reuse_tc_epoch, reuse_ta_bc_addr, texture_cache);
    const bool reuse_hit = (reuse_pred == BindresImgReusePred::Hit);
    switch (reuse_pred) {
    case BindresImgReusePred::Hit:
        ++g_bindres_img_reuse.pred_hit;
        break;
    case BindresImgReusePred::MissPipe:
        ++g_bindres_img_reuse.miss_pipe;
        break;
    case BindresImgReusePred::MissTc:
        ++g_bindres_img_reuse.miss_tc;
        break;
    case BindresImgReusePred::MissUd:
        ++g_bindres_img_reuse.miss_ud;
        break;
    case BindresImgReusePred::MissSrt:
        ++g_bindres_img_reuse.miss_srt;
        break;
    case BindresImgReusePred::MissOther:
        ++g_bindres_img_reuse.miss_other;
        break;
    }
    boost::container::static_vector<BindresImgReuseSlice, 6> reuse_slices;
#ifndef ME1_BINDRES_IMG_REUSE_SHADOW
    const u64 reuse_tick = reuse_hit ? scheduler.CurrentTick() : 0ULL;
    u8 reuse_stage_cursor = 0;
#endif
#endif
    for (const auto* stage : pipeline->GetStages()) {
        if (!stage) {
            continue;
        }
        if (me2_br_trace) { char b[96]; std::snprintf(b, sizeof b, "ME2_BINDRES #%u stage buffers=%zu images=%zu samplers=%zu", me2_br, stage->buffers.size(), stage->images.size(), stage->samplers.size()); me2_rlog_line(b); }
        stage->PushUd(binding, push_data);
        buffer_stages.emplace_back(stage, binding);
        binding.unified += stage->buffers.size();
        binding.buffer += stage->buffers.size();
#if defined(ME1_BINDRES_IMG_REUSE) && !defined(ME1_BINDRES_IMG_REUSE_SHADOW)
        if (reuse_hit) {
            if (!stage->images.empty() || !stage->samplers.empty()) {
                BindresImgReuseReplayStage(g_bindres_img_reuse.stages[reuse_stage_cursor++],
                                           binding, texture_cache, reuse_tick, image_infos,
                                           bound_images, set_writes, set_write_index);
            }
        } else {
            const bool has_img_smp = !stage->images.empty() || !stage->samplers.empty();
            BindresImgReuseSlice sl{};
            if (has_img_smp) {
                sl.stage = stage;
                sl.prev_image_infos = static_cast<u32>(image_infos.size());
                sl.prev_bound_images = static_cast<u32>(bound_images.size());
                sl.prev_set_writes = set_write_index;
                sl.prev_unified = binding.unified;
            }
            BindTextures(*stage, binding);
            if (has_img_smp) {
                sl.post_image_infos = static_cast<u32>(image_infos.size());
                sl.post_bound_images = static_cast<u32>(bound_images.size());
                sl.post_set_writes = set_write_index;
                sl.post_unified = binding.unified;
                reuse_slices.push_back(sl);
            }
        }
#elif defined(ME1_BINDRES_IMG_REUSE_SHADOW)
        const bool has_img_smp = !stage->images.empty() || !stage->samplers.empty();
        BindresImgReuseSlice sl{};
        if (has_img_smp) {
            sl.stage = stage;
            sl.prev_image_infos = static_cast<u32>(image_infos.size());
            sl.prev_bound_images = static_cast<u32>(bound_images.size());
            sl.prev_set_writes = set_write_index;
            sl.prev_unified = binding.unified;
        }
        BindTextures(*stage, binding);
        if (has_img_smp) {
            sl.post_image_infos = static_cast<u32>(image_infos.size());
            sl.post_bound_images = static_cast<u32>(bound_images.size());
            sl.post_set_writes = set_write_index;
            sl.post_unified = binding.unified;
            reuse_slices.push_back(sl);
        }
#else
        BindTextures(*stage, binding);
#endif
        uses_dma |= stage->uses_dma;
    }
#if defined(ME1_BINDRES_IMG_REUSE_SHADOW)
    if (reuse_hit) {
        const u32 mm =
            BindresImgReuseVerifyShadow(reuse_slices, image_infos, bound_images, set_writes);
        if (mm == 0) {
            ++g_bindres_img_reuse.true_hit;
        } else {
            ++g_bindres_img_reuse.false_hit;
            g_bindres_img_reuse.mm_mask |= mm;
            BindresImgReuseCapture(this, pipeline, uses_dma, reuse_ta_bc_addr, reuse_slices,
                                   texture_cache, image_infos, bound_images, set_writes);
        }
    } else {
        BindresImgReuseCapture(this, pipeline, uses_dma, reuse_ta_bc_addr, reuse_slices,
                               texture_cache, image_infos, bound_images, set_writes);
    }
#elif defined(ME1_BINDRES_IMG_REUSE)
    if (!reuse_hit) {
        BindresImgReuseCapture(this, pipeline, uses_dma, reuse_ta_bc_addr, reuse_slices,
                               texture_cache, image_infos, bound_images, set_writes);
    }
#endif
    for (auto& [stage, buffer_binding] : buffer_stages) {
        T1285::consumer=snapshot_consumer;
        BindBuffers(*stage, buffer_binding, push_data);
        T1285::consumer=false;
    }
#if defined(ME1_BINDRES_IMG_REUSE_SHADOW) || defined(ME1_BINDRES_IMG_REUSE)
    if (g_bindres_img_reuse.valid && texture_cache.GetEpoch() != g_bindres_img_reuse.tc_epoch) {
        g_bindres_img_reuse.valid = false;
    }
    BindresImgReuseMaybeLog();
#endif

    if (uses_dma) {
        // We only use fault buffer for DMA right now.
        Common::RecursiveSharedLock lock{mapped_ranges_mutex};
        for (auto& range : mapped_ranges) {
            buffer_cache.SynchronizeBuffersInRange(range.lower(), range.upper() - range.lower());
        }
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
        P1bBumpBcEpoch();
#endif
        fault_process_pending = true;
    }

    return true;
}

bool Rasterizer::IsComputeMetaClear(const Pipeline* pipeline) {
    if (!pipeline->IsCompute()) {
        return false;
    }

    // Most of the time when a metadata is updated with a shader it gets cleared. It means
    // we can skip the whole dispatch and update the tracked state instead. Also, it is not
    // intended to be consumed and in such rare cases (e.g. HTile introspection, CRAA) we
    // will need its full emulation anyways.
    const auto& info = pipeline->GetStage(Shader::LogicalStage::Compute);

    // Assume if a shader reads metadata, it is a copy shader.
    for (const auto& desc : info.buffers) {
        const VAddr address = desc.GetSharp(info).base_address;
        if (!desc.IsSpecial() && !desc.is_written && texture_cache.IsMeta(address)) {
            return false;
        }
    }

    // Metadata surfaces are tiled and thus need address calculation to be written properly.
    // If a shader wants to encode HTILE, for example, from a depth image it will have to compute
    // proper tile address from dispatch invocation id. This address calculation contains an xor
    // operation so use it as a heuristic for metadata writes that are probably not clears.
    if (!info.has_bitwise_xor) {
        // Assume if a shader writes metadata without address calculation, it is a clear shader.
        for (const auto& desc : info.buffers) {
            const VAddr address = desc.GetSharp(info).base_address;
            if (!desc.IsSpecial() && desc.is_written && texture_cache.ClearMeta(address)) {
                // Assume all slices were updates
                LOG_TRACE(Render_Vulkan, "Metadata update skipped");
                return true;
            }
        }
    }
    return false;
}

bool Rasterizer::IsComputeImageCopy(const Pipeline* pipeline) {
    if (!pipeline->IsCompute()) {
        return false;
    }

    // Ensure shader only has 2 bound buffers
    const auto& cs_pgm = liverpool->GetCsRegs();
    const auto& info = pipeline->GetStage(Shader::LogicalStage::Compute);
#if ME1_CS_IMAGE_COPY_3BUF
    if (cs_pgm.num_thread_x.full == 64 && info.images.empty() && info.buffers.size() == 3) {
        static u64 s_3buf_checks = 0;
        static u64 s_3buf_hits = 0;
        static u64 s_3buf_hits_srgb = 0;
        static u64 s_3buf_dst_created = 0;
        static u64 s_3buf_rej_layout = 0;
        static u64 s_3buf_rej_vsharp = 0;
        static u64 s_3buf_rej_flat = 0;
        static u64 s_3buf_rej_src = 0;
        static u64 s_3buf_rej_dst = 0;
        static u64 s_3buf_rej_same = 0;
        static u64 s_3buf_rej_tm = 0;
        static u64 s_3buf_rej_img = 0;
        static u64 s_3buf_bytes = 0;
        if ((++s_3buf_checks % 10000ULL) == 0ULL && lift_session_log_line) {
            char buf[256];
            std::snprintf(
                buf, sizeof(buf),
                "[CS_IMG_COPY_3BUF] hits=%llu srgb=%llu dst_created=%llu rej_layout=%llu rej_vsharp=%llu rej_flat=%llu "
                "rej_src=%llu rej_dst=%llu rej_same=%llu rej_tm=%llu rej_img=%llu bytes_mb=%llu",
                static_cast<unsigned long long>(s_3buf_hits),
                static_cast<unsigned long long>(s_3buf_hits_srgb),
                static_cast<unsigned long long>(s_3buf_dst_created),
                static_cast<unsigned long long>(s_3buf_rej_layout),
                static_cast<unsigned long long>(s_3buf_rej_vsharp),
                static_cast<unsigned long long>(s_3buf_rej_flat),
                static_cast<unsigned long long>(s_3buf_rej_src),
                static_cast<unsigned long long>(s_3buf_rej_dst),
                static_cast<unsigned long long>(s_3buf_rej_same),
                static_cast<unsigned long long>(s_3buf_rej_tm),
                static_cast<unsigned long long>(s_3buf_rej_img),
                static_cast<unsigned long long>(s_3buf_bytes >> 20));
            lift_session_log_line(buf);
        }

        const Shader::BufferResource* cb_desc = nullptr;
        const Shader::BufferResource* src_desc = nullptr;
        const Shader::BufferResource* dst_desc = nullptr;
        bool layout_ok = true;
        for (const auto& desc : info.buffers) {
            if (!desc.is_formatted && !desc.is_written && cb_desc == nullptr) {
                cb_desc = &desc;
            } else if (desc.is_formatted && !desc.is_written && src_desc == nullptr) {
                src_desc = &desc;
            } else if (desc.is_formatted && desc.is_written && dst_desc == nullptr) {
                dst_desc = &desc;
            } else {
                layout_ok = false;
                break;
            }
        }
        if (!layout_ok || !cb_desc || !src_desc || !dst_desc) {
            ++s_3buf_rej_layout;
            return false;
        }

        const AmdGpu::Buffer cb_buf = cb_desc->GetSharp(info);
        const AmdGpu::Buffer src_buf = src_desc->GetSharp(info);
        const AmdGpu::Buffer dst_buf = dst_desc->GetSharp(info);
        const u32 copy_size = src_buf.GetSize();
        const u64 total_threads = static_cast<u64>(cs_pgm.dim_x) * 64ULL;
        if (src_buf.GetStride() != 4 || dst_buf.GetStride() != 4 ||
            src_buf.GetDataFmt() != AmdGpu::DataFormat::Format32 ||
            dst_buf.GetDataFmt() != AmdGpu::DataFormat::Format32 ||
            src_buf.GetNumberFmt() != dst_buf.GetNumberFmt() ||
            src_buf.add_tid_enable || dst_buf.add_tid_enable ||
            src_buf.swizzle_enable || dst_buf.swizzle_enable ||
            copy_size != dst_buf.GetSize() || copy_size == 0 ||
            (copy_size % 256u) != 0u || cs_pgm.dim_x != (copy_size / 256u) ||
            static_cast<u64>(dst_buf.num_records) < total_threads) {
            ++s_3buf_rej_vsharp;
            return false;
        }

        if (cb_buf.GetSize() < 4 || cb_buf.base_address == 0) {
            ++s_3buf_rej_flat;
            return false;
        }
        const u32 flat0 = *T8::GuestCast<const u32*>(cb_buf.base_address);
        if (static_cast<u64>(flat0) < (total_threads - 1ULL)) {
            ++s_3buf_rej_flat;
            return false;
        }

        const auto src_id = texture_cache.FindImageFromRange(src_buf.base_address, copy_size);
        if (!src_id) {
            ++s_3buf_rej_src;
            return false;
        }
        auto dst_id =
            texture_cache.FindImageFromRange(dst_buf.base_address, copy_size, false);
        bool dst_created = false;
        if (!dst_id && dst_buf.base_address != 0 &&
            dst_buf.base_address != src_buf.base_address) {
            const VideoCore::Image& src_probe = texture_cache.GetImage(src_id);
            if (src_probe.info.guest_size == copy_size && !src_probe.info.props.is_depth) {
                VideoCore::TextureCache::ImageDesc dst_desc{};
                dst_desc.info = src_probe.info;
                dst_desc.info.guest_address = dst_buf.base_address;
                dst_desc.info.meta_info = {};
                dst_desc.info.stencil_addr = 0;
                dst_desc.info.stencil_size = 0;
                dst_desc.type = VideoCore::TextureCache::BindingType::Texture;
                dst_id = texture_cache.FindImage(dst_desc, true);
                dst_created = static_cast<bool>(dst_id);
            }
        }
        if (!dst_id) {
            ++s_3buf_rej_dst;
            return false;
        }
        if (src_id == dst_id) {
            ++s_3buf_rej_same;
            return false;
        }

        VideoCore::Image& src_image = texture_cache.GetImage(src_id);
        VideoCore::Image& dst_image = texture_cache.GetImage(dst_id);
        if (src_image.info.tile_mode != dst_image.info.tile_mode) {
            ++s_3buf_rej_tm;
            return false;
        }
        const vk::Format src_fmt = src_image.info.pixel_format;
        const vk::Format dst_fmt = dst_image.info.pixel_format;
        const bool is_unorm_srgb_pair =
            !src_image.info.props.is_depth && !dst_image.info.props.is_depth &&
            src_image.info.num_bits == 32 && dst_image.info.num_bits == 32 &&
            ((src_fmt == vk::Format::eR8G8B8A8Unorm && dst_fmt == vk::Format::eR8G8B8A8Srgb) ||
             (src_fmt == vk::Format::eR8G8B8A8Srgb && dst_fmt == vk::Format::eR8G8B8A8Unorm) ||
             (src_fmt == vk::Format::eB8G8R8A8Unorm && dst_fmt == vk::Format::eB8G8R8A8Srgb) ||
             (src_fmt == vk::Format::eB8G8R8A8Srgb && dst_fmt == vk::Format::eB8G8R8A8Unorm));
        const bool fmt_compat =
            (src_fmt == dst_fmt) || is_unorm_srgb_pair ||
            (src_image.info.props.is_depth != dst_image.info.props.is_depth &&
             src_image.info.num_bits == 32 && dst_image.info.num_bits == 32);
        if (src_image.info.guest_size != copy_size || dst_image.info.guest_size != copy_size ||
            src_image.info.pitch != dst_image.info.pitch ||
            src_image.info.num_bits != dst_image.info.num_bits || !fmt_compat ||
            src_image.info.size.width != dst_image.info.size.width ||
            src_image.info.size.height != dst_image.info.size.height ||
            src_image.info.size.depth != dst_image.info.size.depth) {
            ++s_3buf_rej_img;
            static u32 s_rej_img_logged = 0;
            if (s_rej_img_logged < 6u && lift_session_log_line) {
                ++s_rej_img_logged;
                char buf[240];
                std::snprintf(
                    buf, sizeof(buf),
                    "[CS_IMG_COPY_REJ_IMG] copy=%u src=(gs=%u p=%u b=%u tm=%u fmt=%u %ux%ux%u d=%u) "
                    "dst=(gs=%u p=%u b=%u tm=%u fmt=%u %ux%ux%u d=%u)",
                    static_cast<unsigned>(copy_size),
                    static_cast<unsigned>(src_image.info.guest_size),
                    static_cast<unsigned>(src_image.info.pitch),
                    static_cast<unsigned>(src_image.info.num_bits),
                    static_cast<unsigned>(src_image.info.tile_mode),
                    static_cast<unsigned>(src_image.info.pixel_format),
                    static_cast<unsigned>(src_image.info.size.width),
                    static_cast<unsigned>(src_image.info.size.height),
                    static_cast<unsigned>(src_image.info.size.depth),
                    static_cast<unsigned>(src_image.info.props.is_depth),
                    static_cast<unsigned>(dst_image.info.guest_size),
                    static_cast<unsigned>(dst_image.info.pitch),
                    static_cast<unsigned>(dst_image.info.num_bits),
                    static_cast<unsigned>(dst_image.info.tile_mode),
                    static_cast<unsigned>(dst_image.info.pixel_format),
                    static_cast<unsigned>(dst_image.info.size.width),
                    static_cast<unsigned>(dst_image.info.size.height),
                    static_cast<unsigned>(dst_image.info.size.depth),
                    static_cast<unsigned>(dst_image.info.props.is_depth));
                lift_session_log_line(buf);
            }
            return false;
        }

#ifdef ME1_MAINT8_DIRECT_COPY
        const bool maint8_ok = instance.IsMaintenance8Supported();
        g_maint8_copy.supported = maint8_ok ? 1 : 0;
        if (src_image.info.props.is_depth == dst_image.info.props.is_depth) {
            ++g_maint8_copy.same_aspect;
            dst_image.CopyImage(src_image);
        } else {
            bool depth_pass_done = false;
#if defined(ME1_DEPTH_TO_R32_PASS) && ME1_DEPTH_TO_R32_PASS
            if (src_image.info.props.is_depth && !dst_image.info.props.is_depth) {
                depth_pass_done =
                    Me1Host::TryDepthToR32Pass(instance, scheduler, src_image, dst_image);
            }
#endif
            if (!depth_pass_done) {
                if (maint8_ok) {
                    ++g_maint8_copy.direct;
                    dst_image.CopyImage(src_image);
                } else {
                    ++g_maint8_copy.buffer;
                    const auto& copy_buffer =
                        buffer_cache.GetUtilityBuffer(VideoCore::MemoryUsage::DeviceLocal);
                    dst_image.CopyImageWithBuffer(src_image, copy_buffer.Handle(), 0);
                }
            }
        }
#else
        if (src_image.info.props.is_depth == dst_image.info.props.is_depth) {
            dst_image.CopyImage(src_image);
        } else {
#if defined(ME1_DEPTH_TO_R32_PASS) && ME1_DEPTH_TO_R32_PASS
            if (!Me1Host::TryDepthToR32Pass(instance, scheduler, src_image, dst_image)) {
                const auto& copy_buffer =
                    buffer_cache.GetUtilityBuffer(VideoCore::MemoryUsage::DeviceLocal);
                dst_image.CopyImageWithBuffer(src_image, copy_buffer.Handle(), 0);
            }
#else
            const auto& copy_buffer =
                buffer_cache.GetUtilityBuffer(VideoCore::MemoryUsage::DeviceLocal);
            dst_image.CopyImageWithBuffer(src_image, copy_buffer.Handle(), 0);
#endif
        }
#endif
        T1285::Written(dst_image.info.guest_address, dst_image.info.guest_size);
        dst_image.flags |= VideoCore::ImageFlagBits::GpuModified;
        dst_image.flags &= ~VideoCore::ImageFlagBits::Dirty;
        ++s_3buf_hits;
        if (dst_created) {
            ++s_3buf_dst_created;
        }
        if (is_unorm_srgb_pair) {
            ++s_3buf_hits_srgb;
        }
        s_3buf_bytes += copy_size;
        return true;
    }
#endif
    if (cs_pgm.num_thread_x.full != 64 || info.buffers.size() != 2 || !info.images.empty()) {
        return false;
    }

    // Those 2 buffers must both be formatted. One must be source and another destination.
    const auto& desc0 = info.buffers[0];
    const auto& desc1 = info.buffers[1];
    if (!desc0.is_formatted || !desc1.is_formatted || desc0.is_written == desc1.is_written) {
        return false;
    }

    // Buffers must have the same size and each thread of the dispatch must copy 1 dword of data
    const AmdGpu::Buffer buf0 = desc0.GetSharp(info);
    const AmdGpu::Buffer buf1 = desc1.GetSharp(info);
    if (buf0.GetSize() != buf1.GetSize() || cs_pgm.dim_x != (buf0.GetSize() / 256)) {
        return false;
    }

    // Find images the buffer alias
    const auto image0_id = texture_cache.FindImageFromRange(buf0.base_address, buf0.GetSize());
    if (!image0_id) {
        return false;
    }
    const auto image1_id =
        texture_cache.FindImageFromRange(buf1.base_address, buf1.GetSize(), false);
    if (!image1_id) {
        return false;
    }

    // Image copy must be valid
    VideoCore::Image& image0 = texture_cache.GetImage(image0_id);
    VideoCore::Image& image1 = texture_cache.GetImage(image1_id);
    if (image0.info.guest_size != image1.info.guest_size ||
        image0.info.pitch != image1.info.pitch || image0.info.guest_size != buf0.GetSize() ||
        image0.info.num_bits != image1.info.num_bits) {
        return false;
    }

    // Perform image copy
    VideoCore::Image& src_image = desc0.is_written ? image1 : image0;
    VideoCore::Image& dst_image = desc0.is_written ? image0 : image1;
    if (src_image.info.props.is_depth == dst_image.info.props.is_depth) {
        dst_image.CopyImage(src_image);
    } else {
        bool depth_pass_done = false;
#if defined(ME1_DEPTH_TO_R32_PASS) && ME1_DEPTH_TO_R32_PASS
        if (src_image.info.props.is_depth && !dst_image.info.props.is_depth) {
            depth_pass_done =
                Me1Host::TryDepthToR32Pass(instance, scheduler, src_image, dst_image);
        }
#endif
        if (!depth_pass_done) {
            if (instance.IsMaintenance8Supported()) {
                dst_image.CopyImage(src_image);
            } else {
                const auto& copy_buffer =
                    buffer_cache.GetUtilityBuffer(VideoCore::MemoryUsage::DeviceLocal);
                dst_image.CopyImageWithBuffer(src_image, copy_buffer.Handle(), 0);
            }
        }
    }
    T1285::Written(dst_image.info.guest_address,dst_image.info.guest_size);
    dst_image.flags |= VideoCore::ImageFlagBits::GpuModified;
    dst_image.flags &= ~VideoCore::ImageFlagBits::Dirty;
    return true;
}

bool Rasterizer::IsComputeImageClear(const Pipeline* pipeline) {
    if (!pipeline->IsCompute()) {
        return false;
    }

    // Ensure shader only has 2 bound buffers
    const auto& cs_pgm = liverpool->GetCsRegs();
    const auto& info = pipeline->GetStage(Shader::LogicalStage::Compute);
    if (cs_pgm.num_thread_x.full != 64 || info.buffers.size() != 2 || !info.images.empty()) {
        return false;
    }

    // From those 2 buffers, first must hold the clear vector and second the image being cleared
    const auto& desc0 = info.buffers[0];
    const auto& desc1 = info.buffers[1];
    if (desc0.is_formatted || !desc1.is_formatted || desc0.is_written || !desc1.is_written) {
        return false;
    }

    // First buffer must have size of vec4 and second the size of a single layer
    const AmdGpu::Buffer buf0 = desc0.GetSharp(info);
    const AmdGpu::Buffer buf1 = desc1.GetSharp(info);
    const u32 buf1_bpp = AmdGpu::NumBitsPerBlock(buf1.GetDataFmt());
    if (buf0.GetSize() != 16 || (cs_pgm.dim_x * 128ULL * (buf1_bpp / 8)) != buf1.GetSize()) {
        return false;
    }

    // Find image the buffer alias
    const auto image1_id =
        texture_cache.FindImageFromRange(buf1.base_address, buf1.GetSize(), false);
    if (!image1_id) {
        return false;
    }

    // Image clear must be valid
    VideoCore::Image& image1 = texture_cache.GetImage(image1_id);
    if (image1.info.guest_size != buf1.GetSize() || image1.info.num_bits != buf1_bpp ||
        image1.info.props.is_depth) {
        return false;
    }

    // Perform image clear
    const float* values = T8::GuestCast<float*>(buf0.base_address);
    const vk::ClearValue clear = {
        .color = {.float32 = std::array<float, 4>{values[0], values[1], values[2], values[3]}},
    };
    const VideoCore::SubresourceRange range = {
        .base =
            {
                .level = 0,
                .layer = 0,
            },
        .extent = image1.info.resources,
    };
    image1.Clear(clear, range);
    T1285::Written(image1.info.guest_address,image1.info.guest_size);
    image1.flags |= VideoCore::ImageFlagBits::GpuModified;
    image1.flags &= ~VideoCore::ImageFlagBits::Dirty;
    return true;
}

void Rasterizer::BindBuffers(const Shader::Info& stage, Shader::Backend::Bindings& binding,
                             Shader::PushData& push_data) {
    T8_CP_PROF_SCOPE(Rasterizer_BindBuffers);
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    const std::uint64_t p1b_t0 = T8::CpProf::ReadTicks();
#endif
    buffer_bindings.clear();

    static unsigned me2_bb_diag_n = 0;
    const bool me2_bb_diag = (me2_bb_diag_n < 16) && me2_rlog_line;
    if (me2_bb_diag) {
        ++me2_bb_diag_n;
        const auto ud = stage.UserData();
        const auto flat = stage.FlatUserData();
        char db[320];
        std::snprintf(db, sizeof db,
            "ME2_VSHARP_STG #%u lstage=%u pgm=%llx pgm_base=%llx ud_n=%zu flat_n=%zu srt_p=%zu srt_dw=%u nb=%zu min=%llx m0=%llx",
            me2_bb_diag_n, (unsigned)stage.l_stage,
            (unsigned long long)stage.pgm_hash,
            (unsigned long long)stage.ProgramBase(),
            ud.size(), flat.size(),
            stage.srt_info.program.size(), stage.srt_info.flattened_bufsize_dw,
            stage.buffers.size(),
            (unsigned long long)Core::MemoryManager::ManagedMinimum,
            (unsigned long long)(T8::mapped.empty() ? 0 : T8::mapped[0].begin));
        me2_rlog_line(db);
        if (ud.size() >= 16) {
            std::snprintf(db, sizeof db,
                "  UD0..7: %08x %08x %08x %08x %08x %08x %08x %08x",
                ud[0], ud[1], ud[2], ud[3], ud[4], ud[5], ud[6], ud[7]);
            me2_rlog_line(db);
            std::snprintf(db, sizeof db,
                "  UD8..F: %08x %08x %08x %08x %08x %08x %08x %08x",
                ud[8], ud[9], ud[10], ud[11], ud[12], ud[13], ud[14], ud[15]);
            me2_rlog_line(db);
        }
    }

    for (const auto& desc : stage.buffers) {
        const auto raw_sharp = desc.inline_cbuf ? desc.inline_cbuf : stage.template ReadUdSharp<AmdGpu::Buffer>(desc.sharp_idx);
        const auto vsharp = desc.GetSharp(stage);
        if (me2_bb_diag) {
            u32 rw[4]{};
            std::memcpy(rw, &raw_sharp, sizeof(rw));
            const auto flat = stage.FlatUserData();
            u32 fw[4]{};
            if (!desc.inline_cbuf && desc.sharp_idx + 4 <= flat.size()) {
                fw[0] = flat[desc.sharp_idx + 0];
                fw[1] = flat[desc.sharp_idx + 1];
                fw[2] = flat[desc.sharp_idx + 2];
                fw[3] = flat[desc.sharp_idx + 3];
            }
            const bool mapped = (vsharp.base_address != 0 && vsharp.GetSize() > 0)
                ? T8::Mapped(vsharp.base_address, vsharp.GetSize()) : false;
            char db[320];
            std::snprintf(db, sizeof db,
                "  BUF si=%u bt=%u inl=%d wr=%d fmt=%d raw=[%08x,%08x,%08x,%08x] flat=[%08x,%08x,%08x,%08x] base=%llx sz=%u str=%u nrec=%u df=%u nf=%u ty=%u val=%d map=%d",
                desc.sharp_idx, (unsigned)desc.buffer_type, (int)(bool)desc.inline_cbuf,
                (int)desc.is_written, (int)desc.is_formatted,
                rw[0], rw[1], rw[2], rw[3], fw[0], fw[1], fw[2], fw[3],
                (unsigned long long)vsharp.base_address, vsharp.GetSize(),
                (unsigned)vsharp.stride, vsharp.num_records,
                (unsigned)vsharp.data_format, (unsigned)vsharp.num_format,
                (unsigned)vsharp.type, (int)vsharp.Valid(), (int)mapped);
            me2_rlog_line(db);
        }
        if (!desc.IsSpecial() && vsharp.base_address != 0 && vsharp.GetSize() > 0) {
            const u64 size = memory->ClampRangeSize(vsharp.base_address, vsharp.GetSize());
            const auto buffer_id = buffer_cache.FindBuffer(vsharp.base_address, size);
            buffer_bindings.emplace_back(buffer_id, vsharp, size);
        } else {
            if (desc.buffer_type == Shader::BufferType::Guest &&
                stage.l_stage == Shader::LogicalStage::Vertex) {
                g_me2_has_null_vs_guest_buf = true;
            }
            buffer_bindings.emplace_back(VideoCore::BufferId{}, vsharp, 0);
        }
    }

    // Second pass to re-bind buffers that were updated after binding
    for (u32 i = 0; i < buffer_bindings.size(); i++) {
        const auto& [buffer_id, vsharp, size] = buffer_bindings[i];
        const auto& desc = stage.buffers[i];
        const u32 alignment = instance.StorageMinAlignment();
        // Buffer is not from the cache, either a special buffer or unbound.
        if (!buffer_id) {
            if (desc.buffer_type == Shader::BufferType::GdsBuffer) {
                const auto* gds_buf = buffer_cache.GetGdsBuffer();
                buffer_infos.emplace_back(gds_buf->Handle(), 0, gds_buf->SizeBytes());
            } else if (desc.buffer_type == Shader::BufferType::Flatbuf) {
                auto& vk_buffer = buffer_cache.GetUtilityBuffer(VideoCore::MemoryUsage::Stream);
                const u32 ubo_size = stage.FlatUserData().size() * sizeof(u32);
                const u64 offset =
                    vk_buffer.Copy(stage.FlatUserData().data(), ubo_size, alignment);
                buffer_infos.emplace_back(vk_buffer.Handle(), offset, ubo_size);
            } else if (desc.buffer_type == Shader::BufferType::ClipPlanes) {
                // Permutations compiled without enabled planes never read the buffer, so the
                // declared binding is satisfied with a null descriptor instead of a copy.
                if (T8_REGS().clipper_control.user_clip_plane_enable == 0) {
#ifdef LIFT_PROFILE_ME2
                    auto& null_cp = buffer_cache.GetUtilityBuffer(VideoCore::MemoryUsage::Stream);
                    constexpr u32 kNullCpSize = 256u;
                    const auto [nc_data, nc_off] = null_cp.Map(kNullCpSize, alignment);
                    std::memset(nc_data, 0, kNullCpSize);
                    if (Candidate115::a) null_cp.Commit();
                    buffer_infos.emplace_back(null_cp.Handle(), nc_off, kNullCpSize);
#else
                    buffer_infos.emplace_back(VK_NULL_HANDLE, 0, VK_WHOLE_SIZE);
#endif
                } else {
                    auto& vk_buffer = buffer_cache.GetUtilityBuffer(VideoCore::MemoryUsage::Stream);
                    std::array<float, AmdGpu::NUM_CLIP_PLANES * 4> planes{};
                    for (u32 i = 0; i < AmdGpu::NUM_CLIP_PLANES; ++i) {
                        const auto& plane = T8_REGS().clip_user_data[i];
                        planes[i * 4 + 0] = std::bit_cast<float>(plane.data_x);
                        planes[i * 4 + 1] = std::bit_cast<float>(plane.data_y);
                        planes[i * 4 + 2] = std::bit_cast<float>(plane.data_z);
                        planes[i * 4 + 3] = std::bit_cast<float>(plane.data_w);
                    }
                    const u32 ubo_size = static_cast<u32>(sizeof(planes));
                    const u64 offset = vk_buffer.Copy(planes.data(), ubo_size, alignment);
                    buffer_infos.emplace_back(vk_buffer.Handle(), offset, ubo_size);
                }
            } else if (desc.buffer_type == Shader::BufferType::BdaPagetable) {
                const auto* bda_buffer = buffer_cache.GetBdaPageTableBuffer();
                buffer_infos.emplace_back(bda_buffer->Handle(), 0, bda_buffer->SizeBytes());
            } else if (desc.buffer_type == Shader::BufferType::FaultBuffer) {
                const auto* fault_buffer = buffer_cache.GetFaultBuffer();
                buffer_infos.emplace_back(fault_buffer->Handle(), 0, fault_buffer->SizeBytes());
            } else if (desc.buffer_type == Shader::BufferType::SharedMemory) {
                auto& lds_buffer = buffer_cache.GetUtilityBuffer(VideoCore::MemoryUsage::Stream);
                const auto& cs_program = liverpool->GetCsRegs();
                const auto lds_size = cs_program.SharedMemSize() * cs_program.NumWorkgroups();
                const auto [data, offset] = lds_buffer.Map(lds_size, alignment);
                std::memset(data, 0, lds_size);
                if(Candidate115::a) lds_buffer.Commit();
                buffer_infos.emplace_back(lds_buffer.Handle(), offset, lds_size);
            } else {
#ifdef LIFT_PROFILE_ME2
                auto& null_gb = buffer_cache.GetUtilityBuffer(VideoCore::MemoryUsage::Stream);
                constexpr u32 kNullGbSize = 256u;
                const auto [ng_data, ng_off] = null_gb.Map(kNullGbSize, alignment);
                std::memset(ng_data, 0, kNullGbSize);
                if (Candidate115::a) null_gb.Commit();
                buffer_infos.emplace_back(null_gb.Handle(), ng_off, kNullGbSize);
#else
                buffer_infos.emplace_back(VK_NULL_HANDLE, 0, VK_WHOLE_SIZE);
#endif
            }
        } else {
            const auto [vk_buffer, offset] = buffer_cache.ObtainBuffer(
                vsharp.base_address, size, desc.is_written, desc.is_formatted, buffer_id);
            const u32 offset_aligned = Common::AlignDown(offset, alignment);
            const u32 adjust = offset - offset_aligned;
            if (adjust % 4 != 0) {
                LOG_WARNING(Render_Vulkan, "Buffer binding {} in shader {:#x} isn't dword aligned",
                            i, stage.pgm_hash);
            }
            push_data.AddOffset(binding.buffer, adjust);
            buffer_infos.emplace_back(vk_buffer->Handle(), offset_aligned, size + adjust);
            if (auto barrier =
                    vk_buffer->GetBarrier(desc.is_written ? vk::AccessFlagBits2::eShaderWrite
                                                          : vk::AccessFlagBits2::eShaderRead,
                                          vk::PipelineStageFlagBits2::eAllCommands)) {
                buffer_barriers.emplace_back(*barrier);
            }
            if (desc.is_written) {
                texture_cache.InvalidateMemoryFromGPU(vsharp.base_address, size);
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
                P1bBumpBcEpoch();
#endif
            }
        }

        auto& set_write = set_writes[set_write_index++];
        set_write.dstSet = VK_NULL_HANDLE;
        set_write.dstBinding = binding.unified++;
        set_write.dstArrayElement = 0;
        set_write.descriptorCount = 1;
        set_write.descriptorType = vk::DescriptorType::eStorageBuffer;
        set_write.pBufferInfo = &buffer_infos.back();
        ++binding.buffer;
    }
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    const std::uint64_t p1b_t1 = T8::CpProf::ReadTicks();
    P1bMeasureBindBuffers(stage, T8_REGS(), buffer_bindings, p1b_t1 - p1b_t0);
#endif
}

namespace {

static_assert(sizeof(AmdGpu::Image) == 32);
static_assert(sizeof(AmdGpu::Sampler) == 16);

[[nodiscard]] inline u64 HashTexL1Key(const std::array<u64, 4>& tsharp_words,
                                      const VideoCore::ImageViewInfo& view_info) noexcept {
    u64 h = tsharp_words[0] ^ (tsharp_words[1] * 0x9e3779b97f4a7c15ULL) ^
            (tsharp_words[2] * 0xbf58476d1ce4e5b9ULL) ^
            (tsharp_words[3] * 0x94d049bb133111ebULL);
    h ^= static_cast<u64>(view_info.type) << 1;
    h ^= static_cast<u64>(view_info.format) << 9;
    h ^= static_cast<u64>(view_info.range.base.level) << 21;
    h ^= static_cast<u64>(view_info.range.extent.levels) << 27;
    h ^= static_cast<u64>(view_info.range.base.layer) << 33;
    h ^= static_cast<u64>(view_info.range.extent.layers) << 45;
    h ^= static_cast<u64>(view_info.is_storage) << 63;
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    return h;
}

[[nodiscard]] inline u64 HashSamplerL1Key(const std::array<u64, 2>& ssharp_words,
                                          VAddr ta_bc_addr) noexcept {
    u64 h = ssharp_words[0] ^ (ssharp_words[1] * 0x9e3779b97f4a7c15ULL) ^
            (ta_bc_addr * 0xbf58476d1ce4e5b9ULL);
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    return h;
}

#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_MEMO
constexpr std::size_t P1B_TEX_SETS = 128;
constexpr std::size_t P1B_TEX_WAYS = 2;

struct P1bTexResolvedImage {
    VideoCore::ImageId image_id{};
    u64 image_uid{};
    vk::ImageView vk_view{VK_NULL_HANDLE};
    vk::ImageLayout expected_layout{vk::ImageLayout::eShaderReadOnlyOptimal};
    VideoCore::SubresourceRange range{};
    VAddr guest_addr{};
    u64 guest_size{};
    bool is_null{false};
};

struct P1bTexEntry {
    const void* owner{};
    const Shader::Info* stage_ptr{};
    u64 key_hash{};
    u64 tc_epoch{};
    u64 pgm_hash{};
    VAddr ta_bc_addr{};
    u16 num_images{};
    u16 num_image_bindings{};
    u16 num_samplers{};
    bool valid{false};

    std::array<std::array<u64, 4>, Shader::NUM_IMAGES> raw_tsharp_words{};
    std::array<std::array<u64, 2>, Shader::NUM_SAMPLERS> raw_ssharp_words{};

    std::array<u8, Shader::NUM_IMAGES> array_sizes{};
    std::array<P1bTexResolvedImage, Shader::NUM_IMAGES> images{};
    std::array<vk::Sampler, Shader::NUM_SAMPLERS> samplers{};
};

struct P1bTexStackInput {
    u64 key_hash;
    u16 num_images;
    u16 num_samplers;
    std::array<std::array<u64, 4>, Shader::NUM_IMAGES> raw_tsharp_words;
    std::array<std::array<u64, 2>, Shader::NUM_SAMPLERS> raw_ssharp_words;
};

struct P1bTexLastSlot {
    u16 set{0};
    u8 way{0};
    bool valid{false};
};

struct P1bTexCache {
    std::array<std::array<P1bTexEntry, P1B_TEX_WAYS>, P1B_TEX_SETS> sets{};
    std::array<u8, P1B_TEX_SETS> next_way{};
    std::array<P1bTexLastSlot, Shader::MaxStageTypes> last_by_stage{};
};

P1bTexCache g_p1b_tex_memo{};

#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
struct P1bTexVerifyStats {
    std::atomic<std::uint64_t> calls{0};
    std::atomic<std::uint64_t> eligible{0};
    std::atomic<std::uint64_t> hit1{0};
    std::atomic<std::uint64_t> hit64{0};
    std::atomic<std::uint64_t> miss{0};
    std::atomic<std::uint64_t> mismatches{0};
    std::atomic<std::uint64_t> mismatch_mask{0};
    std::atomic<std::uint64_t> ticks_key{0};
};

P1bTexVerifyStats g_p1b_tex_verify{};

struct P1bTexVerifyShadow {
    u32 unified{};
    u32 bound_count{};
    u32 info_count{};
    u32 write_count{};
    std::array<VideoCore::ImageId, Shader::NUM_IMAGES> bound_images{};
    std::array<vk::DescriptorImageInfo, Shader::NUM_IMAGES + Shader::NUM_SAMPLERS> image_infos{};
    std::array<vk::WriteDescriptorSet, Shader::NUM_IMAGES + Shader::NUM_SAMPLERS> set_writes{};
    std::array<u32, Shader::NUM_IMAGES + Shader::NUM_SAMPLERS> info_offsets{};
};
#endif

[[nodiscard]] inline u64 P1bTexMixU64(u64 h, u64 v) noexcept {
    h ^= v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
    return h;
}

[[nodiscard]] inline u64 P1bTexFinalizeHash(u64 h) noexcept {
    h ^= h >> 33;
    h *= 0xff51afd7ed558ccdULL;
    h ^= h >> 33;
    h *= 0xc4ceb9fe1a85ec53ULL;
    h ^= h >> 33;
    return h;
}

[[nodiscard]] inline std::array<u64, 4> P1bTexReadRawImage(const u32* flat, u32 sharp_idx,
                                                             bool is_r128) noexcept {
    std::array<u64, 4> words{};
    if (!is_r128) {
        std::memcpy(words.data(), flat + sharp_idx, 32);
    } else {
        std::memcpy(words.data(), flat + sharp_idx, 16);
    }
    return words;
}

[[nodiscard]] inline bool P1bTexRawImageEquals(const u32* flat, u32 sharp_idx, bool is_r128,
                                               const std::array<u64, 4>& expected) noexcept {
    std::array<u64, 2> lo{};
    std::memcpy(lo.data(), flat + sharp_idx, 16);
    if (lo[0] != expected[0] || lo[1] != expected[1]) {
        return false;
    }
    if (!is_r128) {
        std::array<u64, 2> hi{};
        std::memcpy(hi.data(), flat + sharp_idx + 4, 16);
        if (hi[0] != expected[2] || hi[1] != expected[3]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline std::array<u64, 2> P1bTexReadRawSampler(const u32* flat,
                                                               u32 sharp_idx) noexcept {
    std::array<u64, 2> words{};
    std::memcpy(words.data(), flat + sharp_idx, 16);
    return words;
}

[[nodiscard]] inline bool P1bTexRawSamplerEquals(const u32* flat, u32 sharp_idx,
                                                 const std::array<u64, 2>& expected) noexcept {
    std::array<u64, 2> words{};
    std::memcpy(words.data(), flat + sharp_idx, 16);
    return words[0] == expected[0] && words[1] == expected[1];
}

inline void P1bTexInvalidateLast(const Shader::Info& stage) noexcept {
    const u32 stage_slot = static_cast<u32>(stage.l_stage);
    if (stage_slot < Shader::MaxStageTypes) {
        g_p1b_tex_memo.last_by_stage[stage_slot].valid = false;
    }
}

[[nodiscard]] P1bTexEntry* P1bTexTryHit1(const void* owner, const Shader::Info& stage,
                                         u64 tc_epoch, VAddr ta_bc_addr) noexcept {
    const u32 stage_slot = static_cast<u32>(stage.l_stage);
    if (stage_slot >= Shader::MaxStageTypes) {
        return nullptr;
    }
    const auto last = g_p1b_tex_memo.last_by_stage[stage_slot];
    if (!last.valid) {
        return nullptr;
    }
    P1bTexEntry& e = g_p1b_tex_memo.sets[last.set][last.way];
    const std::size_t num_images = stage.images.size();
    const std::size_t num_samplers = stage.samplers.size();
    if (!e.valid || e.tc_epoch != tc_epoch || e.owner != owner || e.stage_ptr != &stage ||
        e.pgm_hash != stage.pgm_hash || e.ta_bc_addr != ta_bc_addr ||
        e.num_images != num_images || e.num_samplers != num_samplers) {
        return nullptr;
    }
    const u32* const flat = stage.FlatUserData().data();
    for (std::size_t i = 0; i < num_images; ++i) {
        const auto& img_desc = stage.images[i];
        if (!P1bTexRawImageEquals(flat, img_desc.sharp_idx, img_desc.is_r128,
                                  e.raw_tsharp_words[i])) {
            return nullptr;
        }
    }
    for (std::size_t j = 0; j < num_samplers; ++j) {
        const auto& smp = stage.samplers[j];
        if (!smp.is_inline_sampler &&
            !P1bTexRawSamplerEquals(flat, smp.sharp_idx, e.raw_ssharp_words[j])) {
            return nullptr;
        }
    }
    return &e;
}

[[nodiscard]] bool P1bTexBuildRawKey(const Shader::Info& stage, VAddr ta_bc_addr,
                                     P1bTexStackInput& out) noexcept {
    const std::size_t num_images = stage.images.size();
    const std::size_t num_samplers = stage.samplers.size();
    if (num_images > Shader::NUM_IMAGES || num_samplers > Shader::NUM_SAMPLERS) {
        return false;
    }

    out.num_images = static_cast<u16>(num_images);
    out.num_samplers = static_cast<u16>(num_samplers);

    u64 h = 0xcbf29ce484222325ULL;
    h = P1bTexMixU64(h, stage.pgm_hash);
    h = P1bTexMixU64(h, (static_cast<u64>(num_images) << 16) | static_cast<u64>(num_samplers));
    h = P1bTexMixU64(h, ta_bc_addr);

    const u32* const flat = stage.FlatUserData().data();
    for (std::size_t i = 0; i < num_images; ++i) {
        const auto& image_desc = stage.images[i];
        if (image_desc.is_written) {
            return false;
        }
        const auto words = P1bTexReadRawImage(flat, image_desc.sharp_idx, image_desc.is_r128);
        out.raw_tsharp_words[i] = words;
        h = P1bTexMixU64(h, words[0]);
        h = P1bTexMixU64(h, words[1]);
        if (!image_desc.is_r128) {
            h = P1bTexMixU64(h, words[2]);
            h = P1bTexMixU64(h, words[3]);
        }
    }

    for (std::size_t j = 0; j < num_samplers; ++j) {
        const auto& sampler = stage.samplers[j];
        if (sampler.is_inline_sampler) {
            out.raw_ssharp_words[j] = {0, 0};
            continue;
        }
        const auto words = P1bTexReadRawSampler(flat, sampler.sharp_idx);
        out.raw_ssharp_words[j] = words;
        h = P1bTexMixU64(h, words[0]);
        h = P1bTexMixU64(h, words[1]);
    }

    out.key_hash = P1bTexFinalizeHash(h);
    return true;
}

[[nodiscard]] bool P1bTexMatchesRawKey(const P1bTexEntry& e, const void* owner,
                                       const Shader::Info& stage, u64 tc_epoch, VAddr ta_bc_addr,
                                       const P1bTexStackInput& in) noexcept {
    if (!e.valid || e.key_hash != in.key_hash || e.tc_epoch != tc_epoch || e.owner != owner ||
        e.stage_ptr != &stage || e.pgm_hash != stage.pgm_hash || e.ta_bc_addr != ta_bc_addr ||
        e.num_images != in.num_images || e.num_samplers != in.num_samplers) {
        return false;
    }
    for (u16 i = 0; i < in.num_images; ++i) {
        if (e.raw_tsharp_words[i] != in.raw_tsharp_words[i]) {
            return false;
        }
    }
    for (u16 j = 0; j < in.num_samplers; ++j) {
        if (e.raw_ssharp_words[j] != in.raw_ssharp_words[j]) {
            return false;
        }
    }
    return true;
}

[[nodiscard]] inline std::size_t P1bTexSetIndex(u64 key_hash) noexcept {
    return static_cast<std::size_t>((key_hash ^ (key_hash >> 32)) & (P1B_TEX_SETS - 1));
}

[[nodiscard]] P1bTexEntry* P1bTexLookupSet(const void* owner, const Shader::Info& stage,
                                           u64 tc_epoch, VAddr ta_bc_addr,
                                           const P1bTexStackInput& in) noexcept {
    const std::size_t set_idx = P1bTexSetIndex(in.key_hash);
    auto& set = g_p1b_tex_memo.sets[set_idx];
    for (std::size_t w = 0; w < P1B_TEX_WAYS; ++w) {
        if (P1bTexMatchesRawKey(set[w], owner, stage, tc_epoch, ta_bc_addr, in)) {
            const u32 stage_slot = static_cast<u32>(stage.l_stage);
            if (stage_slot < Shader::MaxStageTypes) {
                g_p1b_tex_memo.last_by_stage[stage_slot] = {
                    static_cast<u16>(set_idx), static_cast<u8>(w), true};
            }
            g_p1b_tex_memo.next_way[set_idx] = static_cast<u8>(w ^ 1u);
            return &set[w];
        }
    }
    return nullptr;
}

[[nodiscard]] bool P1bTexValidateHitGuards(const P1bTexEntry& e, u64 tc_epoch,
                                          VideoCore::TextureCache& texture_cache) noexcept {
    if (e.tc_epoch != tc_epoch) {
        return false;
    }
    for (u16 k = 0; k < e.num_image_bindings; ++k) {
        const auto& ri = e.images[k];
        if (ri.is_null) {
            continue;
        }
        if (!texture_cache.IsUpToDate(ri.image_id)) {
            texture_cache.UpdateImage(ri.image_id);
            if (texture_cache.GetEpoch() != tc_epoch) {
                return false;
            }
        }
        const auto& img = texture_cache.GetImage(ri.image_id);
        if (img.image_uid != ri.image_uid || img.binding.needs_rebind || img.binding.is_target ||
            img.binding.force_general) {
            return false;
        }
    }
    return true;
}

#ifndef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
template <typename ImageInfosT, typename BoundImagesT, typename SetWritesT>
void P1bTexReplayHit(const P1bTexEntry& e, Shader::Backend::Bindings& binding,
                     VideoCore::TextureCache& texture_cache, u64 current_tick,
                     ImageInfosT& image_infos, BoundImagesT& bound_images,
                     SetWritesT& set_writes, u32& set_write_index) noexcept {
    const u32 first_image_idx = static_cast<u32>(image_infos.size());
    for (u16 k = 0; k < e.num_image_bindings; ++k) {
        const auto& ri = e.images[k];
        if (ri.is_null) {
            image_infos.emplace_back(VK_NULL_HANDLE, VK_NULL_HANDLE, vk::ImageLayout::eGeneral);
            continue;
        }
        auto& img = texture_cache.GetImage(ri.image_id);
        img.tick_accessed_last = current_tick;
        img.binding.is_bound = 1u;
        T1285::Written(ri.guest_addr, ri.guest_size);
        bound_images.emplace_back(ri.image_id);
        img.Transit(ri.expected_layout, vk::AccessFlagBits2::eShaderRead, ri.range);
        img.usage.texture |= 1u;
        image_infos.emplace_back(VK_NULL_HANDLE, ri.vk_view, img.backing->state.layout);
    }

    u32 image_info_idx = first_image_idx;
    for (u16 i = 0; i < e.num_images; ++i) {
        const u32 array_size = e.array_sizes[i];
        auto& set_write = set_writes[set_write_index++];
        set_write.dstSet = VK_NULL_HANDLE;
        set_write.dstBinding = binding.unified;
        set_write.dstArrayElement = 0;
        set_write.descriptorCount = array_size;
        set_write.descriptorType = vk::DescriptorType::eSampledImage;
        set_write.pImageInfo = &image_infos[image_info_idx];
        image_info_idx += array_size;
        binding.unified += array_size;
    }

    for (u16 j = 0; j < e.num_samplers; ++j) {
        image_infos.emplace_back(e.samplers[j], VK_NULL_HANDLE, vk::ImageLayout::eGeneral);
        auto& set_write = set_writes[set_write_index++];
        set_write.dstSet = VK_NULL_HANDLE;
        set_write.dstBinding = binding.unified++;
        set_write.dstArrayElement = 0;
        set_write.descriptorCount = 1;
        set_write.descriptorType = vk::DescriptorType::eSampler;
        set_write.pImageInfo = &image_infos.back();
    }
}
#else
void P1bTexBuildShadow(const P1bTexEntry& e, u32 prev_unified, P1bTexVerifyShadow& shadow) noexcept {
    shadow.unified = prev_unified;
    shadow.bound_count = 0;
    shadow.info_count = 0;
    shadow.write_count = 0;

    for (u16 k = 0; k < e.num_image_bindings; ++k) {
        const auto& ri = e.images[k];
        if (ri.is_null) {
            shadow.image_infos[shadow.info_count++] =
                vk::DescriptorImageInfo{VK_NULL_HANDLE, VK_NULL_HANDLE, vk::ImageLayout::eGeneral};
        } else {
            shadow.bound_images[shadow.bound_count++] = ri.image_id;
            shadow.image_infos[shadow.info_count++] =
                vk::DescriptorImageInfo{VK_NULL_HANDLE, ri.vk_view, ri.expected_layout};
        }
    }

    u32 info_off = 0;
    for (u16 i = 0; i < e.num_images; ++i) {
        const u32 array_size = e.array_sizes[i];
        auto& sw = shadow.set_writes[shadow.write_count];
        sw.dstSet = VK_NULL_HANDLE;
        sw.dstBinding = shadow.unified;
        sw.dstArrayElement = 0;
        sw.descriptorCount = array_size;
        sw.descriptorType = vk::DescriptorType::eSampledImage;
        shadow.info_offsets[shadow.write_count] = info_off;
        ++shadow.write_count;
        info_off += array_size;
        shadow.unified += array_size;
    }

    for (u16 j = 0; j < e.num_samplers; ++j) {
        const u32 sampler_off = shadow.info_count;
        shadow.image_infos[shadow.info_count++] =
            vk::DescriptorImageInfo{e.samplers[j], VK_NULL_HANDLE, vk::ImageLayout::eGeneral};
        auto& sw = shadow.set_writes[shadow.write_count];
        sw.dstSet = VK_NULL_HANDLE;
        sw.dstBinding = shadow.unified++;
        sw.dstArrayElement = 0;
        sw.descriptorCount = 1;
        sw.descriptorType = vk::DescriptorType::eSampler;
        shadow.info_offsets[shadow.write_count] = sampler_off;
        ++shadow.write_count;
    }
}

template <typename ImageInfosT, typename BoundImagesT, typename SetWritesT>
void P1bTexVerifyCompare(const P1bTexEntry& e, const P1bTexVerifyShadow& shadow,
                         const Shader::Backend::Bindings& binding,
                         VideoCore::TextureCache& texture_cache,
                         const ImageInfosT& image_infos, const BoundImagesT& bound_images,
                         const SetWritesT& set_writes, u32 set_write_index, u32 prev_image_infos,
                         u32 prev_bound_images, u32 prev_set_writes) noexcept {
    std::uint64_t mm_mask = 0;
    if (binding.unified != shadow.unified) {
        mm_mask |= 0x01ULL;
    }

    const u32 actual_bound = static_cast<u32>(bound_images.size()) - prev_bound_images;
    if (actual_bound != shadow.bound_count) {
        mm_mask |= 0x02ULL;
    } else {
        for (u32 i = 0; i < actual_bound; ++i) {
            if (bound_images[prev_bound_images + i] != shadow.bound_images[i]) {
                mm_mask |= 0x02ULL;
                break;
            }
        }
    }

    const u32 actual_infos = static_cast<u32>(image_infos.size()) - prev_image_infos;
    if (actual_infos != shadow.info_count) {
        mm_mask |= 0x04ULL;
    } else {
        for (u32 k = 0; k < e.num_image_bindings; ++k) {
            const auto& act = image_infos[prev_image_infos + k];
            const auto& exp = shadow.image_infos[k];
            if (act.sampler != exp.sampler || act.imageView != exp.imageView ||
                act.imageLayout != exp.imageLayout) {
                mm_mask |= 0x04ULL;
                break;
            }
        }
        for (u32 j = 0; j < e.num_samplers; ++j) {
            const auto& act = image_infos[prev_image_infos + e.num_image_bindings + j];
            const auto& exp = shadow.image_infos[e.num_image_bindings + j];
            if (act.sampler != exp.sampler || act.imageView != exp.imageView ||
                act.imageLayout != exp.imageLayout) {
                mm_mask |= 0x08ULL;
                break;
            }
        }
    }

    const u32 actual_writes = set_write_index - prev_set_writes;
    if (actual_writes != shadow.write_count) {
        mm_mask |= 0x10ULL;
    } else {
        const vk::DescriptorImageInfo* base_info =
            (actual_infos > 0) ? &image_infos[prev_image_infos] : nullptr;
        for (u32 w = 0; w < actual_writes; ++w) {
            const auto& act = set_writes[prev_set_writes + w];
            const auto& exp = shadow.set_writes[w];
            if (act.dstSet != exp.dstSet || act.dstBinding != exp.dstBinding ||
                act.dstArrayElement != exp.dstArrayElement ||
                act.descriptorCount != exp.descriptorCount ||
                act.descriptorType != exp.descriptorType ||
                base_info == nullptr ||
                static_cast<u32>(act.pImageInfo - base_info) != shadow.info_offsets[w]) {
                mm_mask |= 0x10ULL;
                break;
            }
        }
    }

    for (u16 k = 0; k < e.num_image_bindings; ++k) {
        const auto& ri = e.images[k];
        if (ri.is_null) {
            continue;
        }
        const auto& img = texture_cache.GetImage(ri.image_id);
        if (!img.binding.is_bound || !img.usage.texture ||
            img.info.guest_address != ri.guest_addr || img.info.guest_size != ri.guest_size) {
            mm_mask |= 0x20ULL;
            break;
        }
    }

    if (mm_mask != 0) {
        g_p1b_tex_verify.mismatches.fetch_add(1, std::memory_order_relaxed);
        g_p1b_tex_verify.mismatch_mask.fetch_or(mm_mask, std::memory_order_relaxed);
    }
}
#endif

template <typename ImageBindingsT, typename ImageInfosT, typename SetWritesT>
void P1bTexCapture(const void* owner, const Shader::Info& stage, VAddr ta_bc_addr,
                   const P1bTexStackInput& in, VideoCore::TextureCache& texture_cache,
                   const ImageBindingsT& image_bindings, const ImageInfosT& image_infos,
                   const SetWritesT& set_writes, u32 set_write_index, u32 prev_image_infos,
                   u32 prev_set_writes) noexcept {
    const u32 num_bindings = static_cast<u32>(image_bindings.size());
    const u32 expected_writes = static_cast<u32>(in.num_images) + static_cast<u32>(in.num_samplers);
    const u32 expected_infos = num_bindings + static_cast<u32>(in.num_samplers);
    if (num_bindings > Shader::NUM_IMAGES ||
        (set_write_index - prev_set_writes) != expected_writes ||
        (static_cast<u32>(image_infos.size()) - prev_image_infos) != expected_infos) {
        P1bTexInvalidateLast(stage);
        return;
    }

    const std::size_t set_idx = P1bTexSetIndex(in.key_hash);
    auto& set = g_p1b_tex_memo.sets[set_idx];
    std::size_t dst_way = g_p1b_tex_memo.next_way[set_idx];
    for (std::size_t w = 0; w < P1B_TEX_WAYS; ++w) {
        if (!set[w].valid ||
            (set[w].key_hash == in.key_hash && set[w].owner == owner &&
             set[w].stage_ptr == &stage && set[w].pgm_hash == stage.pgm_hash &&
             set[w].ta_bc_addr == ta_bc_addr && set[w].num_images == in.num_images &&
             set[w].num_samplers == in.num_samplers)) {
            dst_way = w;
            break;
        }
    }

    P1bTexEntry& e = set[dst_way];
    u32 binding_cursor = 0;
    for (u16 i = 0; i < in.num_images; ++i) {
        const u32 arr_sz = set_writes[prev_set_writes + i].descriptorCount;
        if (arr_sz == 0 || arr_sz > 255u || binding_cursor + arr_sz > num_bindings) {
            e.valid = false;
            P1bTexInvalidateLast(stage);
            return;
        }
        e.array_sizes[i] = static_cast<u8>(arr_sz);

        const auto tsharp = stage.images[i].GetSharp(stage);
        const bool is_zero_tsharp =
            (tsharp.Address() == 0 || tsharp.GetDataFmt() == AmdGpu::DataFormat::FormatInvalid);
        for (u32 m = 0; m < arr_sz; ++m) {
            const u32 k = binding_cursor + m;
            const auto& b = image_bindings[k];
            if (!b.image_id) {
                if (!is_zero_tsharp) {
                    e.valid = false;
                    P1bTexInvalidateLast(stage);
                    return;
                }
                e.images[k] = P1bTexResolvedImage{.is_null = true};
                continue;
            }
            const auto& img = texture_cache.GetImage(b.image_id);
            if (img.binding.needs_rebind || img.binding.is_target || img.binding.force_general) {
                e.valid = false;
                P1bTexInvalidateLast(stage);
                return;
            }
            const vk::ImageLayout expected = img.info.props.is_depth
                                                 ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
                                                 : vk::ImageLayout::eShaderReadOnlyOptimal;
            if (img.backing->state.layout != expected) {
                e.valid = false;
                P1bTexInvalidateLast(stage);
                return;
            }
            e.images[k] = P1bTexResolvedImage{
                .image_id = b.image_id,
                .image_uid = img.image_uid,
                .vk_view = image_infos[prev_image_infos + k].imageView,
                .expected_layout = expected,
                .range = b.range,
                .guest_addr = img.info.guest_address,
                .guest_size = img.info.guest_size,
                .is_null = false,
            };
        }
        binding_cursor += arr_sz;
    }
    if (binding_cursor != num_bindings) {
        e.valid = false;
        P1bTexInvalidateLast(stage);
        return;
    }

    for (u16 j = 0; j < in.num_samplers; ++j) {
        e.samplers[j] = image_infos[prev_image_infos + num_bindings + j].sampler;
    }
    for (u16 i = 0; i < in.num_images; ++i) {
        e.raw_tsharp_words[i] = in.raw_tsharp_words[i];
    }
    for (u16 j = 0; j < in.num_samplers; ++j) {
        e.raw_ssharp_words[j] = in.raw_ssharp_words[j];
    }

    e.owner = owner;
    e.stage_ptr = &stage;
    e.key_hash = in.key_hash;
    e.tc_epoch = texture_cache.GetEpoch();
    e.pgm_hash = stage.pgm_hash;
    e.ta_bc_addr = ta_bc_addr;
    e.num_images = in.num_images;
    e.num_image_bindings = static_cast<u16>(num_bindings);
    e.num_samplers = in.num_samplers;
    e.valid = true;

    g_p1b_tex_memo.next_way[set_idx] = static_cast<u8>(dst_way ^ 1u);
    const u32 stage_slot = static_cast<u32>(stage.l_stage);
    if (stage_slot < Shader::MaxStageTypes) {
        g_p1b_tex_memo.last_by_stage[stage_slot] = {
            static_cast<u16>(set_idx), static_cast<u8>(dst_way), true};
    }
}
#endif // ME1_ORBIS_RHI_P1B_BINDTEX_MEMO

} // namespace

#if defined(ME1_ORBIS_RHI_P1B_BINDTEX_MEMO) && defined(ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY)
extern "C" void orbis_rhi_p1b_tex_take(std::uint64_t* tot, std::uint64_t* el, std::uint64_t* h1,
                                       std::uint64_t* h64, std::uint64_t* miss,
                                       std::uint64_t* mismatches, std::uint64_t* mismatch_mask,
                                       std::uint64_t* kns) noexcept {
    *tot = g_p1b_tex_verify.calls.exchange(0, std::memory_order_relaxed);
    *el = g_p1b_tex_verify.eligible.exchange(0, std::memory_order_relaxed);
    *h1 = g_p1b_tex_verify.hit1.exchange(0, std::memory_order_relaxed);
    *h64 = g_p1b_tex_verify.hit64.exchange(0, std::memory_order_relaxed);
    *miss = g_p1b_tex_verify.miss.exchange(0, std::memory_order_relaxed);
    *mismatches = g_p1b_tex_verify.mismatches.exchange(0, std::memory_order_relaxed);
    *mismatch_mask = g_p1b_tex_verify.mismatch_mask.exchange(0, std::memory_order_relaxed);
    *kns = T8::CpProf::TicksToNs(g_p1b_tex_verify.ticks_key.exchange(0, std::memory_order_relaxed));
}
#endif

void Rasterizer::BindTextures(const Shader::Info& stage, Shader::Backend::Bindings& binding) {
    T8_CP_PROF_SCOPE(Rasterizer_BindTextures);
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    const std::uint64_t p1b_t0 = T8::CpProf::ReadTicks();
#endif
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_MEMO
    P1bTexStackInput p1b_in;
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
    g_p1b_tex_verify.calls.fetch_add(1, std::memory_order_relaxed);
    const std::uint64_t p1b_tk0 = T8::CpProf::ReadTicks();
#endif
    const VAddr p1b_ta_bc_addr = T8_REGS().ta_bc_base.Address();
    const u64 p1b_tc_epoch = texture_cache.GetEpoch();
    bool p1b_eligible = false;
    P1bTexEntry* p1b_hit_entry = P1bTexTryHit1(this, stage, p1b_tc_epoch, p1b_ta_bc_addr);
    if (p1b_hit_entry != nullptr) {
        p1b_eligible = true;
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
        const std::uint64_t p1b_tk1 = T8::CpProf::ReadTicks();
        g_p1b_tex_verify.ticks_key.fetch_add(p1b_tk1 - p1b_tk0, std::memory_order_relaxed);
        g_p1b_tex_verify.eligible.fetch_add(1, std::memory_order_relaxed);
#endif
        if (P1bTexValidateHitGuards(*p1b_hit_entry, p1b_tc_epoch, texture_cache)) {
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
            g_p1b_tex_verify.hit1.fetch_add(1, std::memory_order_relaxed);
            g_p1b_tex_verify.hit64.fetch_add(1, std::memory_order_relaxed);
#else
            P1bTexReplayHit(*p1b_hit_entry, binding, texture_cache, scheduler.CurrentTick(),
                            image_infos, bound_images, set_writes, set_write_index);
            return;
#endif
        } else {
            p1b_hit_entry->valid = false;
            P1bTexInvalidateLast(stage);
            p1b_hit_entry = nullptr;
            p1b_eligible = P1bTexBuildRawKey(stage, p1b_ta_bc_addr, p1b_in);
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
            g_p1b_tex_verify.miss.fetch_add(1, std::memory_order_relaxed);
#endif
        }
    } else {
        p1b_eligible = P1bTexBuildRawKey(stage, p1b_ta_bc_addr, p1b_in);
        if (!p1b_eligible) {
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
            const std::uint64_t p1b_tk1 = T8::CpProf::ReadTicks();
            g_p1b_tex_verify.ticks_key.fetch_add(p1b_tk1 - p1b_tk0, std::memory_order_relaxed);
#endif
            P1bTexInvalidateLast(stage);
        } else {
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
            g_p1b_tex_verify.eligible.fetch_add(1, std::memory_order_relaxed);
#endif
            p1b_hit_entry = P1bTexLookupSet(this, stage, p1b_tc_epoch, p1b_ta_bc_addr, p1b_in);
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
            const std::uint64_t p1b_tk1 = T8::CpProf::ReadTicks();
            g_p1b_tex_verify.ticks_key.fetch_add(p1b_tk1 - p1b_tk0, std::memory_order_relaxed);
#endif
            if (p1b_hit_entry != nullptr) {
                if (P1bTexValidateHitGuards(*p1b_hit_entry, p1b_tc_epoch, texture_cache)) {
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
                    g_p1b_tex_verify.hit64.fetch_add(1, std::memory_order_relaxed);
#else
                    P1bTexReplayHit(*p1b_hit_entry, binding, texture_cache, scheduler.CurrentTick(),
                                    image_infos, bound_images, set_writes, set_write_index);
                    return;
#endif
                } else {
                    p1b_hit_entry->valid = false;
                    P1bTexInvalidateLast(stage);
                    p1b_hit_entry = nullptr;
                }
            }
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
            if (p1b_hit_entry == nullptr) {
                g_p1b_tex_verify.miss.fetch_add(1, std::memory_order_relaxed);
            }
#endif
        }
    }
    const u32 p1b_prev_image_infos = static_cast<u32>(image_infos.size());
    const u32 p1b_prev_bound_images = static_cast<u32>(bound_images.size());
    const u32 p1b_prev_set_writes = set_write_index;
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
    P1bTexVerifyShadow p1b_shadow{};
    if (p1b_hit_entry != nullptr) {
        P1bTexBuildShadow(*p1b_hit_entry, binding.unified, p1b_shadow);
    }
#endif
#endif
#ifdef LIFT_PC_SAMPLER
    auto repeat_hash = RepeatHashSeed;
    RepeatHashWord(repeat_hash, stage.pgm_hash);
    RepeatHashWord(repeat_hash, stage.images.size());
#endif
    CP_UPSTREAM_MEASURE(BindingsClear, image_bindings.clear());
    const u32 first_image_idx = image_infos.size();
    const u64 tc_epoch = texture_cache.GetEpoch();
    const auto hash_mode = T8::Diag::Get(T8_DIAG_HASH);
    const bool allow_tex_l1_mode = (hash_mode == T8_HASH_OFF || hash_mode == T8_HASH_TRACKED);
    // For loading/storing to explicit mip levels, when no native instruction support, bind an array
    // of descriptors consecutively, 1 for each mip level. The shader can index this with LOD
    // operand.
    // This array holds the size of each consecutive array with the number of bindings consumed.
    // This is currently always 1 for anything other than mip fallback arrays.
    boost::container::small_vector<u32, 8> image_descriptor_array_sizes;

    for (const auto& image_desc : stage.images) {
        const auto tsharp = image_desc.GetSharp(stage);
#ifdef LIFT_PC_SAMPLER
        for (auto word : std::bit_cast<std::array<u64, 4>>(tsharp)) {
            RepeatHashWord(repeat_hash, word);
        }
#endif

        const auto data_fmt = tsharp.GetDataFmt();
        const auto num_fmt = tsharp.GetNumberFmt();
        if (tsharp.Address() == 0 || data_fmt == AmdGpu::DataFormat::FormatInvalid) {
            CP_UPSTREAM_MEASURE(BindingsAppend, image_bindings.emplace_back());
            image_descriptor_array_sizes.push_back(1);
            continue;
        }

        if (CP_UPSTREAM_MEASURE(ValidateTsharp,
                                !memory->IsValidGpuMapping(tsharp.Address(), 0) ||
                                    tsharp.pitch < tsharp.width ||
                                    !magic_enum::enum_contains(data_fmt) ||
                                    !magic_enum::enum_contains(num_fmt))) {
            LOG_WARNING(Render_Vulkan,
                        "Rejecting invalid T# address={:#x}, pitch={}, width={}, "
                        "data_format={}, num_format={}",
                        tsharp.Address(), tsharp.pitch, tsharp.width, static_cast<u32>(data_fmt),
                        static_cast<u32>(num_fmt));
            CP_UPSTREAM_MEASURE(BindingsAppend, image_bindings.emplace_back());
            image_descriptor_array_sizes.push_back(1);
            continue;
        }

        const Shader::MipStorageFallbackMode mip_fallback_mode = image_desc.mip_fallback_mode;
        const u32 num_bindings = image_desc.NumBindings(stage);
        const auto tsharp_words = std::bit_cast<std::array<u64, 4>>(tsharp);
        const VideoCore::ImageViewInfo base_view_info{tsharp, image_desc};

        for (auto i = 0; i < num_bindings; i++) {
            auto& entry_binding = CP_UPSTREAM_MEASURE(BindingsAppend, image_bindings.emplace_back());
            entry_binding.is_storage = image_desc.is_written;
            entry_binding.tsharp_words = tsharp_words;
            entry_binding.tsharp = tsharp;
            entry_binding.image_desc = image_desc;

            VideoCore::ImageViewInfo view_info = base_view_info;
            if (mip_fallback_mode == Shader::MipStorageFallbackMode::ConstantIndex) {
                ASSERT(num_bindings == 1);
                view_info.range.base.level += image_desc.constant_mip_index;
                view_info.range.extent.levels = 1;
            } else if (mip_fallback_mode == Shader::MipStorageFallbackMode::DynamicIndex) {
                view_info.range.base.level += i;
                view_info.range.extent.levels = 1;
            }
            entry_binding.range = view_info.range;

            const bool allow_tex_l1 = !image_desc.is_written && allow_tex_l1_mode;
            if (allow_tex_l1) {
                CP_UPSTREAM_SCOPE(TextureL1);
                const size_t set_idx = HashTexL1Key(tsharp_words, view_info) & (TEX_L1_SETS - 1);
                const auto& set = tex_l1_cache[set_idx];
                bool l1_hit = false;
                for (size_t w = 0; w < TEX_L1_WAYS; ++w) {
                    const auto& l1 = set[w];
                    if (l1.epoch == tc_epoch && l1.tsharp_words == tsharp_words &&
                        l1.view_info == view_info) {
                        texture_cache.UpdateImage(l1.image_id);
                        auto& image = texture_cache.GetImage(l1.image_id);
                        if (!image.binding.needs_rebind && texture_cache.GetEpoch() == tc_epoch) {
                            if (image.binding.is_bound) {
                                image.binding.force_general |= image_desc.is_written;
                            }
                            image.binding.is_bound = 1u;
                            T1285::Written(image.info.guest_address, image.info.guest_size);
                            entry_binding.image_id = l1.image_id;
                            entry_binding.vk_view = l1.vk_image_view;
                            l1_hit = true;
                        }
                        break;
                    }
                }
#ifdef LIFT_PC_SAMPLER
                (l1_hit ? tex_l1_hit : tex_l1_miss).fetch_add(1, std::memory_order_relaxed);
#endif
                if (l1_hit) {
                    continue;
                }
            }

            std::construct_at(&entry_binding.desc, tsharp, image_desc);
            entry_binding.desc.view_info = view_info;
            entry_binding.has_desc = true;

            auto image_id = texture_cache.FindImage(entry_binding.desc);
            entry_binding.range = entry_binding.desc.view_info.range;
            entry_binding.view_info_mutated = !(entry_binding.desc.view_info == view_info);
            auto* image = &texture_cache.GetImage(image_id);
            if (auto depth_image_id = texture_cache.GetAssociatedDepth(*image)) {
                // If this image has an associated depth image, it's a stencil attachment.
                // Redirect the access to the actual depth-stencil buffer.
                image_id = depth_image_id;
                image = &texture_cache.GetImage(image_id);
            }
            if (image->binding.is_bound) {
                // The image is already bound. In case if it is about to be used as storage we
                // need to force general layout on it.
                image->binding.force_general |= image_desc.is_written;
            }
            image->binding.is_bound = 1u;
            T1285::Written(image->info.guest_address,image->info.guest_size);
            entry_binding.image_id = image_id;
        }

        image_descriptor_array_sizes.push_back(num_bindings);
    }

    // Second pass to re-bind images that were updated after binding
#ifdef ME1_CP_UPSTREAM_DIAG
    const uint64_t second_pass_start = lift_cp_upstream_diag_active() ? CpUpstreamTick() : 0;
#endif
    for (auto& b : image_bindings) {
        if (!b.image_id) {
            image_infos.emplace_back(VK_NULL_HANDLE, VK_NULL_HANDLE, vk::ImageLayout::eGeneral);
        } else {
            if (auto& old_image = texture_cache.GetImage(b.image_id);
                old_image.binding.needs_rebind) {
#ifdef LIFT_PC_SAMPLER
                tex_rebind.fetch_add(1, std::memory_order_relaxed);
#endif
                old_image.binding = {};
                if (!b.has_desc) {
                    std::construct_at(&b.desc, b.tsharp, b.image_desc);
                    b.desc.view_info.range = b.range;
                    b.has_desc = true;
                }
                b.image_id = texture_cache.FindImage(b.desc);
                b.range = b.desc.view_info.range;
                b.view_info_mutated = true;
                b.vk_view = VK_NULL_HANDLE;
            }

            bound_images.emplace_back(b.image_id);

            auto& image = texture_cache.GetImage(b.image_id);
            vk::ImageView vk_view = b.vk_view;
            if (!vk_view) {
                if (!b.has_desc) {
                    std::construct_at(&b.desc, b.tsharp, b.image_desc);
                    b.desc.view_info.range = b.range;
                    b.has_desc = true;
                }
                auto& image_view = texture_cache.FindTexture(b.image_id, b.desc);
                vk_view = *image_view.image_view;

                if (!b.is_storage && !b.view_info_mutated && allow_tex_l1_mode) {
                    const size_t set_idx =
                        HashTexL1Key(b.tsharp_words, b.desc.view_info) & (TEX_L1_SETS - 1);
                    const u8 way = tex_l1_next_way[set_idx];
                    tex_l1_next_way[set_idx] = (way + 1) & (TEX_L1_WAYS - 1);
                    tex_l1_cache[set_idx][way] = {
                        .epoch = texture_cache.GetEpoch(),
                        .tsharp_words = b.tsharp_words,
                        .view_info = b.desc.view_info,
                        .image_id = b.image_id,
                        .vk_image_view = vk_view,
                    };
                }
            }

            // The image is either bound as storage in a separate descriptor or bound as render
            // target in feedback loop. Depth images are excluded because they can't be bound as
            // storage and feedback loop doesn't make sense for them
            if ((image.binding.force_general || image.binding.is_target) &&
                !image.info.props.is_depth) {
                image.Transit(instance.IsAttachmentFeedbackLoopLayoutSupported() &&
                                      image.binding.is_target
                                  ? vk::ImageLayout::eAttachmentFeedbackLoopOptimalEXT
                                  : vk::ImageLayout::eGeneral,
                              SelectForceGeneralAccessMask(image.binding.is_target),
                              {});
            } else {
                if (b.is_storage) {
                    image.Transit(vk::ImageLayout::eGeneral,
                                  vk::AccessFlagBits2::eShaderRead |
                                      vk::AccessFlagBits2::eShaderWrite,
                                  b.range);
                } else {
                    const auto new_layout = image.info.props.is_depth
                                                ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
                                                : vk::ImageLayout::eShaderReadOnlyOptimal;
                    image.Transit(new_layout, vk::AccessFlagBits2::eShaderRead, b.range);
                }
            }
            image.usage.storage |= b.is_storage;
            image.usage.texture |= !b.is_storage;

            image_infos.emplace_back(VK_NULL_HANDLE, vk_view, image.backing->state.layout);
        }
    }
#ifdef ME1_CP_UPSTREAM_DIAG
    if (second_pass_start) {
        lift_cp_upstream_diag_add(TextureSecondPass, CpUpstreamTick() - second_pass_start);
    }
#endif

#ifdef LIFT_PC_SAMPLER
    RepeatHashWord(repeat_hash, image_bindings.size());
    for (const auto& image : image_bindings) {
        RepeatHashWord(repeat_hash, image.image_id.index);
    }
    RepeatHashWord(repeat_hash, stage.samplers.size());
#endif
    u32 image_info_idx = first_image_idx;
    u32 image_binding_idx = 0;
    for (u32 array_size : image_descriptor_array_sizes) {
        const auto& b = image_bindings[image_binding_idx];
        auto& set_write = set_writes[set_write_index++];
        set_write.dstSet = VK_NULL_HANDLE;
        set_write.dstBinding = binding.unified;
        set_write.dstArrayElement = 0;
        set_write.descriptorCount = array_size;
        set_write.descriptorType =
            b.is_storage ? vk::DescriptorType::eStorageImage : vk::DescriptorType::eSampledImage;
        set_write.pImageInfo = &image_infos[image_info_idx];

        image_info_idx += array_size;
        image_binding_idx += array_size;
        binding.unified += array_size;
    }

    const VAddr ta_bc_addr = T8_REGS().ta_bc_base.Address();
    const u64 sampler_epoch = texture_cache.GetEpoch();
    for (const auto& sampler : stage.samplers) {
        auto ssharp = sampler.GetSharp(stage);
        const auto sampled_image = stage.images[sampler.associated_image].GetSharp(stage);
        const auto sampled_format = sampled_image.GetNumberFmt();
        // Integer image formats cannot be filtered linearly in Vulkan. GCN
        // gather/load operations still consume integer texels from these images.
        if (sampled_format == AmdGpu::NumberFormat::Uint ||
            sampled_format == AmdGpu::NumberFormat::Sint) {
            ssharp.xy_mag_filter.Assign(AmdGpu::Filter::Point);
            ssharp.xy_min_filter.Assign(AmdGpu::Filter::Point);
            ssharp.mip_filter.Assign(AmdGpu::MipFilter::Point);
            ssharp.max_aniso.Assign(AmdGpu::AnisoRatio::One);
        }
        if (sampler.disable_aniso) {
            const auto& tsharp = stage.images[sampler.associated_image].GetSharp(stage);
            if (tsharp.base_level == 0 && tsharp.last_level == 0) {
                ssharp.max_aniso.Assign(AmdGpu::AnisoRatio::One);
            }
        }
        const auto ssharp_words = std::bit_cast<std::array<u64, 2>>(ssharp);
#ifdef LIFT_PC_SAMPLER
        for (auto word : ssharp_words) {
            RepeatHashWord(repeat_hash, word);
        }
        RepeatHashWord(repeat_hash, ta_bc_addr);
#endif
        const size_t set_idx = HashSamplerL1Key(ssharp_words, ta_bc_addr) & (SAMPLER_L1_SETS - 1);
        const auto& set = sampler_l1_cache[set_idx];
        vk::Sampler vk_sampler = VK_NULL_HANDLE;
        for (size_t w = 0; w < SAMPLER_L1_WAYS; ++w) {
            const auto& l1 = set[w];
            if (l1.epoch == sampler_epoch && l1.ssharp_words == ssharp_words &&
                l1.ta_bc_addr == ta_bc_addr) {
                vk_sampler = l1.vk_sampler;
                break;
            }
        }
        if (!vk_sampler) {
            vk_sampler = texture_cache.GetSampler(ssharp, T8_REGS().ta_bc_base);
            const u8 way = sampler_l1_next_way[set_idx];
            sampler_l1_next_way[set_idx] = (way + 1) & (SAMPLER_L1_WAYS - 1);
            sampler_l1_cache[set_idx][way] = {
                .epoch = texture_cache.GetEpoch(),
                .ssharp_words = ssharp_words,
                .ta_bc_addr = ta_bc_addr,
                .vk_sampler = vk_sampler,
            };
        }
        image_infos.emplace_back(vk_sampler, VK_NULL_HANDLE, vk::ImageLayout::eGeneral);
        auto& set_write = set_writes[set_write_index++];
        set_write.dstSet = VK_NULL_HANDLE;
        set_write.dstBinding = binding.unified++;
        set_write.dstArrayElement = 0;
        set_write.descriptorCount = 1;
        set_write.descriptorType = vk::DescriptorType::eSampler;
        set_write.pImageInfo = &image_infos.back();
    }
#ifdef LIFT_PC_SAMPLER
    // Binding calls run in renderer order, including packets recorded by DrawPipe.
    struct TextureSample {
        std::uint64_t sequence{};
        std::uint64_t hash{};
    };
    static std::array<TextureSample, Shader::MaxStageTypes> previous_textures{};
    auto& previous = previous_textures[static_cast<u32>(stage.l_stage)];
    tex_calls.fetch_add(1, std::memory_order_relaxed);
    if (previous.sequence && previous.sequence + 1 == texture_bind_sequence &&
        previous.hash == repeat_hash) {
        tex_same.fetch_add(1, std::memory_order_relaxed);
    }
    previous = {texture_bind_sequence, repeat_hash};
#endif
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    const std::uint64_t p1b_t1 = T8::CpProf::ReadTicks();
    P1bMeasureBindTextures(stage, T8_REGS().ta_bc_base.Address(), image_bindings, texture_cache,
                           p1b_t1 - p1b_t0);
#endif
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_MEMO
#ifdef ME1_ORBIS_RHI_P1B_BINDTEX_VERIFY
    if (p1b_hit_entry != nullptr) {
        P1bTexVerifyCompare(*p1b_hit_entry, p1b_shadow, binding, texture_cache, image_infos,
                            bound_images, set_writes, set_write_index, p1b_prev_image_infos,
                            p1b_prev_bound_images, p1b_prev_set_writes);
    } else
#endif
    if (p1b_eligible) {
        P1bTexCapture(this, stage, p1b_ta_bc_addr, p1b_in, texture_cache, image_bindings,
                      image_infos, set_writes, set_write_index, p1b_prev_image_infos,
                      p1b_prev_set_writes);
    }
#endif
}

RenderState Rasterizer::BeginRendering(const GraphicsPipeline* pipeline) {
    T8_CP_PROF_SCOPE(Rasterizer_BeginRendering);
    attachment_feedback_loop = false;
    const auto& regs = T8_REGS();
    const auto& key = pipeline->GetGraphicsKey();
    const bool resolution_sample = T633::Begin();
    const u64 rt_gen = T8_RT_GEN();
    const u64 tc_epoch = texture_cache.GetEpoch();
    const u64 rp_gen = scheduler.GetRenderPassGen();
    const u32 num_cbs = std::bit_width(key.mrt_mask);
    if (!resolution_sample && rs_cache.valid && rs_cache.rt_gen == rt_gen &&
        rs_cache.tc_epoch == tc_epoch && rs_cache.rp_gen == rp_gen &&
        rs_cache.mrt_mask == key.mrt_mask && rs_cache.color_samples == key.color_samples) {
        bool can_reuse = true;
        for (u32 cb = 0; cb < num_cbs; ++cb) {
            const auto image_id = cb_descs[cb].first;
            if (image_id) {
                auto& image = texture_cache.GetImage(image_id);
                if (image.binding.is_bound || image.binding.needs_rebind) {
                    can_reuse = false;
                    break;
                }
            }
        }
        if (can_reuse && db_desc.first) {
            auto& image = texture_cache.GetImage(db_desc.first);
            if (image.binding.is_bound || image.binding.needs_rebind) {
                can_reuse = false;
            }
        }
        if (can_reuse) {
#if ME1_PASS_MAP
            uint32_t rt_fmt = 0u;
            for (u32 cb = 0; cb < num_cbs; ++cb) {
                if (cb_descs[cb].first) {
                    rt_fmt = static_cast<uint32_t>(
                        texture_cache.GetImage(cb_descs[cb].first).info.pixel_format);
                    break;
                }
            }
            const uint32_t ds_fmt = db_desc.first
                ? static_cast<uint32_t>(texture_cache.GetImage(db_desc.first).info.pixel_format)
                : 0u;
            me1_pass_map_set_formats(rt_fmt, ds_fmt);
#endif
            return rs_cache.state;
        }
    }
    RenderState state;
    state.width = instance.GetMaxFramebufferWidth();
    state.height = instance.GetMaxFramebufferHeight();
    state.num_layers = std::numeric_limits<u16>::max();
    state.num_color_attachments = std::bit_width(key.mrt_mask);
    for (auto cb = 0u; cb < state.num_color_attachments; ++cb) {
        auto& [image_id, desc] = cb_descs[cb];
        if (!image_id) {
            state.color_attachments[cb] = {};
            continue;
        }
        auto* image = &texture_cache.GetImage(image_id);
        if (image->binding.needs_rebind) {
            image_id = bound_images.emplace_back(texture_cache.FindImage(desc));
            image = &texture_cache.GetImage(image_id);
        }
        texture_cache.UpdateImage(image_id);
        image->SetBackingSamples(key.color_samples[cb]);
        const auto& image_view = texture_cache.FindRenderTarget(image_id, desc);
        const auto slice = image_view.info.range.base.layer;
        const auto mip = image_view.info.range.base.level;
#ifdef ME1_CP_DIFF_BENCH
        if (cb == 0) {
            g_cp_ab_last_cb0 = {image_id, mip, slice, key.color_samples[0]};
        }
#endif
#ifdef ME1_TUNE_MENU
        g_me1_tune_res.record_rt(desc.info.size.width, desc.info.size.height);
#endif

        if (resolution_sample) {
            auto& sample = T633::collector.pending;
            const auto& guest = regs.color_buffers[cb];
            const auto hint = T8_LAST_CB_EXTENT(cb);
            sample.attachments[cb] = {cb, guest.Pitch(), guest.Height(), hint.width, hint.height,
                desc.info.size.width, desc.info.size.height,
                image->info.size.width, image->info.size.height, mip,
                image_view.info.range.extent.layers, guest.Address()};
        }
        const auto& col_buf = regs.color_buffers[cb];
        const bool is_clear = texture_cache.IsMetaCleared(col_buf.CmaskAddress(), slice);
        texture_cache.TouchMeta(col_buf.CmaskAddress(), slice, false);

        if (image->binding.is_bound) {
            ASSERT_MSG(!image->binding.force_general,
                       "Having image both as storage and render target is unsupported");
            image->Transit(instance.IsAttachmentFeedbackLoopLayoutSupported()
                               ? vk::ImageLayout::eAttachmentFeedbackLoopOptimalEXT
                               : vk::ImageLayout::eGeneral,
                           vk::AccessFlagBits2::eColorAttachmentWrite, {});
            attachment_feedback_loop = true;
        } else {
            image->Transit(vk::ImageLayout::eColorAttachmentOptimal,
                           vk::AccessFlagBits2::eColorAttachmentWrite |
                               vk::AccessFlagBits2::eColorAttachmentRead,
                           desc.view_info.range);
        }

        state.width = std::min<u32>(state.width, std::max(image->info.size.width >> mip, 1u));
        state.height = std::min<u32>(state.height, std::max(image->info.size.height >> mip, 1u));
        state.num_layers = std::min<u32>(state.num_layers, image_view.info.range.extent.layers);

        const auto clear_value =
            is_clear ? LiverpoolToVK::ColorBufferClearValue(col_buf) : vk::ClearValue{};
        auto& attachment = state.color_attachments[cb];
        attachment.image_view = *image_view.image_view;
        attachment.image_layout = image->backing->state.layout;
        attachment.clear_value = clear_value.color.uint32;
        attachment.is_clear = is_clear;

        image->usage.render_target = 1u;
    }
    for (u32 cb = state.num_color_attachments; cb < state.color_attachments.size(); ++cb) {
        state.color_attachments[cb] = {};
    }

    if (auto image_id = db_desc.first; image_id) {
        auto& desc = db_desc.second;
        const auto htile_address = regs.depth_htile_data_base.GetAddress();
        const auto& image_view = texture_cache.FindDepthTarget(image_id, desc);
        auto& image = texture_cache.GetImage(image_id);
#ifdef ME1_TUNE_MENU
        g_me1_tune_res.record_rt(desc.info.size.width, desc.info.size.height);
#endif

        if (resolution_sample) {
            const auto& guest = regs.depth_buffer;
            const auto hint = T8_LAST_DB_EXTENT();
            T633::collector.pending.attachments[8] = {0, guest.Pitch(), guest.Height(), hint.width, hint.height,
                desc.info.size.width, desc.info.size.height,
                image.info.size.width, image.info.size.height, image_view.info.range.base.level,
                image_view.info.range.extent.layers, guest.DepthAddress()};
        }
        const auto slice = image_view.info.range.base.layer;
        const bool is_depth_clear =
            (regs.depth_render_control.depth_clear_enable && regs.depth_control.depth_enable &&
             regs.depth_control.depth_write_enable) ||
            texture_cache.IsMetaCleared(htile_address, slice);
        const bool is_stencil_clear = regs.depth_render_control.stencil_clear_enable;
        texture_cache.TouchMeta(htile_address, slice, false);
        ASSERT(desc.view_info.range.extent.levels == 1 && !image.binding.needs_rebind);

        const bool has_stencil = image.info.props.has_stencil;
        // Stencil writes can be enabled while depth writes are off.
        const bool stencil_write =
            has_stencil && regs.depth_control.stencil_enable && !desc.view_info.is_storage;
        const auto new_layout = desc.view_info.is_storage
                                    ? has_stencil ? vk::ImageLayout::eDepthStencilAttachmentOptimal
                                                  : vk::ImageLayout::eDepthAttachmentOptimal
                                : stencil_write
                                    ? vk::ImageLayout::eDepthReadOnlyStencilAttachmentOptimal
                                : has_stencil ? vk::ImageLayout::eDepthStencilReadOnlyOptimal
                                              : vk::ImageLayout::eDepthReadOnlyOptimal;
        image.Transit(new_layout,
                      vk::AccessFlagBits2::eDepthStencilAttachmentWrite |
                          vk::AccessFlagBits2::eDepthStencilAttachmentRead,
                      desc.view_info.range);

        state.width = std::min<u32>(state.width, image.info.size.width);
        state.height = std::min<u32>(state.height, image.info.size.height);
        state.num_layers = std::min<u32>(state.num_layers, image_view.info.range.extent.layers);

        auto& attachment = state.depth_stencil_attachment;
        attachment.image_view = *image_view.image_view;
        attachment.image_layout = image.backing->state.layout;
        attachment.clear_value = {};

        if (regs.depth_buffer.DepthValid()) {
            attachment.clear_value[0] = is_depth_clear ? std::bit_cast<u32>(regs.depth_clear) : 0u;
            attachment.has_depth = true;
            attachment.depth_clear = is_depth_clear;
        }
        if (regs.depth_buffer.StencilValid()) {
            attachment.clear_value[1] = is_stencil_clear ? regs.stencil_clear : 0u;
            attachment.has_stencil = true;
            attachment.stencil_clear = is_stencil_clear;
        }

        image.usage.depth_target = true;
    } else {
        state.depth_stencil_attachment = {};
    }

    if (state.num_layers == std::numeric_limits<u16>::max()) {
        state.num_layers = 1;
    }

    if (resolution_sample) {
        auto& sample = T633::collector.pending;
        sample.width=state.width; sample.height=state.height; sample.layers=state.num_layers;
        sample.colors=state.num_color_attachments;
    }
    bool any_clear = state.depth_stencil_attachment.depth_clear ||
                     state.depth_stencil_attachment.stencil_clear;
    for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
        any_clear |= (state.color_attachments[cb].is_clear != 0);
    }
    if (!resolution_sample && !any_clear && !attachment_feedback_loop) {
        rs_cache.valid = true;
        rs_cache.rt_gen = rt_gen;
        rs_cache.tc_epoch = texture_cache.GetEpoch();
        rs_cache.rp_gen = rp_gen;
        rs_cache.mrt_mask = key.mrt_mask;
        rs_cache.color_samples = key.color_samples;
        for (u32 cb = 0; cb < AmdGpu::NUM_COLOR_BUFFERS; ++cb) {
            rs_cache.cb_ids[cb] =
                cb < state.num_color_attachments ? cb_descs[cb].first : VideoCore::ImageId{};
        }
        rs_cache.db_id = db_desc.first;
        rs_cache.state = state;
    } else {
        rs_cache.valid = false;
    }
#if ME1_PASS_MAP
    {
        uint32_t rt_fmt = 0u;
        for (u32 cb = 0; cb < state.num_color_attachments; ++cb) {
            if (cb_descs[cb].first) {
                rt_fmt = static_cast<uint32_t>(
                    texture_cache.GetImage(cb_descs[cb].first).info.pixel_format);
                break;
            }
        }
        const uint32_t ds_fmt = db_desc.first
            ? static_cast<uint32_t>(texture_cache.GetImage(db_desc.first).info.pixel_format)
            : 0u;
        me1_pass_map_set_formats(rt_fmt, ds_fmt);
    }
#endif
    return state;
}

void Rasterizer::Resolve() {
    T8_CP_PROF_SCOPE(Rasterizer_Resolve);
    Candidate115::Preparation preparation115{scheduler};
    const auto& mrt0_hint = T8_LAST_CB_EXTENT(0);
    const auto& mrt1_hint = T8_LAST_CB_EXTENT(1);
    VideoCore::TextureCache::ImageDesc mrt0_desc{T8_REGS().color_buffers[0], mrt0_hint};
    VideoCore::TextureCache::ImageDesc mrt1_desc{T8_REGS().color_buffers[1], mrt1_hint};
    auto& mrt0_image = texture_cache.GetImage(texture_cache.FindImage(mrt0_desc, true));
    auto& mrt1_image = texture_cache.GetImage(texture_cache.FindImage(mrt1_desc, true));

    ScopeMarkerBegin(fmt::format("Resolve:MRT0={:#x}:MRT1={:#x}",
                                 T8_REGS().color_buffers[0].Address(),
                                 T8_REGS().color_buffers[1].Address()));
    mrt1_image.Resolve(mrt0_image, mrt0_desc.view_info.range, mrt1_desc.view_info.range);
    ScopeMarkerEnd();
}

void Rasterizer::DepthStencilCopy(bool is_depth, bool is_stencil) {
    T8_CP_PROF_SCOPE(Rasterizer_DepthStencilCopy);
    Candidate115::Preparation preparation115{scheduler};
    auto& regs = T8_REGS();

    auto read_desc = VideoCore::TextureCache::ImageDesc(
        regs.depth_buffer, regs.depth_view, regs.depth_control,
        regs.depth_htile_data_base.GetAddress(), T8_LAST_DB_EXTENT(), false);
    auto write_desc = VideoCore::TextureCache::ImageDesc(
        regs.depth_buffer, regs.depth_view, regs.depth_control,
        regs.depth_htile_data_base.GetAddress(), T8_LAST_DB_EXTENT(), true);

    auto& read_image = texture_cache.GetImage(texture_cache.FindImage(read_desc));
    auto& write_image = texture_cache.GetImage(texture_cache.FindImage(write_desc));

    VideoCore::SubresourceRange sub_range;
    sub_range.base.layer = T8_REGS().depth_view.slice_start;
    sub_range.extent.layers = T8_REGS().depth_view.NumSlices() - sub_range.base.layer;

    ScopeMarkerBegin(fmt::format(
        "DepthStencilCopy:DR={:#x}:SR={:#x}:DW={:#x}:SW={:#x}", regs.depth_buffer.DepthAddress(),
        regs.depth_buffer.StencilAddress(), regs.depth_buffer.DepthWriteAddress(),
        regs.depth_buffer.StencilWriteAddress()));

    read_image.Transit(vk::ImageLayout::eTransferSrcOptimal, vk::AccessFlagBits2::eTransferRead,
                       sub_range);
    write_image.Transit(vk::ImageLayout::eTransferDstOptimal, vk::AccessFlagBits2::eTransferWrite,
                        sub_range);

    auto aspect_mask = vk::ImageAspectFlags(0);
    if (is_depth) {
        aspect_mask |= vk::ImageAspectFlagBits::eDepth;
    }
    if (is_stencil) {
        aspect_mask |= vk::ImageAspectFlagBits::eStencil;
    }

    vk::ImageCopy region = {
        .srcSubresource =
            {
                .aspectMask = aspect_mask,
                .mipLevel = 0,
                .baseArrayLayer = sub_range.base.layer,
                .layerCount = sub_range.extent.layers,
            },
        .srcOffset = {0, 0, 0},
        .dstSubresource =
            {
                .aspectMask = aspect_mask,
                .mipLevel = 0,
                .baseArrayLayer = sub_range.base.layer,
                .layerCount = sub_range.extent.layers,
            },
        .dstOffset = {0, 0, 0},
        .extent = {write_image.info.size.width, write_image.info.size.height, 1},
    };
    Blackbox116::Command(scheduler.CommandBuffer()).copyImage(read_image.GetImage(), vk::ImageLayout::eTransferSrcOptimal,
                                        write_image.GetImage(),
                                        vk::ImageLayout::eTransferDstOptimal, region);
    T1285::Written(write_image.info.guest_address,write_image.info.guest_size);
    write_image.flags |= VideoCore::ImageFlagBits::GpuModified | VideoCore::ImageFlagBits::GpuContentWritten;

    ScopeMarkerEnd();
}

void Rasterizer::FillBuffer(VAddr address, u32 num_bytes, u32 value, bool is_gds) {
    T8_DRAIN_DRAW_PIPE();
    Candidate115::Preparation preparation115{scheduler};
    buffer_cache.FillBuffer(address, num_bytes, value, is_gds);
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    P1bBumpBcEpoch();
#endif
}

void Rasterizer::CopyBuffer(VAddr dst, VAddr src, u32 num_bytes, bool dst_gds, bool src_gds) {
    T8_DRAIN_DRAW_PIPE();
    Candidate115::Preparation preparation115{scheduler};
    buffer_cache.CopyBuffer(dst, src, num_bytes, dst_gds, src_gds);
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    P1bBumpBcEpoch();
#endif
}

u32 Rasterizer::ReadDataFromGds(u32 gds_offset) {
    T8_DRAIN_DRAW_PIPE();
    const auto* gds = buffer_cache.GetGdsBuffer();
    ASSERT_MSG(gds_offset <= gds->SizeBytes() - sizeof(u32), "GDS read out of bounds");
    const u32 aligned_offset = gds_offset & ~3u;
    const u32 copy_size = (gds_offset & 3u) ? 8u : 4u;
    // EOS is synchronous. Keep the small staging allocation alive until the
    // copy finishes, then invalidate noncoherent memory before touching it.
    VideoCore::Buffer staging{instance, scheduler, VideoCore::MemoryUsage::Download,
                              0, vk::BufferUsageFlagBits::eTransferDst, copy_size};
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();
    const vk::BufferMemoryBarrier2 before{
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
        .buffer = gds->Handle(), .offset = aligned_offset, .size = copy_size};
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,
                                              .pBufferMemoryBarriers=&before});
    Blackbox116::Command(cmdbuf).copyBuffer(gds->Handle(), staging.Handle(),
                     vk::BufferCopy{.srcOffset=aligned_offset, .dstOffset=0, .size=copy_size});
    const vk::BufferMemoryBarrier2 after{
        .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eHost,
        .dstAccessMask = vk::AccessFlagBits2::eHostRead,
        .buffer = staging.Handle(), .offset=0, .size=copy_size};
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,
                                              .pBufferMemoryBarriers=&after});
    { T8::Profile::FinishScope site{T8::Profile::FinishSite::Buffer}; scheduler.Finish(); }
    ASSERT(vmaInvalidateAllocation(instance.GetAllocator(), staging.buffer.allocation,
                                   0, VK_WHOLE_SIZE) == VK_SUCCESS);
    u32 value;
    std::memcpy(&value, staging.mapped_data.data() + (gds_offset & 3u), sizeof(value));
    return value;
}

bool Rasterizer::InvalidateMemory(VAddr addr, u64 size) {
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_COHERENCE)
    if (draw_pipe && !DrawPipe::OnStageB() && liverpool && liverpool->IsOnGpuThread()) {
        if (!IsMapped(addr, size)) {
            dirty_scanner.NotifyWrite(addr, size);
            return false;
        }
        struct InvalPipeArgs {
            Rasterizer* self;
            VAddr addr;
            u64 size;
        };
        const InvalPipeArgs args{this, addr, size};
        if (RunInOrder(
                [](void* raw) {
                    const auto* a = static_cast<const InvalPipeArgs*>(raw);
                    a->self->InvalidateMemory(a->addr, a->size);
                },
                &args, sizeof(args)) != 0) {
            return true;
        }
    }
#endif
    T8_DRAIN_DRAW_PIPE();
    Candidate115::Preparation preparation115{scheduler};
    dirty_scanner.NotifyWrite(addr, size);
    if (!IsMapped(addr, size)) {
        // Not GPU mapped memory, can skip invalidation logic entirely.
        return false;
    }
    buffer_cache.InvalidateMemory(addr, size);
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    P1bBumpBcEpoch();
#endif
#ifdef ME1_ORBIS_RHI_P1B_STAGES_MEMO
    orbis_rhi_p1b_stg_bump_epoch();
#endif
    texture_cache.InvalidateMemory(addr, size);
    return true;
}

bool Rasterizer::ReadMemory(VAddr addr, u64 size) {
    T8_DRAIN_DRAW_PIPE();
    Candidate115::Preparation preparation115{scheduler};
    if (!IsMapped(addr, size)) {
        // Not GPU mapped memory, can skip invalidation logic entirely.
        return false;
    }
    buffer_cache.ReadMemory(addr, size);
    return true;
}

void Rasterizer::ProcessDownloadImages() {
    T8_DRAIN_DRAW_PIPE();
    Candidate115::Preparation preparation115{scheduler};
    texture_cache.ProcessDownloadImages();
}

#ifdef ME1_ISMAPPED_FLAT
void Rasterizer::RebuildMappedFlatLocked() {
    const u64 g = mapped_gen.load(std::memory_order_relaxed);
    mapped_gen.store(g + 1, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_acq_rel);

    const size_t n = mapped_ranges.iterative_size();
    if (n > kMappedFlatCap) {
        mapped_flat_overflow.store(true, std::memory_order_relaxed);
        mapped_flat_count.store(0, std::memory_order_relaxed);
    } else {
        mapped_flat_overflow.store(false, std::memory_order_relaxed);
        u32 idx = 0;
        for (const auto& r : mapped_ranges) {
            mapped_flat[idx].begin.store(r.lower(), std::memory_order_relaxed);
            mapped_flat[idx].end.store(r.upper(), std::memory_order_relaxed);
            ++idx;
        }
        mapped_flat_count.store(idx, std::memory_order_relaxed);
    }

    mapped_gen.store(g + 2, std::memory_order_release);
}
#endif

bool Rasterizer::IsMapped(VAddr addr, u64 size) {
    if (size == 0) {
        // There is no memory, so not mapped.
        return false;
    }
    const u64 end_u64 = static_cast<u64>(addr) + size;
    if (end_u64 < static_cast<u64>(addr)) {
        // Memory range wrapped the address space, cannot be mapped.
        return false;
    }
#ifdef ME1_ISMAPPED_FLAT
    const VAddr query_begin = addr;
    const VAddr query_end = static_cast<VAddr>(end_u64);
    for (int attempt = 0; attempt < 8; ++attempt) {
        const u64 g1 = mapped_gen.load(std::memory_order_acquire);
        if ((g1 & 1u) != 0u) {
            continue;
        }
        const bool overflow = mapped_flat_overflow.load(std::memory_order_relaxed);
        const u32 count = mapped_flat_count.load(std::memory_order_relaxed);
        bool found = false;
        if (!overflow) {
            if (count == 1) {
                const VAddr b = mapped_flat[0].begin.load(std::memory_order_relaxed);
                const VAddr e = mapped_flat[0].end.load(std::memory_order_relaxed);
                found = (query_begin >= b && query_end <= e);
            } else if (count > 1 && count <= kMappedFlatCap) {
                u32 lo = 0;
                u32 hi = count;
                while (lo < hi) {
                    const u32 mid = lo + (hi - lo) / 2;
                    const VAddr b = mapped_flat[mid].begin.load(std::memory_order_relaxed);
                    if (b <= query_begin) {
                        lo = mid + 1;
                    } else {
                        hi = mid;
                    }
                }
                if (lo > 0) {
                    const u32 idx = lo - 1;
                    const VAddr b = mapped_flat[idx].begin.load(std::memory_order_relaxed);
                    const VAddr e = mapped_flat[idx].end.load(std::memory_order_relaxed);
                    found = (query_begin >= b && query_end <= e);
                }
            }
        }
        std::atomic_thread_fence(std::memory_order_acq_rel);
        const u64 g2 = mapped_gen.load(std::memory_order_relaxed);
        if (g1 == g2) {
            if (!overflow) {
                ismapped_fast_hits.fetch_add(1, std::memory_order_relaxed);
                return found;
            }
            break;
        }
    }
    ismapped_slow_hits.fetch_add(1, std::memory_order_relaxed);
#endif
    const auto range = decltype(mapped_ranges)::interval_type::right_open(addr, addr + size);

    Common::RecursiveSharedLock lock{mapped_ranges_mutex};
    return boost::icl::contains(mapped_ranges, range);
}

void Rasterizer::MapMemory(VAddr addr, u64 size) {
    {
        std::scoped_lock lock{mapped_ranges_mutex};
        mapped_ranges += decltype(mapped_ranges)::interval_type::right_open(addr, addr + size);
#ifdef ME1_ISMAPPED_FLAT
        RebuildMappedFlatLocked();
#endif
    }
    page_manager.OnGpuMap(addr, size);
}

void Rasterizer::UnmapMemory(VAddr addr, u64 size) {
    T8_DRAIN_DRAW_PIPE();
#ifdef ME1_CP_DIFF_BENCH
    g_cp_ab_unmap_gen.fetch_add(1, std::memory_order_relaxed);
#endif
    dirty_scanner.OnUnmap(addr, size);
    buffer_cache.InvalidateMemory(addr, size);
#ifdef ME1_ORBIS_RHI_P1B_MEASURE
    P1bBumpBcEpoch();
#endif
    texture_cache.UnmapMemory(addr, size);
    pipeline_cache.InvalidateGraphicsCache();
    page_manager.OnGpuUnmap(addr, size);
    {
        std::scoped_lock lock{mapped_ranges_mutex};
        mapped_ranges -= decltype(mapped_ranges)::interval_type::right_open(addr, addr + size);
#ifdef ME1_ISMAPPED_FLAT
        RebuildMappedFlatLocked();
#endif
    }
}

#ifdef ME1_F1_DYN_DIRTY
extern "C" {
u32 Me1F1DynDirtyGet() noexcept;
void Me1F1DynDirtyClear(u32 mask) noexcept;
void Me1F1DynDirtyMarkAll() noexcept;
}
#endif

void Rasterizer::UpdateDynamicState(const GraphicsPipeline* pipeline, const bool is_indexed) const {
#ifdef ME1_F1_DYN_DIRTY
    constexpr u32 kDynDirtyViewportScissor = 1u << 0;
    constexpr u32 kDynDirtyDepthStencil = 1u << 1;
    constexpr u32 kDynDirtyBlend = 1u << 2;
    constexpr u32 kDynDirtyRasterizer = 1u << 3;
    constexpr u32 kDynDirtyOther = 1u << 4;

    const auto cmdbuf = scheduler.CommandBuffer();
    const u64 rp_gen = scheduler.GetRenderPassGen();
    static vk::CommandBuffer last_cmdbuf{};
    static u64 last_rp_gen = ~u64{0};
    static const GraphicsPipeline* last_pipeline = nullptr;
    static bool last_feedback_loop = false;

    if (cmdbuf != last_cmdbuf || rp_gen != last_rp_gen) {
        Me1F1DynDirtyMarkAll();
        last_cmdbuf = cmdbuf;
        last_rp_gen = rp_gen;
    }

    u32 dirty = Me1F1DynDirtyGet();
    if (pipeline != last_pipeline || attachment_feedback_loop != last_feedback_loop) {
        dirty |= kDynDirtyBlend;
        last_pipeline = pipeline;
        last_feedback_loop = attachment_feedback_loop;
    }

    if ((dirty & kDynDirtyViewportScissor) != 0) {
        UpdateViewportScissorState();
    }
    if ((dirty & kDynDirtyDepthStencil) != 0) {
        UpdateDepthStencilState();
    }
    if ((dirty & kDynDirtyOther) != 0) {
        UpdatePrimitiveState(is_indexed);
    }
    if ((dirty & kDynDirtyRasterizer) != 0) {
        UpdateRasterizationState();
    }
    if ((dirty & kDynDirtyBlend) != 0) {
        UpdateColorBlendingState(pipeline);
    }

    if (dirty != 0) {
        auto& dynamic_state = scheduler.GetDynamicState();
        dynamic_state.Commit(instance, cmdbuf);
        Me1F1DynDirtyClear(dirty);
    }
#else
    UpdateViewportScissorState();
    UpdateDepthStencilState();
    UpdatePrimitiveState(is_indexed);
    UpdateRasterizationState();
    UpdateColorBlendingState(pipeline);

    auto& dynamic_state = scheduler.GetDynamicState();
    dynamic_state.Commit(instance, scheduler.CommandBuffer());
#endif
}

void Rasterizer::UpdateViewportScissorState() const {
    const auto& regs = T8_REGS();

    const auto combined_scissor_value_tl = [](s16 scr, s16 win, s16 gen, s16 win_offset) {
        return std::max({scr, s16(win + win_offset), s16(gen + win_offset)});
    };
    const auto combined_scissor_value_br = [](s16 scr, s16 win, s16 gen, s16 win_offset) {
        return std::min({scr, s16(win + win_offset), s16(gen + win_offset)});
    };
    const bool enable_offset = !regs.window_scissor.window_offset_disable;

    AmdGpu::Scissor scsr{};
    scsr.top_left_x = combined_scissor_value_tl(
        regs.screen_scissor.top_left_x, s16(regs.window_scissor.top_left_x),
        s16(regs.generic_scissor.top_left_x),
        enable_offset ? regs.window_offset.window_x_offset : 0);
    scsr.top_left_y = combined_scissor_value_tl(
        regs.screen_scissor.top_left_y, s16(regs.window_scissor.top_left_y),
        s16(regs.generic_scissor.top_left_y),
        enable_offset ? regs.window_offset.window_y_offset : 0);
    scsr.bottom_right_x = combined_scissor_value_br(
        regs.screen_scissor.bottom_right_x, regs.window_scissor.bottom_right_x,
        regs.generic_scissor.bottom_right_x,
        enable_offset ? regs.window_offset.window_x_offset : 0);
    scsr.bottom_right_y = combined_scissor_value_br(
        regs.screen_scissor.bottom_right_y, regs.window_scissor.bottom_right_y,
        regs.generic_scissor.bottom_right_y,
        enable_offset ? regs.window_offset.window_y_offset : 0);

    boost::container::static_vector<vk::Viewport, AmdGpu::NUM_VIEWPORTS> viewports;
    boost::container::static_vector<vk::Rect2D, AmdGpu::NUM_VIEWPORTS> scissors;

    if (regs.polygon_control.enable_window_offset &&
        (regs.window_offset.window_x_offset != 0 || regs.window_offset.window_y_offset != 0)) {
        LOG_ERROR(Render_Vulkan,
                  "PA_SU_SC_MODE_CNTL.VTX_WINDOW_OFFSET_ENABLE support is not yet implemented.");
    }

    const auto& vp_ctl = regs.viewport_control;
    for (u32 i = 0; i < AmdGpu::NUM_VIEWPORTS; i++) {
        const auto& vp = regs.viewports[i];
        const auto& vp_d = regs.viewport_depths[i];
        if (vp.xscale == 0) {
            continue;
        }

        const auto zoffset = vp_ctl.zoffset_enable ? vp.zoffset : 0.f;
        const auto zscale = vp_ctl.zscale_enable ? vp.zscale : 1.f;

        vk::Viewport viewport{};

        // https://gitlab.freedesktop.org/mesa/mesa/-/blob/209a0ed/src/amd/vulkan/radv_pipeline_graphics.c#L688-689
        // https://gitlab.freedesktop.org/mesa/mesa/-/blob/209a0ed/src/amd/vulkan/radv_cmd_buffer.c#L3103-3109
        // When the clip space is ranged [-1...1], the zoffset is centered.
        // By reversing the above viewport calculations, we get the following:
        if (regs.clipper_control.clip_space == AmdGpu::ClipSpace::MinusWToW) {
            viewport.minDepth = zoffset - zscale;
            viewport.maxDepth = zoffset + zscale;
        } else {
            viewport.minDepth = zoffset;
            viewport.maxDepth = zoffset + zscale;
        }

        if (!instance.IsDepthRangeUnrestrictedSupported()) {
            // Unrestricted depth range not supported by device. Restrict to valid range.
            viewport.minDepth = std::max(viewport.minDepth, 0.f);
            viewport.maxDepth = std::min(viewport.maxDepth, 1.f);
        }

        if (regs.IsClipDisabled()) {
            // In case if clipping is disabled we patch the shader to convert vertex position
            // from screen space coordinates to NDC by defining a render space as full hardware
            // window range [0..16383, 0..16383] and setting the viewport to its size.
            viewport.x = 0.f;
            viewport.y = 0.f;
            viewport.width = float(std::min<u32>(instance.GetMaxViewportWidth(), 16_KB));
            viewport.height = float(std::min<u32>(instance.GetMaxViewportHeight(), 16_KB));
        } else {
            const auto xoffset = vp_ctl.xoffset_enable ? vp.xoffset : 0.f;
            const auto xscale = vp_ctl.xscale_enable ? vp.xscale : 1.f;
            const auto yoffset = vp_ctl.yoffset_enable ? vp.yoffset : 0.f;
            const auto yscale = vp_ctl.yscale_enable ? vp.yscale : 1.f;

            viewport.x = xoffset - xscale;
            viewport.y = yoffset - yscale;
            viewport.width = xscale * 2.0f;
            viewport.height = yscale * 2.0f;
        }

        viewports.push_back(viewport);

        auto vp_scsr = scsr;
        if (regs.mode_control.vport_scissor_enable) {
            vp_scsr.top_left_x =
                std::max(vp_scsr.top_left_x, s16(regs.viewport_scissors[i].top_left_x));
            vp_scsr.top_left_y =
                std::max(vp_scsr.top_left_y, s16(regs.viewport_scissors[i].top_left_y));
            vp_scsr.bottom_right_x = std::min(AmdGpu::Scissor::Clamp(vp_scsr.bottom_right_x),
                                              regs.viewport_scissors[i].bottom_right_x);
            vp_scsr.bottom_right_y = std::min(AmdGpu::Scissor::Clamp(vp_scsr.bottom_right_y),
                                              regs.viewport_scissors[i].bottom_right_y);
        }
        scissors.push_back({
            .offset = {vp_scsr.top_left_x, vp_scsr.top_left_y},
            .extent = {vp_scsr.GetWidth(), vp_scsr.GetHeight()},
        });
    }

    if (viewports.empty()) {
        // Vulkan requires providing at least one viewport.
        constexpr vk::Viewport empty_viewport = {
            .x = -1.0f,
            .y = -1.0f,
            .width = 1.0f,
            .height = 1.0f,
            .minDepth = 0.0f,
            .maxDepth = 1.0f,
        };
        constexpr vk::Rect2D empty_scissor = {
            .offset = {0, 0},
            .extent = {1, 1},
        };
        viewports.push_back(empty_viewport);
        scissors.push_back(empty_scissor);
    }

    auto& dynamic_state = scheduler.GetDynamicState();
    for (unsigned i=0; i<viewports.size(); ++i) {
        const auto& v=viewports[i]; const auto& sc=scissors[i];
        T633::Viewport(i,v.x,v.y,v.width,v.height,sc.offset.x,sc.offset.y,sc.extent.width,sc.extent.height);
#ifdef ME1_TUNE_MENU
        if (i == 0 && v.width > 0.0f && v.height > 0.0f) {
            const uint32_t vw = static_cast<uint32_t>(v.width);
            const uint32_t vh = static_cast<uint32_t>(v.height);
            g_me1_tune_res.record_vp(sc.extent.width > 0 ? std::min(vw, sc.extent.width) : vw,
                                     sc.extent.height > 0 ? std::min(vh, sc.extent.height) : vh);
        }
#endif
    }
    T633::Commit();
    dynamic_state.SetViewports(viewports);
    dynamic_state.SetScissors(scissors);
}

void Rasterizer::UpdateDepthStencilState() const {
    const auto& regs = T8_REGS();
    auto& dynamic_state = scheduler.GetDynamicState();

    const auto depth_test_enabled =
        regs.depth_control.depth_enable && regs.depth_buffer.DepthValid();
    dynamic_state.SetDepthTestEnabled(depth_test_enabled);
    if (depth_test_enabled) {
        dynamic_state.SetDepthWriteEnabled(regs.depth_control.depth_write_enable &&
                                           !regs.depth_render_control.depth_clear_enable);
        dynamic_state.SetDepthCompareOp(LiverpoolToVK::CompareOp(regs.depth_control.depth_func));
    }

    const auto depth_bounds_test_enabled = regs.depth_control.depth_bounds_enable;
    dynamic_state.SetDepthBoundsTestEnabled(depth_bounds_test_enabled);
    if (depth_bounds_test_enabled) {
        dynamic_state.SetDepthBounds(regs.depth_bounds_min, regs.depth_bounds_max);
    }

    const auto depth_bias_enabled = regs.polygon_control.NeedsBias();
    dynamic_state.SetDepthBiasEnabled(depth_bias_enabled);
    if (depth_bias_enabled) {
        const bool front = regs.polygon_control.enable_polygon_offset_front;
        dynamic_state.SetDepthBias(
            front ? regs.poly_offset.front_offset : regs.poly_offset.back_offset,
            regs.poly_offset.depth_bias,
            (front ? regs.poly_offset.front_scale : regs.poly_offset.back_scale) / 16.f);
    }

    const auto stencil_test_enabled =
        regs.depth_control.stencil_enable && regs.depth_buffer.StencilValid();
    dynamic_state.SetStencilTestEnabled(stencil_test_enabled);
    if (stencil_test_enabled) {
        const StencilOps front_ops{
            .fail_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_fail_front),
            .pass_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_zpass_front),
            .depth_fail_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_zfail_front),
            .compare_op = LiverpoolToVK::CompareOp(regs.depth_control.stencil_ref_func),
        };
        const StencilOps back_ops = regs.depth_control.backface_enable ? StencilOps{
            .fail_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_fail_back),
            .pass_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_zpass_back),
            .depth_fail_op = LiverpoolToVK::StencilOp(regs.stencil_control.stencil_zfail_back),
            .compare_op = LiverpoolToVK::CompareOp(regs.depth_control.stencil_bf_func),
        } : front_ops;
        dynamic_state.SetStencilOps(front_ops, back_ops);

        const bool stencil_clear = regs.depth_render_control.stencil_clear_enable;
        const auto front = regs.stencil_ref_front;
        const auto back =
            regs.depth_control.backface_enable ? regs.stencil_ref_back : regs.stencil_ref_front;
        // GCN REPLACE_OP writes DB_STENCILREFMASK.STENCILOPVAL, so a face whose stencil ops
        // include ReplaceOp takes its Vulkan reference from op_val.
        const auto& sc = regs.stencil_control;
        const auto uses_op_val = [](AmdGpu::StencilFunc fail, AmdGpu::StencilFunc zpass,
                                    AmdGpu::StencilFunc zfail) {
            return fail == AmdGpu::StencilFunc::ReplaceOp ||
                   zpass == AmdGpu::StencilFunc::ReplaceOp ||
                   zfail == AmdGpu::StencilFunc::ReplaceOp;
        };
        const bool front_op =
            uses_op_val(sc.stencil_fail_front, sc.stencil_zpass_front, sc.stencil_zfail_front);
        const bool back_op =
            regs.depth_control.backface_enable
                ? uses_op_val(sc.stencil_fail_back, sc.stencil_zpass_back, sc.stencil_zfail_back)
                : front_op;
        const auto ref_conflict = [](AmdGpu::CompareFunc func, const AmdGpu::StencilRefMask& ref) {
            return func != AmdGpu::CompareFunc::Always && func != AmdGpu::CompareFunc::Never &&
                   ref.stencil_test_val != ref.stencil_op_val;
        };
        if ((front_op && ref_conflict(regs.depth_control.stencil_ref_func, front)) ||
            (back_op && regs.depth_control.backface_enable &&
             ref_conflict(regs.depth_control.stencil_bf_func, back))) {
            LOG_WARNING(Render_Vulkan, "Stencil test requires test_val while ReplaceOp requires "
                                       "op_val; the stencil test will use op_val");
        }
        dynamic_state.SetStencilReferences(front_op ? front.stencil_op_val : front.stencil_test_val,
                                           back_op ? back.stencil_op_val : back.stencil_test_val);
        dynamic_state.SetStencilWriteMasks(!stencil_clear ? front.stencil_write_mask : 0U,
                                           !stencil_clear ? back.stencil_write_mask : 0U);
        dynamic_state.SetStencilCompareMasks(front.stencil_mask, back.stencil_mask);
    }
}

void Rasterizer::UpdatePrimitiveState(const bool is_indexed) const {
    const auto& regs = T8_REGS();
    auto& dynamic_state = scheduler.GetDynamicState();

    const auto is_list_topology = [](const AmdGpu::PrimitiveType type) {
        const auto topology = LiverpoolToVK::PrimitiveType(type);
        return topology == vk::PrimitiveTopology::ePointList ||
               topology == vk::PrimitiveTopology::eLineList ||
               topology == vk::PrimitiveTopology::eTriangleList ||
               topology == vk::PrimitiveTopology::eLineListWithAdjacency ||
               topology == vk::PrimitiveTopology::eTriangleListWithAdjacency;
    };
    const auto is_patch_list_topology = [](const AmdGpu::PrimitiveType type) {
        // Quad and rect lists are emulated using tessellation.
        return type == AmdGpu::PrimitiveType::PatchPrimitive ||
               type == AmdGpu::PrimitiveType::QuadList || type == AmdGpu::PrimitiveType::RectList;
    };

    const auto prim_restart =
        (regs.enable_primitive_restart & 1) != 0 &&
        (instance.IsListRestartSupported() || !is_list_topology(regs.primitive_type)) &&
        (instance.IsPatchListRestartSupported() || !is_patch_list_topology(regs.primitive_type));
    ASSERT_MSG(!is_indexed || !prim_restart || regs.primitive_restart_index == 0xFFFF ||
                   regs.primitive_restart_index == 0xFFFFFFFF,
               "Primitive restart index other than -1 is not supported yet");

    const auto cull_mode = LiverpoolToVK::IsPrimitiveCulled(regs.primitive_type)
                               ? LiverpoolToVK::CullMode(regs.polygon_control.CullingMode())
                               : vk::CullModeFlagBits::eNone;
    const auto front_face = LiverpoolToVK::FrontFace(regs.polygon_control.front_face);

    dynamic_state.SetPrimitiveRestartEnabled(prim_restart);
    dynamic_state.SetRasterizerDiscardEnabled(regs.clipper_control.dx_rasterization_kill);
    dynamic_state.SetCullMode(cull_mode);
    dynamic_state.SetFrontFace(front_face);
}

void Rasterizer::UpdateRasterizationState() const {
    const auto& regs = T8_REGS();
    auto& dynamic_state = scheduler.GetDynamicState();
    dynamic_state.SetLineWidth(regs.line_control.Width());
}

void Rasterizer::UpdateColorBlendingState(const GraphicsPipeline* pipeline) const {
    const auto& regs = T8_REGS();
    auto& dynamic_state = scheduler.GetDynamicState();
    dynamic_state.SetBlendConstants(regs.blend_constants);
    dynamic_state.SetColorWriteMasks(pipeline->GetGraphicsKey().write_masks);
    dynamic_state.SetAttachmentFeedbackLoopEnabled(attachment_feedback_loop);
}

void Rasterizer::ScopeMarkerBegin(const std::string_view& str, bool from_guest) {
    if ((from_guest && !EmulatorSettings.IsVkGuestMarkersEnabled()) ||
        (!from_guest && !EmulatorSettings.IsVkHostMarkersEnabled())) {
        return;
    }
    T8_DRAIN_DRAW_PIPE();
    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.beginDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT{
        .pLabelName = str.data(),
    });
}

void Rasterizer::ScopeMarkerEnd(bool from_guest) {
    if ((from_guest && !EmulatorSettings.IsVkGuestMarkersEnabled()) ||
        (!from_guest && !EmulatorSettings.IsVkHostMarkersEnabled())) {
        return;
    }
    T8_DRAIN_DRAW_PIPE();
    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.endDebugUtilsLabelEXT();
}

void Rasterizer::ScopedMarkerInsert(const std::string_view& str, bool from_guest) {
    if ((from_guest && !EmulatorSettings.IsVkGuestMarkersEnabled()) ||
        (!from_guest && !EmulatorSettings.IsVkHostMarkersEnabled())) {
        return;
    }
    T8_DRAIN_DRAW_PIPE();
    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.insertDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT{
        .pLabelName = str.data(),
    });
}

void Rasterizer::ScopedMarkerInsertColor(const std::string_view& str, const u32 color,
                                         bool from_guest) {
    if ((from_guest && !EmulatorSettings.IsVkGuestMarkersEnabled()) ||
        (!from_guest && !EmulatorSettings.IsVkHostMarkersEnabled())) {
        return;
    }
    T8_DRAIN_DRAW_PIPE();
    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.insertDebugUtilsLabelEXT(vk::DebugUtilsLabelEXT{
        .pLabelName = str.data(),
        .color = std::array<f32, 4>(
            {(f32)((color >> 16) & 0xff) / 255.0f, (f32)((color >> 8) & 0xff) / 255.0f,
             (f32)(color & 0xff) / 255.0f, (f32)((color >> 24) & 0xff) / 255.0f})});
}

} // namespace Vulkan

#else
#error "Non-__SWITCH__ build of this file is unsupported"
#endif

#ifdef T8_DRAW_PIPE
namespace Vulkan {

namespace {

struct alignas(8) DrawStageHeader {
    const Shader::Info* info;
    u16 user_data_words;
    u16 flat_words;
    u32 _pad;
    VAddr pgm_base;
};

struct alignas(8) DrawPacketHeader {
    const GraphicsPipeline* pipeline;
    u32 index_offset;
    u32 total_ud_words;
    u16 num_blocks;
    u8 is_indexed;
    u8 num_stages;
    u8 reg_reset;
#if defined(T8_DRAW_PIPE) &&                                                                       \
    (defined(T8_DRAW_PIPE_EOS) || defined(T8_DRAW_PIPE_COHERENCE) || defined(T8_OCCLUSION_QUERY) || \
     (defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM))
    u8 kind;
    u8 _pad[2];
#else
    u8 _pad[3];
#endif
    u64 rt_gen;
    std::array<AmdGpu::CbDbExtent, AmdGpu::NUM_COLOR_BUFFERS> last_cb_extent;
    AmdGpu::CbDbExtent last_db_extent;
};

#if defined(T8_DRAW_PIPE) &&                                                                       \
    (defined(T8_DRAW_PIPE_EOS) || defined(T8_DRAW_PIPE_COHERENCE) || defined(T8_OCCLUSION_QUERY) || \
     (defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM))
struct alignas(8) DrawCallbackHeader {
    void (*fn)(void*);
    u32 arg_bytes;
    u32 arg_offset;
};
#endif

} // namespace

const AmdGpu::Regs& Rasterizer::Regs() const noexcept {
    return DrawPipe::OnStageB() ? pipe_regs : liverpool->regs;
}

const AmdGpu::CbDbExtent& Rasterizer::LastCbExtent(u32 cb) const noexcept {
    return DrawPipe::OnStageB() ? pipe_last_cb_extent[cb] : liverpool->last_cb_extent[cb];
}

const AmdGpu::CbDbExtent& Rasterizer::LastDbExtent() const noexcept {
    return DrawPipe::OnStageB() ? pipe_last_db_extent : liverpool->last_db_extent;
}

u64 Rasterizer::RenderTargetGen() const noexcept {
    return DrawPipe::OnStageB() ? pipe_rt_gen : liverpool->GetRenderTargetGen();
}

void Rasterizer::DrainDrawPipe(u32 reason) {
    if (!draw_pipe || DrawPipe::OnStageB()) {
        return;
    }
    draw_pipe->Drain(reason);
}

#if defined(T8_DRAW_PIPE) &&                                                                       \
    (defined(T8_DRAW_PIPE_EOS) || defined(T8_DRAW_PIPE_COHERENCE) || defined(T8_OCCLUSION_QUERY) || \
     (defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM))
u64 Rasterizer::RunInOrder(void (*fn)(void*), const void* arg, u32 arg_bytes) {
    if (!draw_pipe || DrawPipe::OnStageB()) {
        if (fn) {
            fn(const_cast<void*>(arg));
        }
        return 0;
    }
    ASSERT(arg_bytes == 0 || arg != nullptr);
    constexpr size_t base_off = sizeof(DrawPacketHeader) + sizeof(DrawCallbackHeader);
    constexpr size_t align = 16;
    const size_t max_payload = base_off + (align - 1) + size_t{arg_bytes};
    ASSERT(max_payload <= (4u << 20) - 64u);

    const u64 pkt = draw_pipe->NextPacket();
    u8* base = draw_pipe->Begin(static_cast<u32>(max_payload));
    auto* hdr = reinterpret_cast<DrawPacketHeader*>(base);
    *hdr = {};
    hdr->kind = 1;

    const uintptr_t raw_addr = reinterpret_cast<uintptr_t>(base + base_off);
    const size_t arg_pad = (align - (raw_addr & (align - 1))) & (align - 1);
    const size_t arg_off = base_off + arg_pad;
    const u32 payload_bytes = static_cast<u32>(arg_off + arg_bytes);

    auto* cb = reinterpret_cast<DrawCallbackHeader*>(base + sizeof(DrawPacketHeader));
    cb->fn = fn;
    cb->arg_bytes = arg_bytes;
    cb->arg_offset = static_cast<u32>(arg_off);

    if (arg_bytes > 0) {
        std::memcpy(base + arg_off, arg, arg_bytes);
    }

    draw_pipe->Commit(payload_bytes);
    return pkt;
}

void Rasterizer::WaitForPipePacket(u64 pkt, u32 reason) {
    if (!draw_pipe || DrawPipe::OnStageB() || pkt == 0) {
        return;
    }
    draw_pipe->WaitForPacket(pkt, reason);
}

bool Rasterizer::ReachedPipePacket(u64 pkt) const {
    if (!draw_pipe || DrawPipe::OnStageB() || pkt == 0) {
        return true;
    }
    return draw_pipe->ReachedPacket(pkt);
}
#endif

bool Rasterizer::PostDraw(bool is_indexed, u32 index_offset, const GraphicsPipeline* pipeline) {
#ifdef LIFT_PROFILE_ME2
    return false;
#endif
    if (!draw_pipe || DrawPipe::OnStageB()) {
        return false;
    }
    auto& dirty = liverpool->PipeDirty();
    const u32 num_blocks = static_cast<u32>(dirty.blocks.count());

    const auto stages = pipeline->GetStages();
    std::array<DrawStageHeader, Shader::Info::MaxUdSnapshots> stage_hdrs{};
    u32 num_stages = 0;
    u32 total_ud_words = 0;
    for (const Shader::Info* stage : stages) {
        if (!stage) {
            continue;
        }
        if (num_stages == Shader::Info::MaxUdSnapshots) {
            return false;
        }
        const u32 ud_words = static_cast<u32>(stage->user_data.size());
        const u32 flat_words = static_cast<u32>(stage->flattened_ud_buf.size());
        stage_hdrs[num_stages++] = {
            .info = stage,
            .user_data_words = static_cast<u16>(ud_words),
            .flat_words = static_cast<u16>(flat_words),
            ._pad = 0,
            .pgm_base = stage->pgm_base,
        };
        total_ud_words += ud_words + flat_words;
    }

    const u32 payload_bytes = static_cast<u32>(
        sizeof(DrawPacketHeader) + size_t{num_stages} * sizeof(DrawStageHeader) +
        (size_t{num_blocks} * AmdGpu::RegDirty::BlockWords + total_ud_words) * sizeof(u32) +
        size_t{num_blocks} * sizeof(u16));
    if (payload_bytes > (4u << 20) - 64u) {
        return false;
    }

    u8* base = draw_pipe->Begin(payload_bytes);
    auto* hdr = reinterpret_cast<DrawPacketHeader*>(base);
    *hdr = {
        .pipeline = pipeline,
        .index_offset = index_offset,
        .total_ud_words = total_ud_words,
        .num_blocks = static_cast<u16>(num_blocks),
        .is_indexed = static_cast<u8>(is_indexed ? 1 : 0),
        .num_stages = static_cast<u8>(num_stages),
        .reg_reset = static_cast<u8>(dirty.reset ? 1 : 0),
#if defined(T8_DRAW_PIPE) &&                                                                       \
    (defined(T8_DRAW_PIPE_EOS) || defined(T8_DRAW_PIPE_COHERENCE) || defined(T8_OCCLUSION_QUERY) || \
     (defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM))
        .kind = 0,
#endif
        ._pad = {},
        .rt_gen = liverpool->GetRenderTargetGen(),
        .last_cb_extent = liverpool->last_cb_extent,
        .last_db_extent = liverpool->last_db_extent,
    };

    size_t off = sizeof(DrawPacketHeader);
    if (num_stages > 0) {
        std::memcpy(base + off, stage_hdrs.data(), size_t{num_stages} * sizeof(DrawStageHeader));
        off += size_t{num_stages} * sizeof(DrawStageHeader);
    }

    auto* reg_words = reinterpret_cast<u32*>(base + off);
    off += size_t{num_blocks} * AmdGpu::RegDirty::BlockWords * sizeof(u32);

    auto* ud_words = reinterpret_cast<u32*>(base + off);
    off += size_t{total_ud_words} * sizeof(u32);

    auto* block_ids = reinterpret_cast<u16*>(base + off);

    u32 bi = 0;
    for (size_t block = dirty.blocks._Find_first(); block < AmdGpu::RegDirty::NumBlocks;
         block = dirty.blocks._Find_next(block)) {
        block_ids[bi] = static_cast<u16>(block);
        std::memcpy(reg_words + size_t{bi} * AmdGpu::RegDirty::BlockWords,
                    liverpool->regs.reg_array.data() + block * AmdGpu::RegDirty::BlockWords,
                    AmdGpu::RegDirty::BlockWords * sizeof(u32));
        ++bi;
    }
    ASSERT(bi == num_blocks);

    u32* ud_cur = ud_words;
    for (const Shader::Info* stage : stages) {
        if (!stage) {
            continue;
        }
        if (!stage->user_data.empty()) {
            std::memcpy(ud_cur, stage->user_data.data(), stage->user_data.size() * sizeof(u32));
            ud_cur += stage->user_data.size();
        }
        if (!stage->flattened_ud_buf.empty()) {
            std::memcpy(ud_cur, stage->flattened_ud_buf.data(),
                        stage->flattened_ud_buf.size() * sizeof(u32));
            ud_cur += stage->flattened_ud_buf.size();
        }
    }

    dirty.Clear();
    draw_pipe->Commit(payload_bytes);
    return true;
}

void Rasterizer::RunDrawPacket(void* user, const u8* payload, u32 bytes) {
    static_cast<Rasterizer*>(user)->ExecDrawPacket(payload, bytes);
}

void Rasterizer::ExecDrawPacket(const u8* payload, u32 bytes) {
    ASSERT(bytes >= sizeof(DrawPacketHeader));
    const auto* hdr = reinterpret_cast<const DrawPacketHeader*>(payload);
#if defined(T8_DRAW_PIPE) &&                                                                       \
    (defined(T8_DRAW_PIPE_EOS) || defined(T8_DRAW_PIPE_COHERENCE) || defined(T8_OCCLUSION_QUERY) || \
     (defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM))
    if (hdr->kind == 1) {
        ASSERT(bytes >= sizeof(DrawPacketHeader) + sizeof(DrawCallbackHeader));
        const auto* cb =
            reinterpret_cast<const DrawCallbackHeader*>(payload + sizeof(DrawPacketHeader));
        ASSERT(cb->arg_offset >= sizeof(DrawPacketHeader) + sizeof(DrawCallbackHeader));
        ASSERT(size_t{cb->arg_offset} + cb->arg_bytes <= bytes);
        if (cb->fn) {
            void* arg_ptr =
                cb->arg_bytes > 0 ? const_cast<u8*>(payload + cb->arg_offset) : nullptr;
            cb->fn(arg_ptr);
        }
        return;
    }
#endif
    size_t off = sizeof(DrawPacketHeader);

    const auto* stage_hdrs = reinterpret_cast<const DrawStageHeader*>(payload + off);
    off += size_t{hdr->num_stages} * sizeof(DrawStageHeader);

    const auto* reg_words = reinterpret_cast<const u32*>(payload + off);
    off += size_t{hdr->num_blocks} * AmdGpu::RegDirty::BlockWords * sizeof(u32);

    const auto* ud_words = reinterpret_cast<const u32*>(payload + off);
    off += size_t{hdr->total_ud_words} * sizeof(u32);

    const auto* block_ids = reinterpret_cast<const u16*>(payload + off);

    if (hdr->reg_reset) {
        pipe_regs.SetDefaults();
    }
    for (u32 i = 0; i < hdr->num_blocks; ++i) {
        const u32 block = block_ids[i];
        std::memcpy(pipe_regs.reg_array.data() + block * AmdGpu::RegDirty::BlockWords,
                    reg_words + size_t{i} * AmdGpu::RegDirty::BlockWords,
                    AmdGpu::RegDirty::BlockWords * sizeof(u32));
    }

    pipe_rt_gen = hdr->rt_gen;
    pipe_last_cb_extent = hdr->last_cb_extent;
    pipe_last_db_extent = hdr->last_db_extent;

    ASSERT(hdr->num_stages <= Shader::Info::MaxUdSnapshots);
    const u32* ud_cur = ud_words;
    for (u32 i = 0; i < hdr->num_stages; ++i) {
        const auto& sh = stage_hdrs[i];
        const u32* ud_ptr = ud_cur;
        ud_cur += sh.user_data_words;
        const u32* flat_ptr = ud_cur;
        ud_cur += sh.flat_words;
        Shader::Info::ud_snapshots[i] = {
            .info = sh.info,
            .user_data = ud_ptr,
            .user_data_size = sh.user_data_words,
            .flat = flat_ptr,
            .flat_size = sh.flat_words,
            .pgm_base = sh.pgm_base,
        };
    }
    Shader::Info::num_ud_snapshots = hdr->num_stages;
    struct UdGuard {
        ~UdGuard() {
            Shader::Info::num_ud_snapshots = 0;
        }
    } ud_guard;

    RecordDraw(hdr->is_indexed != 0, hdr->index_offset, hdr->pipeline);
}

} // namespace Vulkan
#endif

#ifdef LIFT_PC_SAMPLER
namespace Vulkan {
namespace {
struct StageRepeatSample {
    std::uint64_t draw{};
    std::uint64_t hash{};
};

static thread_local std::uint64_t draws{}, pipe_same{}, srt_calls{}, srt_same{};
static thread_local const GraphicsPipeline* previous_pipeline{};
static thread_local std::array<StageRepeatSample, Shader::MaxStageTypes> previous_srt{};

void DrawRepeatSample::SampleStages() const {
    if (!pipeline) {
        return;
    }
    const auto draw = draws + 1;
    for (const auto* stage : pipeline->GetStages()) {
        if (!stage) {
            continue;
        }
        auto hash = RepeatHashSeed;
        RepeatHashWord(hash, stage->pgm_hash);
        for (const auto words : {stage->UserData(), stage->FlatUserData()}) {
            RepeatHashWord(hash, words.size());
            for (auto word : words) {
                RepeatHashWord(hash, word);
            }
        }
        auto& previous = previous_srt[static_cast<u32>(stage->l_stage)];
        ++srt_calls;
        if (previous.draw && previous.draw + 1 == draw && previous.hash == hash) {
            ++srt_same;
        }
        previous = {draw, hash};
    }
}

DrawRepeatSample::~DrawRepeatSample() {
    if (pipeline && pipeline == previous_pipeline) {
        ++pipe_same;
    }
    previous_pipeline = pipeline;
    if (++draws % 100000 != 0) {
        return;
    }

    // Renderer totals may trail the producer by the draws still queued in DrawPipe.
    std::uint64_t buffer[6];
    VideoCore::ReadRepeatCounters(buffer);
    std::uint64_t pipeline_counts[6], register_counts[4];
    ReadPipelineRepeatCounters(pipeline_counts);
    AmdGpu::ReadRegisterRepeatCounters(register_counts);
    char path[512];
    if (!lift_session_path(path, sizeof(path), "t47-repeat.log")) {
        return;
    }

    char line[1024];
    const int length = std::snprintf(
        line, sizeof(line),
        "T47_REPEAT draws=%" PRIu64 " pipe_same=%" PRIu64
        " srt_calls=%" PRIu64 " srt_same=%" PRIu64
        " vb_calls=%" PRIu64 " vb_same=%" PRIu64
        " tex_calls=%" PRIu64 " tex_same=%" PRIu64
        " sync_calls=%" PRIu64 " sync_hits=%" PRIu64
        " sync_last=%" PRIu64 " sync_iters=%" PRIu64
        " gen_hit=%" PRIu64 " gen_miss=%" PRIu64 " gen_miss_same_pipe=%" PRIu64
        " prog_calls=%" PRIu64 " prog_same_pgm=%" PRIu64 " prog_same_spec=%" PRIu64
        " sh_writes=%" PRIu64 " sh_same_bytes=%" PRIu64
        " ctx_writes=%" PRIu64 " ctx_same_bytes=%" PRIu64
        " tex_l1_hit=%" PRIu64 " tex_l1_miss=%" PRIu64 " tex_rebind=%" PRIu64 "\n",
        draws, pipe_same, srt_calls, srt_same, buffer[0], buffer[1],
        tex_calls.load(std::memory_order_relaxed), tex_same.load(std::memory_order_relaxed),
        buffer[2], buffer[3], buffer[4], buffer[5],
        pipeline_counts[0], pipeline_counts[1], pipeline_counts[2],
        pipeline_counts[3], pipeline_counts[4], pipeline_counts[5],
        register_counts[0], register_counts[1], register_counts[2], register_counts[3],
        tex_l1_hit.load(std::memory_order_relaxed), tex_l1_miss.load(std::memory_order_relaxed),
        tex_rebind.load(std::memory_order_relaxed));
    if (length <= 0 || static_cast<size_t>(length) >= sizeof(line)) {
        return;
    }

    const int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0644);
    if (fd >= 0) {
        (void)write(fd, line, static_cast<size_t>(length));
        close(fd);
    }
}
} // namespace
} // namespace Vulkan
#endif
