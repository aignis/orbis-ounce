#include "lift_g3_trace.h"
#include "terminal_gpu.h"
#include "blackbox116.h"
#include "journal115.h"
#include "t8_diag_switches.h"
#include "t63_submit_gate.h"
#include "t272_stage_diag.h"
#ifdef __SWITCH__
extern "C" void t33_submit(uint64_t,unsigned);
extern "C" void me2_rlog_line(const char *s) __attribute__((weak));
extern "C" void t33_fatal(const char*,int32_t);
#endif
#include "t8_frame_profile.h"
#include "t8_cp_scope_prof.h"
#include "t487_gpu_passes.h"
#include <unordered_map>
#if ME1_FASE0_DIAG || ME1_PASS_MAP
#include <algorithm>
#include <array>
#include <cstdio>
#include <deque>
#include <map>
#include <string>
#include <utility>
#include <vector>
#endif
#if ME1_PASS_MAP
extern "C" void lift_session_log_line(const char *line) __attribute__((weak));
#endif
#ifdef T8_OCCLUSION_QUERY
#include "t8_occlusion_query.h"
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
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
#include <functional>
namespace Vulkan {
static std::function<void()> s_end_rendering_callback;
static std::function<void(u64)> s_submit_callback;
} // namespace Vulkan
#endif
#ifdef __SWITCH__
// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/assert.h"
#include "common/debug.h"
#include "common/thread.h"

#include "video_core/renderer_vulkan/vk_instance.h"
#include "t514_device_fault.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "t577_progress.h"
#if ME1_HOST_IMPORT_BUFFERS
#include "t351_host_import.h"
#endif
#include "t249_oom_retry.h"
#include "t32_drain.h"

namespace T487 {
namespace {
constexpr unsigned MaxPasses=4096;
struct Capture {
 VkQueryPool pool{}; VkDevice device{}; Vulkan::Scheduler* owner{}; uint32_t bits{}; double period{};
 std::vector<Pass> passes; int render=-1, compute=-1, transfer=-1; unsigned dropped{};
};
Capture capture;
int Begin(Vulkan::Scheduler& s,bool compute,uint64_t hash,int lds) {
 auto& c=capture;
 if(c.passes.size()>=MaxPasses){++c.dropped;return -1;}
 auto index=static_cast<uint32_t>(c.passes.size());
 c.passes.push_back({index,compute,hash,0,lds,0,compute ? Category::Compute : Category::Draw});
 VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdWriteTimestamp(static_cast<VkCommandBuffer>(s.CommandBuffer()),VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,c.pool,index*2);
 return static_cast<int>(index);
}
void End(Vulkan::Scheduler& s,int index) {
 if(index<0)return;
 VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdWriteTimestamp(static_cast<VkCommandBuffer>(s.CommandBuffer()),VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,capture.pool,index*2+1);
}
}
void BeginRender(Vulkan::Scheduler& s){if(Active())capture.render=Begin(s,false,0,0);}
void EndRender(Vulkan::Scheduler& s){if(Active()){End(s,capture.render);capture.render=-1;}}
void Draw(uint64_t hash){
 if(!Active() || capture.render<0)return;
 auto& p=capture.passes[capture.render];
 if(!p.draws)p.hash=hash; else if(p.hash!=hash)p.hash=0;
 ++p.draws;
}
void BeginCompute(Vulkan::Scheduler& s,uint64_t hash,int lds){if(Active())capture.compute=Begin(s,true,hash,lds);}
void EndCompute(Vulkan::Scheduler& s){if(Active()){End(s,capture.compute);capture.compute=-1;}}
void BeginCategory(Vulkan::Scheduler& s,Category category){
 if(!Active() || capture.transfer>=0 || (category!=Category::UploadDetile && category!=Category::Stencil && category!=Category::StencilFlush && category!=Category::StencilDetile && category!=Category::StencilCopy))return;
 capture.transfer=Begin(s,false,0,0);
 if(capture.transfer>=0)capture.passes[capture.transfer].category=category;
}
void EndCategory(Vulkan::Scheduler& s){if(Active()){End(s,capture.transfer);capture.transfer=-1;}}
void Cancel(Vulkan::Scheduler& s) {
 if(!capture.owner) {state.store(0,std::memory_order_release);return;}
 if(capture.owner!=&s)return;
 s.Finish();
 VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyQueryPool(capture.device,capture.pool,nullptr);
 capture=Capture{};state.store(0,std::memory_order_release);
}
void FrameBoundary(Vulkan::Scheduler& s,const Vulkan::Instance& instance) {
 auto status=state.load(std::memory_order_acquire);
 if(status==3) {
  s.Finish(); // submits and waits for every recorded timestamp before reading/destroying
  std::vector<uint64_t> values(capture.passes.size()*2);
  VkResult rc=VK_SUCCESS;
  if(!values.empty()) rc=VULKAN_HPP_DEFAULT_DISPATCHER.vkGetQueryPoolResults(capture.device,capture.pool,0,values.size(),values.size()*sizeof(uint64_t),values.data(),sizeof(uint64_t),VK_QUERY_RESULT_64_BIT);
  if(rc==VK_SUCCESS) {
   const uint64_t mask=capture.bits>=64?~uint64_t{0}:(uint64_t{1}<<capture.bits)-1;
   for(size_t i=0;i<capture.passes.size();++i)capture.passes[i].gpu_us=double((values[2*i+1]-values[2*i])&mask)*capture.period/1000.;
  }
  std::string target; {std::lock_guard lock(request_mutex);target=path;}
  if(FILE* f=std::fopen(target.c_str(),"wx")) {
   if(rc==VK_SUCCESS) Write(f,capture.passes,capture.dropped);
   else std::fprintf(f,"timestamp_error=%d\n",int(rc));
   if(std::fclose(f)) std::fprintf(stderr,"T487 report close failed\n");
  } else std::fprintf(stderr,"T487 report open failed: %s\n",target.c_str());
  VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyQueryPool(capture.device,capture.pool,nullptr);
  capture=Capture{}; state.store(0,std::memory_order_release); return;
 }
 if(status!=2)return;
 auto& c=capture;
 c.owner=&s;
 auto physical=instance.GetPhysicalDevice();
 c.bits=physical.getQueueFamilyProperties().at(instance.GetGraphicsQueueFamilyIndex()).timestampValidBits;
 c.period=physical.getProperties().limits.timestampPeriod;
 c.device=static_cast<VkDevice>(instance.GetDevice());
 VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};ci.queryType=VK_QUERY_TYPE_TIMESTAMP;ci.queryCount=MaxPasses*2;
 if(!c.bits || c.period<=0 || VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateQueryPool(c.device,&ci,nullptr,&c.pool)!=VK_SUCCESS) {
  std::string target;{std::lock_guard lock(request_mutex);target=path;}
  if(FILE* f=std::fopen(target.c_str(),"wx")){std::fprintf(f,"timestamp_unavailable\n");std::fclose(f);}
  c=Capture{};state.store(0,std::memory_order_release);return;
 }
 s.EndRendering();
 VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdResetQueryPool(static_cast<VkCommandBuffer>(s.CommandBuffer()),c.pool,0,MaxPasses*2);
 state.store(3,std::memory_order_release);
}
} // namespace T487

#include "render116.h"
namespace Vulkan {

std::mutex Scheduler::submit_mutex;
namespace {
#if ME1_FASE0_DIAG
struct Fase0Submit {
    uint64_t tick{};
    uint64_t begin_ticks{};
    uint64_t dur_ticks{};
    uint64_t wall_ns{};
    uint64_t wait_ns{};
    uint32_t idx{};
    bool present{};
    bool ts_valid{};
};

struct Fase0Frame {
    uint64_t first_tick{}, last_tick{}, publication{};
    uint64_t begin{}, end{}, first_returned{}, returned{}, observed{};
    uint64_t wait_ns{}, busy_ticks{};
    unsigned pending_pairs{};
    bool begin_ready{}, end_ready{}, begin_query{}, end_query{}, missing_pair{};
    std::vector<Fase0Submit> submits;
};
#endif
struct TimestampRing {
    static constexpr unsigned Slots = 256;
    VkQueryPool pool{};
    VkDevice device{};
    uint32_t bits{};
    double period{};
    std::array<uint64_t, Slots> ticks{};
    int active = -1;
#if ME1_FASE0_DIAG
    std::array<uint64_t, Slots> frame_ids{};
    std::array<uint32_t, Slots> submit_indices{};
    std::map<uint64_t, Fase0Frame> frames;
    uint64_t frame_id{1}, present_tick{};
    uint32_t submit_lines_emitted{};
#endif
    T577::Window* progress{};
    uint64_t progress_queue{};
    uint64_t progress_last{},render_hash{};unsigned render_draws{};
};
std::mutex timestamp_mutex;
std::unordered_map<const Scheduler*, TimestampRing> timestamp_rings;
#if ME1_PASS_MAP
struct PassMapSlot {
    uint64_t submit_tick{};
    uint64_t frame{};
    uint64_t submit{};
    uint64_t cp_ns{};
    uint32_t pass{};
    uint32_t rt_fmt{};
    uint32_t ds_fmt{};
    uint32_t w{};
    uint32_t h{};
    uint32_t draws{};
    uint32_t queries{};
    uint8_t has_ts{};
    uint8_t sample_frame{};
};
struct PassMapKey {
    uint32_t rt_fmt;
    uint32_t ds_fmt;
    uint32_t w;
    uint32_t h;
    bool operator<(const PassMapKey& o) const noexcept {
        if (rt_fmt != o.rt_fmt) return rt_fmt < o.rt_fmt;
        if (ds_fmt != o.ds_fmt) return ds_fmt < o.ds_fmt;
        if (w != o.w) return w < o.w;
        return h < o.h;
    }
};
struct PassMapAgg {
    uint64_t passes{};
    uint64_t draws{};
    uint64_t queries{};
    uint64_t cp_ns{};
    uint64_t gpu_ns{};
};
struct PassMapState {
    static constexpr uint32_t kMaxSlots = 8192;
    static constexpr uint64_t kRecordingTick = ~uint64_t{0};
    VkQueryPool pool{};
    VkDevice device{};
    uint32_t bits{};
    double period{};
    uint64_t mask{};
    bool has_origin{};
    uint64_t origin_raw{};
    uint64_t cur_frame{1};
    uint32_t cur_pass{};
    uint32_t pending_rt_fmt{};
    uint32_t pending_ds_fmt{};
    bool pending_fmt_valid{};
    int active_slot{-1};
    uint64_t active_cp_start_ticks{};
    uint32_t alloc_cursor{};
    uint64_t next_top_frame{300};
    uint64_t last_resolved_frame{};
    uint64_t dropped_slots{};
    std::array<PassMapSlot, kMaxSlots> slots{};
    std::vector<uint32_t> cmdbuf_slots;
    std::deque<uint32_t> in_flight;
    std::map<PassMapKey, PassMapAgg> agg;
};
std::mutex pass_map_mutex;
PassMapState g_pass_map;

void PassMapEmitTopLocked(uint64_t frame) {
    if (!lift_session_log_line || g_pass_map.agg.empty()) {
        g_pass_map.agg.clear();
        return;
    }
    struct Entry {
        PassMapKey key;
        PassMapAgg agg;
    };
    std::vector<Entry> entries;
    entries.reserve(g_pass_map.agg.size());
    for (const auto& [k, v] : g_pass_map.agg) {
        entries.push_back({k, v});
    }
    char line[320];
    auto emit_metric = [&](const char* by, bool use_gpu) {
        std::sort(entries.begin(), entries.end(), [use_gpu](const Entry& a, const Entry& b) {
            return use_gpu ? (a.agg.gpu_ns > b.agg.gpu_ns) : (a.agg.cp_ns > b.agg.cp_ns);
        });
        const size_t limit = std::min<size_t>(entries.size(), 12u);
        for (size_t i = 0; i < limit; ++i) {
            const auto& e = entries[i];
            int n = std::snprintf(
                line, sizeof(line),
                "[PASS_MAP_TOP] final=0 frame=%llu by=%s rank=%zu rt_fmt=%u ds_fmt=%u w=%u h=%u "
                "passes=%llu draws=%llu queries=%llu cp_ns=%llu gpu_ns=%llu dropped=%llu",
                (unsigned long long)frame, by, i + 1, e.key.rt_fmt, e.key.ds_fmt, e.key.w, e.key.h,
                (unsigned long long)e.agg.passes, (unsigned long long)e.agg.draws,
                (unsigned long long)e.agg.queries, (unsigned long long)e.agg.cp_ns,
                (unsigned long long)e.agg.gpu_ns, (unsigned long long)g_pass_map.dropped_slots);
            if (n > 0) {
                lift_session_log_line(line);
            }
        }
    };
    emit_metric("cp_ns", false);
    emit_metric("gpu_ns", true);
    g_pass_map.agg.clear();
}

void PassMapInit(const Instance& instance) {
    std::lock_guard lock(pass_map_mutex);
    if (g_pass_map.pool) return;
    auto physical = instance.GetPhysicalDevice();
    auto families = physical.getQueueFamilyProperties();
    g_pass_map.bits = families.at(instance.GetGraphicsQueueFamilyIndex()).timestampValidBits;
    g_pass_map.period = physical.getProperties().limits.timestampPeriod;
    g_pass_map.device = static_cast<VkDevice>(instance.GetDevice());
    g_pass_map.mask = g_pass_map.bits >= 64 ? ~uint64_t{0} : (uint64_t{1} << g_pass_map.bits) - 1;
    if (!g_pass_map.bits || g_pass_map.period <= 0.0) return;
    VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    ci.queryType = VK_QUERY_TYPE_TIMESTAMP;
    ci.queryCount = PassMapState::kMaxSlots * 2;
    if (VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateQueryPool(g_pass_map.device, &ci, nullptr, &g_pass_map.pool) != VK_SUCCESS) {
        g_pass_map.pool = VK_NULL_HANDLE;
    }
}

void PassMapCollect(Scheduler* scheduler) {
    std::lock_guard lock(pass_map_mutex);
    while (!g_pass_map.in_flight.empty()) {
        const uint32_t idx = g_pass_map.in_flight.front();
        auto& sl = g_pass_map.slots[idx];
        if (sl.submit_tick == 0 || sl.submit_tick == PassMapState::kRecordingTick) break;
        if (!scheduler->GetMasterSemaphore()->IsFree(sl.submit_tick)) break;
        uint64_t t0_ns = 0, t1_ns = 0;
        if (sl.has_ts && g_pass_map.pool) {
            uint64_t vals[2]{};
            VkResult rc = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetQueryPoolResults(
                g_pass_map.device, g_pass_map.pool, idx * 2, 2,
                sizeof(vals), vals, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
            if (rc != VK_SUCCESS) break;
            const uint64_t raw0 = vals[0] & g_pass_map.mask;
            const uint64_t raw1 = vals[1] & g_pass_map.mask;
            if (!g_pass_map.has_origin) {
                g_pass_map.origin_raw = raw0;
                g_pass_map.has_origin = true;
            }
            const uint64_t d0 = (raw0 - g_pass_map.origin_raw) & g_pass_map.mask;
            const uint64_t dur = (raw1 - raw0) & g_pass_map.mask;
            t0_ns = static_cast<uint64_t>(static_cast<double>(d0) * g_pass_map.period);
            t1_ns = t0_ns + static_cast<uint64_t>(static_cast<double>(dur) * g_pass_map.period);
        }
        const uint64_t gpu_ns = (t1_ns >= t0_ns) ? (t1_ns - t0_ns) : 0ull;
        auto& a = g_pass_map.agg[PassMapKey{sl.rt_fmt, sl.ds_fmt, sl.w, sl.h}];
        ++a.passes;
        a.draws += sl.draws;
        a.queries += sl.queries;
        a.cp_ns += sl.cp_ns;
        a.gpu_ns += gpu_ns;

        if (sl.sample_frame && lift_session_log_line) {
            char line[256];
            int n = std::snprintf(
                line, sizeof(line),
                "[GPU_PASS_MAP] final=0 frame=%llu submit=%llu pass=%u rt_fmt=%u ds_fmt=%u "
                "w=%u h=%u draws=%u t0_ns=%llu t1_ns=%llu cp_ns=%llu queries=%u",
                (unsigned long long)sl.frame, (unsigned long long)sl.submit,
                sl.pass, sl.rt_fmt, sl.ds_fmt, sl.w, sl.h, sl.draws,
                (unsigned long long)t0_ns, (unsigned long long)t1_ns,
                (unsigned long long)sl.cp_ns, sl.queries);
            if (n > 0) {
                lift_session_log_line(line);
            }
        }
        const uint64_t resolved_frame = sl.frame;
        sl.submit_tick = 0;
        g_pass_map.in_flight.pop_front();
        if (resolved_frame > g_pass_map.last_resolved_frame) {
            g_pass_map.last_resolved_frame = resolved_frame;
            if (g_pass_map.last_resolved_frame >= g_pass_map.next_top_frame) {
                PassMapEmitTopLocked(g_pass_map.last_resolved_frame);
                g_pass_map.next_top_frame = ((g_pass_map.last_resolved_frame / 300ull) + 1ull) * 300ull;
            }
        }
    }
}

void PassMapBeginRendering(Scheduler& s, const RenderState& state) {
    std::lock_guard lock(pass_map_mutex);
    int found = -1;
    for (uint32_t k = 0; k < PassMapState::kMaxSlots; ++k) {
        const uint32_t idx = (g_pass_map.alloc_cursor + k) % PassMapState::kMaxSlots;
        if (g_pass_map.slots[idx].submit_tick == 0) {
            found = static_cast<int>(idx);
            g_pass_map.alloc_cursor = (idx + 1u) % PassMapState::kMaxSlots;
            break;
        }
    }
    if (found < 0) {
        ++g_pass_map.dropped_slots;
        g_pass_map.active_slot = -1;
        g_pass_map.pending_fmt_valid = false;
        return;
    }
    auto& sl = g_pass_map.slots[found];
    sl = PassMapSlot{};
    sl.submit_tick = PassMapState::kRecordingTick;
    sl.frame = g_pass_map.cur_frame;
    sl.pass = g_pass_map.cur_pass++;
    sl.rt_fmt = (g_pass_map.pending_fmt_valid && state.num_color_attachments > 0) ? g_pass_map.pending_rt_fmt : 0u;
    const bool has_ds = state.depth_stencil_attachment.has_depth || state.depth_stencil_attachment.has_stencil;
    sl.ds_fmt = (g_pass_map.pending_fmt_valid && has_ds) ? g_pass_map.pending_ds_fmt : 0u;
    sl.w = state.width;
    sl.h = state.height;
    sl.sample_frame = (sl.frame == 60ull || sl.frame % 180ull == 0ull) ? 1u : 0u;
    sl.has_ts = (g_pass_map.pool != VK_NULL_HANDLE) ? 1u : 0u;
    g_pass_map.pending_fmt_valid = false;
    if (sl.has_ts) {
        auto cmd = static_cast<VkCommandBuffer>(s.CommandBuffer());
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdResetQueryPool(cmd, g_pass_map.pool, static_cast<uint32_t>(found) * 2u, 2u);
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, g_pass_map.pool, static_cast<uint32_t>(found) * 2u);
    }
    g_pass_map.active_slot = found;
    g_pass_map.active_cp_start_ticks = T8::CpProf::ReadTicks();
    g_pass_map.cmdbuf_slots.push_back(static_cast<uint32_t>(found));
}

void PassMapEndRendering(Scheduler& s) {
    std::lock_guard lock(pass_map_mutex);
    if (g_pass_map.active_slot < 0) return;
    const uint64_t end_ticks = T8::CpProf::ReadTicks();
    auto& sl = g_pass_map.slots[g_pass_map.active_slot];
    sl.cp_ns = (end_ticks >= g_pass_map.active_cp_start_ticks)
        ? T8::CpProf::TicksToNs(end_ticks - g_pass_map.active_cp_start_ticks)
        : 0ull;
    if (sl.has_ts && g_pass_map.pool) {
        auto cmd = static_cast<VkCommandBuffer>(s.CommandBuffer());
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdWriteTimestamp(
            cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, g_pass_map.pool,
            static_cast<uint32_t>(g_pass_map.active_slot) * 2u + 1u);
    }
    g_pass_map.active_slot = -1;
}

void PassMapOnSubmit(uint64_t signal_value, bool is_present) {
    std::lock_guard lock(pass_map_mutex);
    for (uint32_t idx : g_pass_map.cmdbuf_slots) {
        g_pass_map.slots[idx].submit_tick = signal_value;
        g_pass_map.slots[idx].submit = signal_value;
        g_pass_map.in_flight.push_back(idx);
    }
    g_pass_map.cmdbuf_slots.clear();
    if (is_present) {
        ++g_pass_map.cur_frame;
        g_pass_map.cur_pass = 0;
    }
}

uint64_t PassMapMaxTick() {
    std::lock_guard lock(pass_map_mutex);
    uint64_t last = 0;
    for (uint32_t idx : g_pass_map.in_flight) {
        const uint64_t t = g_pass_map.slots[idx].submit_tick;
        if (t != 0 && t != PassMapState::kRecordingTick && t > last) last = t;
    }
    return last;
}

void PassMapDestroy(Scheduler* scheduler) {
    PassMapCollect(scheduler);
    std::lock_guard lock(pass_map_mutex);
    if (g_pass_map.pool) {
        VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyQueryPool(g_pass_map.device, g_pass_map.pool, nullptr);
        g_pass_map.pool = VK_NULL_HANDLE;
    }
    g_pass_map.cmdbuf_slots.clear();
    g_pass_map.in_flight.clear();
    g_pass_map.agg.clear();
    g_pass_map.active_slot = -1;
}
#endif
void InitTimestamps(const Scheduler* scheduler, const Instance& instance) {
#if ME1_PASS_MAP
    PassMapInit(instance);
#endif
    std::lock_guard lock(timestamp_mutex);
    auto& ring = timestamp_rings[scheduler];
    auto physical = instance.GetPhysicalDevice();
    auto families = physical.getQueueFamilyProperties();
    ring.bits = families.at(instance.GetGraphicsQueueFamilyIndex()).timestampValidBits;
    ring.period = physical.getProperties().limits.timestampPeriod;
    ring.device = static_cast<VkDevice>(instance.GetDevice());
    ring.progress_queue=reinterpret_cast<uint64_t>(static_cast<VkQueue>(instance.GetGraphicsQueue()));
#ifndef __SWITCH__
    std::fprintf(stderr,"T469 timestamps valid_bits=%u period_ns=%g\n",ring.bits,ring.period);
#endif
    if (!ring.bits || ring.period <= 0) return;
    VkQueryPoolCreateInfo ci{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    ci.queryType = VK_QUERY_TYPE_TIMESTAMP;
    ci.queryCount = TimestampRing::Slots * 2;
    if (VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateQueryPool(ring.device, &ci, nullptr, &ring.pool) != VK_SUCCESS)
        ring.pool = VK_NULL_HANDLE;
}
#if ME1_FASE0_DIAG
void Fase0Observe(Scheduler* scheduler, uint64_t tick, uint64_t now, uint64_t wait_ns) {
    std::lock_guard lock(timestamp_mutex);
    auto& ring = timestamp_rings.at(scheduler);
    for (auto& [id, frame] : ring.frames) {
        if (frame.last_tick && frame.last_tick <= tick && !frame.observed)
            frame.observed = now;
        if (frame.first_tick <= tick && (!frame.last_tick || tick <= frame.last_tick)) {
            frame.wait_ns += wait_ns;
            if (wait_ns) {
                for (auto& sub : frame.submits) {
                    if (sub.tick == tick) {
                        sub.wait_ns += wait_ns;
                        break;
                    }
                }
            }
        }
    }
}

void Fase0SubmitReturned(Scheduler* scheduler, uint64_t tick, uint64_t now, uint64_t wall_ns) {
    std::lock_guard lock(timestamp_mutex);
    auto& ring = timestamp_rings.at(scheduler);
    // EndTimestamp advances frame_id on the presenting submit.
    if (auto it = ring.frames.find(ring.frame_id - 1);
        it != ring.frames.end() && it->second.last_tick == tick) {
        auto& frame = it->second;
        if (frame.first_tick == tick) frame.first_returned = now;
        frame.returned = now;
        if (!frame.submits.empty() && frame.submits.back().tick == tick) {
            frame.submits.back().wall_ns = wall_ns;
        }
    } else if (auto current = ring.frames.find(ring.frame_id);
               current != ring.frames.end()) {
        auto& frame = current->second;
        if (frame.first_tick == tick) {
            frame.first_returned = now;
        }
        if (!frame.submits.empty() && frame.submits.back().tick == tick) {
            frame.submits.back().wall_ns = wall_ns;
        }
    }
}
#endif

void CollectTimestamps(Scheduler* scheduler) {
#if ME1_PASS_MAP
    PassMapCollect(scheduler);
#endif
    std::lock_guard lock(timestamp_mutex);
    auto& ring = timestamp_rings.at(scheduler);
#if ME1_FASE0_DIAG
    const auto completed = scheduler->GetMasterSemaphore()->KnownGpuTick();
    const auto observed = T8::Profile::Now();
    for (auto& [id, frame] : ring.frames) {
        if (frame.last_tick && frame.last_tick <= completed && !frame.observed)
            frame.observed = observed;
    }
#endif
    if (!ring.pool) return;
    for (unsigned i = 0; i < ring.Slots; ++i) {
        if (!ring.ticks[i] || !scheduler->GetMasterSemaphore()->IsFree(ring.ticks[i])) continue;
        uint64_t values[2]{};
        // No WAIT or PARTIAL: unavailable queries retain their slot until a later poll.
        auto result = VULKAN_HPP_DEFAULT_DISPATCHER.vkGetQueryPoolResults(ring.device, ring.pool, i * 2, 2,
            sizeof(values), values, sizeof(uint64_t), VK_QUERY_RESULT_64_BIT);
        TerminalGPU::Error("gpu.timestamp_query",int(result));
        if (result != VK_SUCCESS) continue;
        const uint64_t mask = ring.bits >= 64 ? ~uint64_t{0} : (uint64_t{1} << ring.bits) - 1;
        T8::Profile::gpu_ns.fetch_add(static_cast<uint64_t>(((values[1] - values[0]) & mask) * ring.period), std::memory_order_relaxed);
        ++T8::Profile::gpu_ts_submits;
#if ME1_FASE0_DIAG
        if (auto it = ring.frames.find(ring.frame_ids[i]); it != ring.frames.end()) {
            auto& frame = it->second;
            const uint64_t dur_ticks = (values[1] - values[0]) & mask;
            frame.busy_ticks += dur_ticks;
            --frame.pending_pairs;
            const uint32_t s_idx = ring.submit_indices[i];
            if (s_idx < frame.submits.size() && frame.submits[s_idx].tick == ring.ticks[i]) {
                auto& sub = frame.submits[s_idx];
                sub.begin_ticks = values[0] & mask;
                sub.dur_ticks = dur_ticks;
                sub.ts_valid = true;
            }
            if (frame.first_tick == ring.ticks[i]) {
                frame.begin = values[0];
                frame.begin_ready = true;
            }
            if (frame.last_tick == ring.ticks[i]) {
                frame.end = values[1];
                frame.end_ready = true;
            }
        }
#endif
        ring.ticks[i] = 0;
    }
}
void BeginTimestamp(Scheduler* scheduler) {
    CollectTimestamps(scheduler);
    std::lock_guard lock(timestamp_mutex);
    auto& ring = timestamp_rings.at(scheduler);
    ring.active = -1;
    if(ring.progress && !T577::fatal.load(std::memory_order_acquire)) {
        ring.progress->Poll(VULKAN_HPP_DEFAULT_DISPATCHER.vkGetEventStatus);
    }
    if (!ring.pool) return;
    for (unsigned i = 0; i < ring.Slots; ++i) {
        if (ring.ticks[i]) continue;
        ring.active = i;
        auto cmd = static_cast<VkCommandBuffer>(scheduler->CommandBuffer());
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdResetQueryPool(cmd, ring.pool, i * 2, 2);
        VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, ring.pool, i * 2);
        break;
    }
}
void EndTimestamp(Scheduler* scheduler, uint64_t tick) {
    std::lock_guard lock(timestamp_mutex);
    auto& ring = timestamp_rings.at(scheduler);
#if ME1_FASE0_DIAG
    if (ring.frame_id > 1 || ring.present_tick == tick) {
        auto& frame = ring.frames[ring.frame_id];
        if (!frame.first_tick) {
            frame.first_tick = tick;
            frame.begin_query = ring.frame_id > 1 && ring.active >= 0;
        }
        const uint32_t s_idx = static_cast<uint32_t>(frame.submits.size());
        frame.submits.push_back(Fase0Submit{
            .tick = tick,
            .idx = s_idx,
            .present = (ring.present_tick == tick),
        });
        if (ring.active >= 0) {
            ring.frame_ids[ring.active] = ring.frame_id;
            ring.submit_indices[ring.active] = s_idx;
            ++frame.pending_pairs;
        } else {
            frame.missing_pair = true;
        }
        if (ring.present_tick == tick) {
            frame.last_tick = tick;
            frame.end_query = ring.active >= 0;
            ++ring.frame_id;
            ring.present_tick = 0;
        }
    } else if (ring.active >= 0) {
        ring.frame_ids[ring.active] = 0;
    }
#endif
    if (ring.active < 0) return;
    VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdWriteTimestamp(static_cast<VkCommandBuffer>(scheduler->CommandBuffer()),
        VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, ring.pool, ring.active * 2 + 1);
    ring.ticks[ring.active] = tick;
    ring.active = -1;
}
void ProgressMark(Scheduler* scheduler,uint64_t gfx,uint64_t cs) {
    std::lock_guard lock(timestamp_mutex);
    auto& ring=timestamp_rings.at(scheduler);
    if constexpr(T577_ENABLE) {
        unsigned expected=1;
        if(!T577::fatal.load(std::memory_order_acquire) && T577::state.compare_exchange_strong(expected,2,std::memory_order_acq_rel)) {
            ring.progress=T577::Allocate();
            if(ring.progress) ring.progress->Init(ring.device,ring.progress_queue,VULKAN_HPP_DEFAULT_DISPATCHER.vkCreateEvent);
            else T577::state.store(4,std::memory_order_release);
        }
    }
    auto* w=ring.progress;
    if(w && !T577::fatal.load(std::memory_order_acquire))
        w->Mark(static_cast<VkCommandBuffer>(scheduler->CommandBuffer()),scheduler->CurrentTick(),gfx,cs,VULKAN_HPP_DEFAULT_DISPATCHER.vkCmdSetEvent);
}
#if ME1_FASE0_DIAG
} // namespace

void Fase0MarkPresent(Scheduler& scheduler, uint64_t tick) {
    std::lock_guard lock(timestamp_mutex);
    timestamp_rings.at(&scheduler).present_tick = tick;
}

void Fase0ConfirmPresent(Scheduler& scheduler, uint64_t tick, uint64_t publication) {
    std::lock_guard lock(timestamp_mutex);
    auto& ring = timestamp_rings.at(&scheduler);
    auto& frames = ring.frames;
    for (auto it = frames.begin(); it != frames.end(); ++it) {
        if (it->second.last_tick != tick) continue;
        if (publication) it->second.publication = publication;
        else frames.erase(it);
        break;
    }
}

std::string Fase0TakeGpu(Scheduler& scheduler) {
    CollectTimestamps(&scheduler);
    std::string log;
    std::lock_guard lock(timestamp_mutex);
    auto& ring = timestamp_rings.at(&scheduler);
    const uint64_t mask = ring.bits >= 64 ? ~uint64_t{0} : (uint64_t{1} << ring.bits) - 1;
    for (auto it = ring.frames.begin(); it != ring.frames.end();) {
        const auto& frame = it->second;
        if (!frame.publication) {
            ++it;
            continue;
        }
        const bool expired = ring.frame_id - it->first >= TimestampRing::Slots;
        const bool gpu_valid = frame.begin_query && frame.end_query &&
                               frame.begin_ready && frame.end_ready;
        const bool gpu_pending = frame.begin_query && frame.end_query && !gpu_valid;
        const bool completion_valid = frame.returned && frame.observed;
        if (!expired && (gpu_pending || frame.pending_pairs || !completion_valid)) {
            ++it;
            continue;
        }
        const auto gpu_ns = gpu_valid ? static_cast<uint64_t>(((frame.end - frame.begin) & mask) *
                                                              ring.period) : 0;
        const bool busy_valid = frame.begin_query && !frame.missing_pair && !frame.pending_pairs;
        const auto busy_ns = busy_valid ? static_cast<uint64_t>(frame.busy_ticks * ring.period) : 0;
        uint64_t union_ticks = 0;
        if (busy_valid) {
            std::vector<std::pair<int64_t, int64_t>> intervals;
            intervals.reserve(frame.submits.size());
            bool has_ref = false;
            uint64_t ref_begin = 0;
            for (const auto& sub : frame.submits) {
                if (!sub.ts_valid) continue;
                if (!has_ref) {
                    ref_begin = sub.begin_ticks;
                    has_ref = true;
                }
                int64_t rel_b = 0;
                if (mask == ~uint64_t{0}) {
                    rel_b = static_cast<int64_t>(sub.begin_ticks - ref_begin);
                } else {
                    const uint64_t diff = (sub.begin_ticks - ref_begin) & mask;
                    rel_b = (diff > (mask >> 1))
                                ? static_cast<int64_t>(diff) - static_cast<int64_t>(mask + 1)
                                : static_cast<int64_t>(diff);
                }
                intervals.emplace_back(rel_b, rel_b + static_cast<int64_t>(sub.dur_ticks));
            }
            if (!intervals.empty()) {
                std::sort(intervals.begin(), intervals.end(),
                          [](const auto& a, const auto& b) { return a.first < b.first; });
                int64_t cur_b = intervals[0].first;
                int64_t cur_e = intervals[0].second;
                for (size_t k = 1; k < intervals.size(); ++k) {
                    if (intervals[k].first <= cur_e) {
                        cur_e = std::max(cur_e, intervals[k].second);
                    } else {
                        union_ticks += static_cast<uint64_t>(cur_e - cur_b);
                        cur_b = intervals[k].first;
                        cur_e = intervals[k].second;
                    }
                }
                union_ticks += static_cast<uint64_t>(cur_e - cur_b);
            }
        }
        const auto union_ns = busy_valid
            ? static_cast<uint64_t>(static_cast<long double>(union_ticks) * static_cast<long double>(ring.period))
            : 0;
        const auto submit_span_wall_ns = frame.first_returned && frame.returned >= frame.first_returned ?
                                         frame.returned - frame.first_returned : 0;
        const auto completion_ns = completion_valid && frame.observed > frame.returned ?
                             frame.observed - frame.returned : 0;
        char line[384];
        std::snprintf(line, sizeof(line),
                      "FASE0_GPU pub=%llu tick=%llu gpu_valid=%u gpu_ns=%llu "
                      "gpu_busy_valid=%u gpu_busy_ns=%llu gpu_union_ns=%llu submit_span_wall_ns=%llu "
                      "completion_observed_valid=%u completion_observed_ns=%llu wait_ns=%llu\n",
                      (unsigned long long)frame.publication, (unsigned long long)frame.last_tick,
                      unsigned(gpu_valid), (unsigned long long)gpu_ns,
                      unsigned(busy_valid), (unsigned long long)busy_ns,
                      (unsigned long long)union_ns,
                      (unsigned long long)submit_span_wall_ns,
                      unsigned(completion_valid), (unsigned long long)completion_ns,
                      (unsigned long long)frame.wait_ns);
        log += line;
        if (frame.publication >= 2600 && frame.publication < 2780 && ring.submit_lines_emitted < 2500) {
            for (const auto& sub : frame.submits) {
                if (ring.submit_lines_emitted >= 2500) break;
                const uint64_t begin_ns = sub.ts_valid
                    ? static_cast<uint64_t>(static_cast<long double>(sub.begin_ticks) * static_cast<long double>(ring.period))
                    : 0;
                const uint64_t dur_ns = sub.ts_valid
                    ? static_cast<uint64_t>(static_cast<long double>(sub.dur_ticks) * static_cast<long double>(ring.period))
                    : 0;
                const uint64_t end_ns = begin_ns + dur_ns;
                char sline[320];
                std::snprintf(sline, sizeof(sline),
                              "FASE0_GPU_SUBMIT pub=%llu idx=%u present=%u begin_ns=%llu end_ns=%llu "
                              "dur_ns=%llu wall_ns=%llu wait_ns=%llu\n",
                              (unsigned long long)frame.publication,
                              sub.idx,
                              unsigned(sub.present ? 1 : 0),
                              (unsigned long long)begin_ns,
                              (unsigned long long)end_ns,
                              (unsigned long long)dur_ns,
                              (unsigned long long)sub.wall_ns,
                              (unsigned long long)sub.wait_ns);
                log += sline;
                ++ring.submit_lines_emitted;
            }
        }
        it = ring.frames.erase(it);
    }
    return log;
}

namespace {
#endif

void DestroyTimestamps(Scheduler* scheduler) {
    // Query pool lifetime includes every submitted command referencing it.
    uint64_t last = 0;
    {
        std::lock_guard lock(timestamp_mutex);
        for (auto tick : timestamp_rings.at(scheduler).ticks) last = std::max(last, tick);
        last=std::max(last,timestamp_rings.at(scheduler).progress_last);
    }
#if ME1_PASS_MAP
    last = std::max(last, PassMapMaxTick());
#endif
    if (last) scheduler->GetMasterSemaphore()->Wait(last);
    CollectTimestamps(scheduler);
#if ME1_PASS_MAP
    PassMapDestroy(scheduler);
#endif
    std::lock_guard lock(timestamp_mutex);
    auto& ring = timestamp_rings.at(scheduler);
    if (ring.pool) VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyQueryPool(ring.device, ring.pool, nullptr);
    if(ring.progress) ring.progress->Destroy(VULKAN_HPP_DEFAULT_DISPATCHER.vkDestroyEvent);
    timestamp_rings.erase(scheduler);
}
} // namespace

void T577Mark(Scheduler& s,uint64_t gfx,uint64_t cs){if constexpr(T577_ENABLE)ProgressMark(&s,gfx,cs);}
void T577Draw(Scheduler& s,uint64_t hash){
    if constexpr(T577_ENABLE) {std::lock_guard lock(timestamp_mutex);auto& r=timestamp_rings.at(&s);
    if(!r.render_draws)r.render_hash=hash;else if(r.render_hash!=hash)r.render_hash=0;++r.render_draws;}
}
void T577RenderEnd(Scheduler& s){
    if constexpr(T577_ENABLE) {uint64_t hash;unsigned count;
    {std::lock_guard lock(timestamp_mutex);auto& r=timestamp_rings.at(&s);hash=r.render_hash;count=r.render_draws;r.render_draws=0;r.render_hash=0;}
    if(count)ProgressMark(&s,hash,0);}
}
#if ME1_PASS_MAP
extern "C" void me1_pass_map_set_formats(uint32_t rt_fmt, uint32_t ds_fmt) {
    std::lock_guard lock(pass_map_mutex);
    g_pass_map.pending_rt_fmt = rt_fmt;
    g_pass_map.pending_ds_fmt = ds_fmt;
    g_pass_map.pending_fmt_valid = true;
}
extern "C" void me1_pass_map_on_draw(uint32_t query_active) {
    std::lock_guard lock(pass_map_mutex);
    if (g_pass_map.active_slot < 0) return;
    auto& sl = g_pass_map.slots[g_pass_map.active_slot];
    ++sl.draws;
    if (query_active) ++sl.queries;
}
#endif

Scheduler::Scheduler(const Instance& instance)
    : instance{instance}, master_semaphore{instance}, command_pool{instance, &master_semaphore} {
#if TRACY_GPU_ENABLED
    profiler_scope = reinterpret_cast<tracy::VkCtxScope*>(std::malloc(sizeof(tracy::VkCtxScope)));
#endif
    InitTimestamps(this, instance);
#ifdef T8_OCCLUSION_QUERY
    T8::OcclusionQuery::Init(this, instance);
#endif
    AllocateWorkerCommandBuffers();
    priority_pending_ops_thread =
        std::jthread(std::bind_front(&Scheduler::PriorityPendingOpsThread, this));
}

Scheduler::~Scheduler() {
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    s_end_rendering_callback = {};
    s_submit_callback = {};
#endif
    priority_pending_ops_thread.request_stop();
    priority_pending_ops_cv.notify_all();
    priority_pending_ops_thread.join();
    T487::Cancel(*this);
#ifdef T8_OCCLUSION_QUERY
    T8::OcclusionQuery::Destroy(this);
#endif
    DestroyTimestamps(this);
#if TRACY_GPU_ENABLED
    std::free(profiler_scope);
#endif
}

void Scheduler::BeginRendering(const RenderState& new_state) {
    T8_CP_PROF_SCOPE(Scheduler_BeginRendering);
    if (is_rendering && render_state == new_state) {
        return;
    }
    EndRendering();
    is_rendering = true;
    render_state = new_state;
    ++render_pass_gen;

    std::array<vk::RenderingAttachmentInfo, 8> color_attachments;
    for (u32 i = 0; i < render_state.num_color_attachments; ++i) {
        const auto& cb = render_state.color_attachments[i];
        color_attachments[i] = vk::RenderingAttachmentInfo{
            .imageView = cb.image_view,
            .imageLayout = cb.image_layout,
            .loadOp = cb.is_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
            .storeOp = vk::AttachmentStoreOp::eStore,
            .clearValue = vk::ClearValue{.color = vk::ClearColorValue{.uint32 = cb.clear_value}},
        };
    }

    const auto& db = render_state.depth_stencil_attachment;
    const vk::RenderingAttachmentInfo depth_attachment = {
        .imageView = db.image_view,
        .imageLayout = db.image_layout,
        .loadOp = db.depth_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue =
            vk::ClearValue{.depthStencil = vk::ClearDepthStencilValue{.depth = std::bit_cast<float>(
                                                                          db.clear_value[0])}},
    };
    const vk::RenderingAttachmentInfo stencil_attachment = {
        .imageView = db.image_view,
        .imageLayout = db.image_layout,
        .loadOp = db.stencil_clear ? vk::AttachmentLoadOp::eClear : vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
        .clearValue = vk::ClearValue{.depthStencil =
                                         vk::ClearDepthStencilValue{.stencil = db.clear_value[1]}},
    };

    const vk::RenderingInfo rendering_info = {
        .renderArea =
            {
                .offset = {0, 0},
                .extent = {render_state.width, render_state.height},
            },
        .layerCount = render_state.num_layers,
        .colorAttachmentCount = render_state.num_color_attachments,
        .pColorAttachments = color_attachments.data(),
        .pDepthAttachment = db.has_depth ? &depth_attachment : nullptr,
        .pStencilAttachment = db.has_stencil ? &stencil_attachment : nullptr,
    };

    if (T487::Active()) T487::BeginRender(*this);
#if ME1_PASS_MAP
    PassMapBeginRendering(*this, render_state);
#endif
    Blackbox116::Rendering(rendering_info);
    current_cmdbuf.beginRendering(rendering_info);
#ifdef T8_OCCLUSION_QUERY
    T8::OcclusionQuery::OnBeginRendering(*this);
#endif
}

void Scheduler::EndRendering() {
    T8_CP_PROF_SCOPE(Scheduler_EndRendering);
    if (!is_rendering) {
        return;
    }
    is_rendering = false;
    ++render_pass_gen;
    last_graphics_pipeline = VK_NULL_HANDLE;
#ifdef T8_OCCLUSION_QUERY
    T8::OcclusionQuery::EnsureClosed(*this);
#endif
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    if (s_end_rendering_callback) {
        s_end_rendering_callback();
    }
#endif
    current_cmdbuf.endRendering();
#if ME1_PASS_MAP
    PassMapEndRendering(*this);
#endif
    T577RenderEnd(*this);
    if (T487::Active()) T487::EndRender(*this);
}

void Scheduler::Flush(SubmitInfo& info) {
    T8_CP_PROF_SCOPE(Scheduler_Flush);
    // When flushing, we only send data to the driver; no waiting is necessary.
    SubmitExecution(info);
}

void Scheduler::Flush() {
    SubmitInfo info{};
    Flush(info);
}

void Scheduler::Finish() {
    T8_CP_PROF_SCOPE(Scheduler_Finish);
    T8::Profile::CountFinish();
    T8::Profile::Scope frame_finish{T8::Profile::finish};
    T3985::CauseScope cause_finish{T3985::Causes::Instance().finish};
    // When finishing, we need to wait for the submission to have executed on the device.
    const u64 presubmit_tick = CurrentTick();
    SubmitInfo info{};
    SubmitExecution(info);
    Wait(presubmit_tick);
}

void Scheduler::Wait(u64 tick) {
    if (tick >= master_semaphore.CurrentTick()) {
        // Make sure we are not waiting for the current tick without signalling
        SubmitInfo info{};
        Flush(info);
    }
#if ME1_FASE0_DIAG
    const auto wait_begin = T8::Profile::Now();
#endif
    master_semaphore.Wait(tick);
    G3(GPU_DONE_THROUGH, reinterpret_cast<uintptr_t>(this), tick, 0, 0, 0);
#if ME1_FASE0_DIAG
    const auto wait_end = T8::Profile::Now();
    Fase0Observe(this, tick, wait_end, wait_end - wait_begin);
#endif
    CollectTimestamps(this);
}

void Scheduler::PopPendingOperations() {
    std::unique_lock lk(pending_ops_mutex);
    T249::OnPop();
    T249::CallbackScope callback_scope;
    { T272::Caller refresh_caller{"Scheduler::PopPendingOperations"}; master_semaphore.Refresh(); }
    while (!pending_ops.empty() && master_semaphore.IsFree(pending_ops.front().gpu_tick)) {
        pending_ops.front().callback();
        pending_ops.pop();
    }
}

void Scheduler::PopPendingOperationsCached() {
    T8_CP_PROF_SCOPE(Scheduler_PopPendingOperationsCached);
    std::unique_lock lk(pending_ops_mutex);
    T249::OnPop();
    T249::CallbackScope callback_scope;
    while (!pending_ops.empty() && master_semaphore.IsFree(pending_ops.front().gpu_tick)) {
        pending_ops.front().callback();
        pending_ops.pop();
    }
}

void Scheduler::AllocateWorkerCommandBuffers() {
    T8_CP_PROF_SCOPE(Scheduler_AllocateWorkerCommandBuffers);
    const vk::CommandBufferBeginInfo begin_info = {
        .flags = vk::CommandBufferUsageFlagBits::eOneTimeSubmit,
    };

    current_cmdbuf = command_pool.Commit();
    Check(current_cmdbuf.begin(begin_info));
    BeginTimestamp(this);
#ifdef T8_OCCLUSION_QUERY
    T8::OcclusionQuery::OnNewCommandBuffer(*this);
#endif

    // Invalidate dynamic state so it gets applied to the new command buffer.
    dynamic_state.Invalidate();
    last_graphics_pipeline = VK_NULL_HANDLE;

#if TRACY_GPU_ENABLED
    auto* profiler_ctx = instance.GetProfilerContext();
    if (profiler_ctx) {
        static const auto scope_loc =
            GPU_SCOPE_LOCATION("Guest Frame", MarkersPalette::GpuMarkerColor);
        new (profiler_scope) tracy::VkCtxScope{profiler_ctx, &scope_loc, current_cmdbuf, true};
    }
#endif
}

void Scheduler::SubmitExecution(SubmitInfo& info) {
    T8_CP_PROF_SCOPE(Scheduler_SubmitExecution);
    T8::CpProf::RecordSubmit();
    ++T8::Profile::submits;
    std::scoped_lock lk{submit_mutex};
    T249::SubmitScope submit_scope;
    const u64 signal_value = master_semaphore.NextTick();

#if TRACY_GPU_ENABLED
    auto* profiler_ctx = instance.GetProfilerContext();
    if (profiler_ctx) {
        profiler_scope->~VkCtxScope();
        TracyVkCollect(profiler_ctx, current_cmdbuf);
    }
#endif

    EndRendering();
#if ME1_PASS_MAP
    PassMapOnSubmit(signal_value, info.num_wait_semas > 0);
#endif
#ifdef T8_OCCLUSION_QUERY
    T8::OcclusionQuery::EnsureClosed(*this);
#endif
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    if (s_end_rendering_callback) {
        s_end_rendering_callback();
    }
#endif
    EndTimestamp(this, signal_value);
    T514::Checkpoint(current_cmdbuf);
    Check(current_cmdbuf.end());

    const vk::Semaphore timeline = master_semaphore.Handle();
    info.AddSignal(timeline, signal_value);

    static constexpr std::array<vk::PipelineStageFlags, 2> wait_stage_masks = {
        vk::PipelineStageFlagBits::eAllCommands,
        vk::PipelineStageFlagBits::eColorAttachmentOutput,
    };

    const vk::TimelineSemaphoreSubmitInfo timeline_si = {
        .waitSemaphoreValueCount = info.num_wait_semas,
        .pWaitSemaphoreValues = info.wait_ticks.data(),
        .signalSemaphoreValueCount = info.num_signal_semas,
        .pSignalSemaphoreValues = info.signal_ticks.data(),
    };

    const vk::SubmitInfo submit_info = {
        .pNext = &timeline_si,
        .waitSemaphoreCount = info.num_wait_semas,
        .pWaitSemaphores = info.wait_semas.data(),
        .pWaitDstStageMask = wait_stage_masks.data(),
        .commandBufferCount = 1U,
        .pCommandBuffers = &current_cmdbuf,
        .signalSemaphoreCount = info.num_signal_semas,
        .pSignalSemaphores = info.signal_semas.data(),
    };


    t33_submit(signal_value,T32::in_drain);
#if ME1_HOST_IMPORT_BUFFERS
    std::vector<T351::Range> flushed_ranges;
    ASSERT_MSG(T351::FlushPending(flushed_ranges),"host arena batch flush failed");
#endif
    vk::Result submit_result;
#if ME1_FASE0_DIAG
    const auto fase0_submit_begin = T8::Profile::Now();
#endif
    {
        T8::Profile::CpScope timer{T8::Profile::cp_submit_ns};
        T8_CP_PROF_SCOPE(Scheduler_VulkanQueueSubmit);
        G3(GPU_SUBMIT, reinterpret_cast<uintptr_t>(this), signal_value, lift_g3_cp_ticket, 0, 0);
        static unsigned me2_sub_cnt = 0;
        const unsigned me2_sub_id = ++me2_sub_cnt;
        if (me2_sub_id <= 20 && me2_rlog_line) {
            char mb[80];
            std::snprintf(mb, sizeof mb, "ME2_SUB #%u before_submit", me2_sub_id);
            me2_rlog_line(mb);
        }
        submit_result = instance.GetGraphicsQueue().submit(submit_info, info.fence);
        if (me2_sub_id <= 20 && me2_rlog_line) {
            char mb[80];
            std::snprintf(mb, sizeof mb, "ME2_SUB #%u after_submit rc=%d", me2_sub_id, (int)submit_result);
            me2_rlog_line(mb);
        }
        G3(GPU_RETURN, reinterpret_cast<uintptr_t>(this), signal_value, submit_result == vk::Result::eSuccess, 0, 0);
    }
#if ME1_FASE0_DIAG
    if (submit_result == vk::Result::eSuccess) {
        const auto fase0_submit_end = T8::Profile::Now();
        Fase0SubmitReturned(this, signal_value, fase0_submit_end,
                            fase0_submit_end >= fase0_submit_begin ? fase0_submit_end - fase0_submit_begin : 0);
    }
#endif
#if ME1_HOST_IMPORT_BUFFERS
    TerminalGPU::Error("gpu.submit",int(submit_result));
    if (submit_result == vk::Result::eSuccess) T351::Submitted();
    else T351::SubmitFailed(flushed_ranges);
#endif
    if(T577_ENABLE && submit_result==vk::Result::eSuccess) {
        std::lock_guard lock(timestamp_mutex);
        if(auto* w=timestamp_rings.at(this).progress) {w->submitted=w->used;timestamp_rings.at(this).progress_last=signal_value;}
    }
    if (submit_result == vk::Result::eErrorDeviceLost) {Blackbox116::Dump("DeviceLost/submit", [&] { Journal115::Fatal(); T514::DeviceLost(instance.GetDevice(), instance.GetGraphicsQueue(), "submit"); });}
    if (submit_result == vk::Result::eErrorDeviceLost) t33_fatal("vkQueueSubmit",static_cast<int32_t>(submit_result));
    ASSERT_MSG(submit_result == vk::Result::eSuccess, "Submit failed {}",int(submit_result));

    // Finish semantics on the submitted tick, without recursively submitting an empty batch.
    // Candidate67: option slot 4 is an explicit GLOBAL submit wait, unrelated to file lifetime.
    // Keep the existing ABI/option index and T63 counters. Every submitted tick is eligible.
    static_assert(T537_BINK_FINISH_DEFAULT == 0, "Global submit wait must boot Off");
    T63::Submitted(signal_value,true);
    if (T8::Diag::Get(T8_DIAG_BINK_FINISH)) {
        T63::WaitScope gate_scope{signal_value};
        T8::Profile::CountFinish();
        T8::Profile::Scope timer{T8::Profile::finish};
#if ME1_FASE0_DIAG
        const auto wait_begin = T8::Profile::Now();
#endif
        master_semaphore.Wait(signal_value);
#if ME1_FASE0_DIAG
        const auto wait_end = T8::Profile::Now();
        Fase0Observe(this, signal_value, wait_end, wait_end - wait_begin);
#endif
        ++T63::returned;
    }
    { T272::Caller refresh_caller{"Scheduler::SubmitExecution"}; master_semaphore.Refresh(); }
    G3(GPU_DONE_THROUGH, reinterpret_cast<uintptr_t>(this), master_semaphore.KnownGpuTick(), 0, 0, 0);
#if ME1_FASE0_DIAG
    Fase0Observe(this, master_semaphore.KnownGpuTick(), T8::Profile::Now(), 0);
#endif
    AllocateWorkerCommandBuffers();

    // The submission boundary refreshed the tick above.
    PopPendingOperationsCached();
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    if (s_submit_callback) {
        s_submit_callback(signal_value);
    }
#endif
}

void Scheduler::PriorityPendingOpsThread(std::stop_token stoken) {
    Common::SetCurrentThreadName("shadPS4:GpuSchedPriorityPendingOpsRunner");

    while (!stoken.stop_requested()) {
        PendingOp op;
        {
            std::unique_lock lk(priority_pending_ops_mutex);
            priority_pending_ops_cv.wait(lk, stoken,
                                         [this] { return !priority_pending_ops.empty(); });
            if (stoken.stop_requested()) {
                break;
            }

            op = std::move(priority_pending_ops.front());
            priority_pending_ops.pop();
        }

        // Bounded waits let shutdown cancel an unsubmitted/retained EOS tick.
        // Timeout is never completion, and an error must never publish a label.
        vk::Result wait_result=vk::Result::eTimeout;
#if ME1_FASE0_DIAG
        const auto wait_begin = T8::Profile::Now();
#endif
        {
            LIFT_PC_WAIT_SCOPE(5);
            while(!stoken.stop_requested() && wait_result==vk::Result::eTimeout)
                wait_result=master_semaphore.Wait(op.gpu_tick,5'000'000);
        }
        ASSERT_MSG(stoken.stop_requested() || wait_result==vk::Result::eSuccess,
                   "Priority completion wait failed {}",int(wait_result));
        if (stoken.stop_requested()) {
            break;
        }

#if ME1_FASE0_DIAG
        const auto wait_end = T8::Profile::Now();
        if (wait_result == vk::Result::eSuccess)
            Fase0Observe(this, op.gpu_tick, wait_end, wait_end - wait_begin);
#endif
#if ME1_G3_TRACE
        if (wait_result == vk::Result::eSuccess)
            G3(GPU_DONE_THROUGH, reinterpret_cast<uintptr_t>(this), op.gpu_tick, 0, 0, 0);
#endif
        T249::CallbackScope callback_scope;
        op.callback();
    }
}

void DynamicState::Commit(const Instance& instance, const vk::CommandBuffer& cmdbuf) {
    if (dirty_state.viewports) {
        dirty_state.viewports = false;
        cmdbuf.setViewportWithCount(viewports);
    }
    if (dirty_state.scissors) {
        dirty_state.scissors = false;
        cmdbuf.setScissorWithCount(scissors);
    }
    if (dirty_state.depth_test_enabled) {
        dirty_state.depth_test_enabled = false;
        cmdbuf.setDepthTestEnable(depth_test_enabled);
    }
    if (dirty_state.depth_write_enabled) {
        dirty_state.depth_write_enabled = false;
        // Note that this must be set in a command buffer even if depth test is disabled.
        cmdbuf.setDepthWriteEnable(depth_write_enabled);
    }
    if (depth_test_enabled && dirty_state.depth_compare_op) {
        dirty_state.depth_compare_op = false;
        cmdbuf.setDepthCompareOp(depth_compare_op);
    }
    if (dirty_state.depth_bounds_test_enabled) {
        dirty_state.depth_bounds_test_enabled = false;
        if (instance.IsDepthBoundsSupported()) {
            cmdbuf.setDepthBoundsTestEnable(depth_bounds_test_enabled);
        }
    }
    if (depth_bounds_test_enabled && dirty_state.depth_bounds) {
        dirty_state.depth_bounds = false;
        if (instance.IsDepthBoundsSupported()) {
            cmdbuf.setDepthBounds(depth_bounds_min, depth_bounds_max);
        }
    }
    if (dirty_state.depth_bias_enabled) {
        dirty_state.depth_bias_enabled = false;
        cmdbuf.setDepthBiasEnable(depth_bias_enabled);
    }
    if (depth_bias_enabled && dirty_state.depth_bias) {
        dirty_state.depth_bias = false;
        cmdbuf.setDepthBias(depth_bias_constant, depth_bias_clamp, depth_bias_slope);
    }
    if (dirty_state.stencil_test_enabled) {
        dirty_state.stencil_test_enabled = false;
        cmdbuf.setStencilTestEnable(stencil_test_enabled);
    }
    if (stencil_test_enabled) {
        if (dirty_state.stencil_front_ops && dirty_state.stencil_back_ops &&
            stencil_front_ops == stencil_back_ops) {
            dirty_state.stencil_front_ops = false;
            dirty_state.stencil_back_ops = false;
            cmdbuf.setStencilOp(vk::StencilFaceFlagBits::eFrontAndBack, stencil_front_ops.fail_op,
                                stencil_front_ops.pass_op, stencil_front_ops.depth_fail_op,
                                stencil_front_ops.compare_op);
        } else {
            if (dirty_state.stencil_front_ops) {
                dirty_state.stencil_front_ops = false;
                cmdbuf.setStencilOp(vk::StencilFaceFlagBits::eFront, stencil_front_ops.fail_op,
                                    stencil_front_ops.pass_op, stencil_front_ops.depth_fail_op,
                                    stencil_front_ops.compare_op);
            }
            if (dirty_state.stencil_back_ops) {
                dirty_state.stencil_back_ops = false;
                cmdbuf.setStencilOp(vk::StencilFaceFlagBits::eBack, stencil_back_ops.fail_op,
                                    stencil_back_ops.pass_op, stencil_back_ops.depth_fail_op,
                                    stencil_back_ops.compare_op);
            }
        }
        if (dirty_state.stencil_front_reference && dirty_state.stencil_back_reference &&
            stencil_front_reference == stencil_back_reference) {
            dirty_state.stencil_front_reference = false;
            dirty_state.stencil_back_reference = false;
            cmdbuf.setStencilReference(vk::StencilFaceFlagBits::eFrontAndBack,
                                       stencil_front_reference);
        } else {
            if (dirty_state.stencil_front_reference) {
                dirty_state.stencil_front_reference = false;
                cmdbuf.setStencilReference(vk::StencilFaceFlagBits::eFront,
                                           stencil_front_reference);
            }
            if (dirty_state.stencil_back_reference) {
                dirty_state.stencil_back_reference = false;
                cmdbuf.setStencilReference(vk::StencilFaceFlagBits::eBack, stencil_back_reference);
            }
        }
        if (dirty_state.stencil_front_write_mask && dirty_state.stencil_back_write_mask &&
            stencil_front_write_mask == stencil_back_write_mask) {
            dirty_state.stencil_front_write_mask = false;
            dirty_state.stencil_back_write_mask = false;
            cmdbuf.setStencilWriteMask(vk::StencilFaceFlagBits::eFrontAndBack,
                                       stencil_front_write_mask);
        } else {
            if (dirty_state.stencil_front_write_mask) {
                dirty_state.stencil_front_write_mask = false;
                cmdbuf.setStencilWriteMask(vk::StencilFaceFlagBits::eFront,
                                           stencil_front_write_mask);
            }
            if (dirty_state.stencil_back_write_mask) {
                dirty_state.stencil_back_write_mask = false;
                cmdbuf.setStencilWriteMask(vk::StencilFaceFlagBits::eBack, stencil_back_write_mask);
            }
        }
        if (dirty_state.stencil_front_compare_mask && dirty_state.stencil_back_compare_mask &&
            stencil_front_compare_mask == stencil_back_compare_mask) {
            dirty_state.stencil_front_compare_mask = false;
            dirty_state.stencil_back_compare_mask = false;
            cmdbuf.setStencilCompareMask(vk::StencilFaceFlagBits::eFrontAndBack,
                                         stencil_front_compare_mask);
        } else {
            if (dirty_state.stencil_front_compare_mask) {
                dirty_state.stencil_front_compare_mask = false;
                cmdbuf.setStencilCompareMask(vk::StencilFaceFlagBits::eFront,
                                             stencil_front_compare_mask);
            }
            if (dirty_state.stencil_back_compare_mask) {
                dirty_state.stencil_back_compare_mask = false;
                cmdbuf.setStencilCompareMask(vk::StencilFaceFlagBits::eBack,
                                             stencil_back_compare_mask);
            }
        }
    }
    if (dirty_state.primitive_restart_enable) {
        dirty_state.primitive_restart_enable = false;
        cmdbuf.setPrimitiveRestartEnable(primitive_restart_enable);
    }
    if (dirty_state.rasterizer_discard_enable) {
        dirty_state.rasterizer_discard_enable = false;
        cmdbuf.setRasterizerDiscardEnable(rasterizer_discard_enable);
    }
    if (dirty_state.cull_mode) {
        dirty_state.cull_mode = false;
        cmdbuf.setCullMode(cull_mode);
    }
    if (dirty_state.front_face) {
        dirty_state.front_face = false;
        cmdbuf.setFrontFace(front_face);
    }
    if (dirty_state.blend_constants) {
        dirty_state.blend_constants = false;
        cmdbuf.setBlendConstants(blend_constants.data());
    }
    if (dirty_state.color_write_masks) {
        dirty_state.color_write_masks = false;
        if (instance.IsDynamicColorWriteMaskSupported()) {
            cmdbuf.setColorWriteMaskEXT(0, color_write_masks);
        }
    }
    if (dirty_state.line_width) {
        dirty_state.line_width = false;
        cmdbuf.setLineWidth(line_width);
    }
    if (dirty_state.feedback_loop_enabled && instance.IsAttachmentFeedbackLoopLayoutSupported()) {
        dirty_state.feedback_loop_enabled = false;
        cmdbuf.setAttachmentFeedbackLoopEnableEXT(feedback_loop_enabled
                                                      ? vk::ImageAspectFlagBits::eColor
                                                      : vk::ImageAspectFlagBits::eNone);
    }
}

#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
void Scheduler::SetEndRenderingCallback(std::function<void()> callback) {
    s_end_rendering_callback = std::move(callback);
}

void Scheduler::SetSubmitCallback(std::function<void(u64)> callback) {
    s_submit_callback = std::move(callback);
}
#endif

} // namespace Vulkan

#else
#error "Non-__SWITCH__ build of this file is unsupported"
#endif
