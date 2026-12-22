#include "lift_g3_trace.h"
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
extern "C" void lift_c2_note_translator_label(void) __attribute__((weak));
#endif
#include <atomic>
#include <cstdint>
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
static std::atomic<uint64_t> g_c2_cp_req{0};
static std::atomic<uint64_t> g_c2_cp_comp{0};
static std::atomic<uint32_t> g_c2_cp_nsub{0};
static std::atomic<uint32_t> g_c2_cp_ncmd{0};
static std::atomic<uint32_t> g_c2_cp_last_op{0};
static std::atomic<uint64_t> g_c2_cp_wrm_addr{0};
static std::atomic<uint32_t> g_c2_cp_wrm_cur{0};
static std::atomic<uint32_t> g_c2_cp_wrm_ref{0};
extern "C" void lift_c2_cp_diag_snapshot(uint64_t* req, uint64_t* comp, uint32_t* nsub, uint32_t* ncmd,
                                          uint32_t* last_op, uint64_t* wrm_addr, uint32_t* wrm_cur, uint32_t* wrm_ref) {
    if (req) *req = g_c2_cp_req.load(std::memory_order_acquire);
    if (comp) *comp = g_c2_cp_comp.load(std::memory_order_acquire);
    if (nsub) *nsub = g_c2_cp_nsub.load(std::memory_order_acquire);
    if (ncmd) *ncmd = g_c2_cp_ncmd.load(std::memory_order_acquire);
    if (last_op) *last_op = g_c2_cp_last_op.load(std::memory_order_acquire);
    if (wrm_addr) *wrm_addr = g_c2_cp_wrm_addr.load(std::memory_order_acquire);
    if (wrm_cur) *wrm_cur = g_c2_cp_wrm_cur.load(std::memory_order_acquire);
    if (wrm_ref) *wrm_ref = g_c2_cp_wrm_ref.load(std::memory_order_acquire);
}
#endif
#if ME1_G3_TRACE
#include <mutex>
#include <unordered_map>
namespace {
std::mutex g3_tasks_mutex;
std::unordered_map<void*, std::pair<uint64_t, bool>> g3_tasks;
}
#endif

#ifdef LIFT_PC_SAMPLER
#include <atomic>
#include <cstdint>

#define u128 nx_u128
extern "C" {
#include <switch/kernel/thread.h>
}
#undef u128

extern "C" void lift_pc_sampler_set_cp_handle(uint32_t handle);
extern "C" void lift_pc_sampler_set_wait_site(uint8_t site);

namespace AmdGpu {
namespace {
std::atomic<std::uint64_t> sh_writes{}, sh_same_bytes{}, ctx_writes{}, ctx_same_bytes{};
}

void ReadRegisterRepeatCounters(std::uint64_t (&values)[4]) {
    values[0] = sh_writes.load(std::memory_order_relaxed);
    values[1] = sh_same_bytes.load(std::memory_order_relaxed);
    values[2] = ctx_writes.load(std::memory_order_relaxed);
    values[3] = ctx_same_bytes.load(std::memory_order_relaxed);
}
} // namespace AmdGpu

namespace {
struct CpSamplerRegistration {
    CpSamplerRegistration() {
        lift_pc_sampler_set_cp_handle(threadGetSelf()->handle);
    }
    ~CpSamplerRegistration() {
        lift_pc_sampler_set_cp_handle(0);
    }
};
struct LiftPcWaitScope {
    explicit LiftPcWaitScope(uint8_t site) { lift_pc_sampler_set_wait_site(site); }
    ~LiftPcWaitScope() { lift_pc_sampler_set_wait_site(0); }
};
} // namespace
#define LIFT_PC_WAIT_SCOPE(site) LiftPcWaitScope _lift_pc_wait_scope_##__LINE__(site)
#else
#define LIFT_PC_WAIT_SCOPE(site) do {} while (0)
#endif

#ifdef ME1_OVERLAP_TRACE
extern "C" void lift_overlap_trace_guest_write(unsigned kind);
#endif
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
#include <functional>
#include <mutex>
extern "C" {
void me1_l2_ec_act_set_cp_ready(uint32_t ready);
int me1_l2_ec_act_cp_has_slice(void);
int me1_l2_ec_act_cp_pop(uint64_t* out_frame_id, const uint32_t** out_words, uint32_t* out_dwords);
void me1_l2_ec_act_cp_done(uint64_t frame_id, uint32_t dwords);
}
namespace {
std::mutex g_l2_ec_wake_mu;
std::function<void()> g_l2_ec_wake_fn;
} // namespace
extern "C" void me1_l2_ec_act_wake_cp(void) {
    std::scoped_lock lk{g_l2_ec_wake_mu};
    if (g_l2_ec_wake_fn) {
        g_l2_ec_wake_fn();
    }
}
#endif
#ifdef ME1_ORBIS_RHI_P1B_STAGES_MEMO
extern "C" void orbis_rhi_p1b_stg_bump_epoch() noexcept;
#endif
#if ME1_NATIVE_PASS_DCB_TOKEN && NATIVE_PASS_CORE_ENABLED
extern "C" void me1_native_pass_on_dcb_token(void* rasterizer_ptr, uint32_t slice_id, uint32_t flags);
#endif
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
extern "C" {
void me1_ue3_bp_shadow_on_token(uint32_t pass_seq, uint32_t group_id, uint32_t ordinal,
                                uint32_t slot_idx);
void me1_ue3_bp_shadow_on_barrier(void);
}
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
extern "C" {
void me1_ue3_bp_active_on_token(uint32_t role, uint32_t pass_seq, uint32_t group_id,
                                uint32_t ordinal, uint32_t slot_idx, uint64_t dcb_base);
void me1_ue3_bp_active_on_barrier(void);
}
#endif
#if defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS
extern "C" void me1_ue3_native_depth_on_dcb_token(void* rasterizer_ptr, uint32_t batch_id, uint32_t seq);
#endif
extern "C" __attribute__((weak)) void me1_ue3_native_occl_on_dcb_token(void* rasterizer_ptr, uint32_t batch_id, uint32_t seq);
#if ME1_ORBIS_RHI_B1_SHADOW
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <unordered_map>
extern "C" {
__attribute__((weak)) void me1_orbis_b1_on_submit_ticket(uint64_t dcb_guest_base, uint64_t ticket);
__attribute__((weak)) void me1_orbis_b1_cp_begin(uint64_t dcb_guest_base, uint64_t ticket, uint64_t completed_gpu_tick);
__attribute__((weak)) void me1_orbis_b1_cp_pm4_draw(uint32_t packet_dw, uint32_t ib_nesting, uint32_t pred_active, uint32_t query_state);
__attribute__((weak)) void me1_orbis_b1_cp_validate_draw(uint64_t ib_addr, uint32_t index_count, uint32_t index_width, uint32_t prim_type, uint32_t num_instances, uint32_t prim_restart, uint32_t vb_count, uint64_t vb0_addr, uint32_t vb0_stride, int32_t vtx_offset, uint32_t inst_offset, uint32_t aliasing_or_gpu_mod, uint64_t current_gpu_tick);
__attribute__((weak)) void me1_orbis_b1_cp_end(uint64_t dcb_guest_base, uint64_t ticket, uint64_t last_gpu_tick);
__attribute__((weak)) void me1_orbis_b1_update_gpu_tick(uint64_t completed_gpu_tick);
}
namespace {
struct B1DcbInfo {
    uint64_t dcb_guest{};
    uint64_t ticket{};
};
std::mutex g_b1_map_mutex;
std::unordered_map<const void*, uint64_t> g_b1_pending_guest_map;
std::unordered_map<const void*, B1DcbInfo> g_b1_dcb_map;
uint64_t g_b1_active_dcb_guest = 0;
uint64_t g_b1_active_ticket = 0;
uint32_t g_b1_ib_depth = 0;
uint32_t g_b1_pred_active = 0;
uint32_t g_b1_query_state = 0;
uint64_t g_b1_last_gpu_use = 0;
} // namespace
extern "C" void me1_orbis_b1_register_dcb_guest(const void* host_words, uint64_t guest_addr) {
    std::scoped_lock lk{g_b1_map_mutex};
    g_b1_pending_guest_map.insert_or_assign(host_words, guest_addr);
}
#endif

#if OVERLAP_TRACE
#include <chrono>
#include <cstdint>
extern "C" void lift_overlap_trace_cp_wait(uint64_t ns, int label);
extern "C" void lift_overlap_trace_cp_eos(uint64_t ns);
extern "C" uint64_t lift_overlap_trace_begin();
extern "C" void lift_overlap_trace_cp_split(uint64_t start);
#define CP_RESUME(task) do { const auto start = lift_overlap_trace_begin(); (task).resume(); lift_overlap_trace_cp_split(start); } while (false)

namespace {
struct OverlapCpWait {
    using Clock = std::chrono::steady_clock;
    Clock::time_point start;
    bool label;
    bool eos = false;
    bool count_ready = false;
    ~OverlapCpWait() {
        if (start != Clock::time_point{}) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start);
            const auto ns = static_cast<uint64_t>(elapsed.count());
            if (eos) lift_overlap_trace_cp_eos(ns);
            else lift_overlap_trace_cp_wait(ns, label);
        } else if (count_ready) {
            lift_overlap_trace_cp_wait(0, label);
        }
    }
};
}
#else
#define CP_RESUME(task) (task).resume()
#endif

#include "t3077_admission.h"
#include "t3147_capture.h"

#ifdef ME1_F1_SH_GEN_VERIFY
#include <atomic>
#include <cstdint>

namespace {
std::atomic<std::uint64_t> g_f1_sh_gen_verify_skipped_bumps{0};
} // namespace

extern "C" std::uint64_t t8_f1_sh_gen_verify_skipped_bumps() noexcept {
    return g_f1_sh_gen_verify_skipped_bumps.load(std::memory_order_relaxed);
}
#endif
#include "t3018_profile.h"
#include "t2736_hooks.h"
#include "candidate115.h"
#include "t8_cp_scope_prof.h"
#if defined(T8_OCCLUSION_QUERY) && T8_OCCLUSION_QUERY
#include <chrono>
#include "../10/t8_occlusion_query.h"
#endif
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
#include <bit>
namespace {
struct PipeStatControl {
    u32 instance_mask{};
    u32 num_dbs{};
    u32 stride{};
} s_pipe_stat_control{};
} // namespace
#endif
#ifdef T8_DRAIN_TEST
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <thread>
#endif
#ifdef __SWITCH__
#include "video_core/renderer_vulkan/vk_common.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "t351_host_import.h"
#include <atomic>
#include <memory>
#include <semaphore>
#include "t8_diag_switches.h"
#include "t8_frame_profile.h"
extern "C" { std::atomic<unsigned long long> t419_eop_finishes{0}; }
// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <boost/preprocessor/stringize.hpp>

#include "common/assert.h"
#include "common/debug.h"
#include "common/polyfill_thread.h"
#include "common/thread.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/videoout/driver.h"
#include "core/memory.h"
#include "core/platform.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/amdgpu/pm4_cmds.h"
#include "video_core/renderdoc.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"

namespace Candidate115 {
static void CheckDestination(const char* kind, uint64_t addr, uint64_t bytes) {
    static std::array<std::atomic<uint64_t>,3> reported{};
    Destination(addr,bytes,[](uint64_t a,uint64_t n) {
        if(a<Core::Memory::ManagedMinimum || a>T8::guest_size || n>T8::guest_size-a) return false;
        const auto end=a+n;
        while(a<end) {
            uint64_t next=a;
            for(auto r:T8::mapped) if(r.begin<=a && r.end>next) next=r.end;
            if(next==a) return false;
            a=std::min(next,end);
        }
        return true;
    },[kind](uint64_t a,uint64_t n) {
        const size_t index=kind[0]=='E' ? 0 : kind[0]=='R' ? 1 : 2;
        if(reported[index].fetch_add(1)>=32) return; // exact first 32 per opcode; total remains counted
        Candidate115::Evidence("115 unmapped_destination kind=%s address=0x%llx bytes=%llu\n",kind,
                     (unsigned long long)a,(unsigned long long)n);
    });
}
}
namespace AmdGpu {

#if ME1_FASE0_DIAG
namespace {
thread_local std::array<uint64_t, 6> fase0_cp{};
thread_local bool fase0_nested_gfx = false;

void Fase0Count(unsigned kind, size_t words) {
    if (!words) return;
    ++fase0_cp[kind * 2];
    fase0_cp[kind * 2 + 1] += words * sizeof(u32);
}
} // namespace

void Fase0TakeCp(std::array<uint64_t, 6>& counts) {
    counts = std::exchange(fase0_cp, {});
}
#endif

#if ME1_ORBIS_RHI_B1_SHADOW
/**
 * Updates g_b1_query_state on PM4 EventWrite:
 * 0 = no active ZPass query, 1 = active ZPass query, 2 = unknown/other query.
 * Flushes, syncs, and control/reset events leave the ZPass query state intact.
 */
static inline void b1_update_query_state(const PM4CmdEventWrite* event) {
    const auto etype = event->event_type.Value();
    const auto eidx = event->event_index.Value();
    if (etype == EventType::PixelPipeStatDump ||
        etype == EventType::ZpassDone ||
        eidx == EventIndex::ZpassDone) {
        if (g_b1_query_state == 0u) {
            g_b1_query_state = 1u;
        } else if (g_b1_query_state == 1u) {
            g_b1_query_state = 0u;
        }
        return;
    }
    switch (etype) {
    case EventType::SoVgtStreamoutFlush:
    case EventType::PixelPipeStatControl:
    case EventType::PixelPipeStatReset:
    case EventType::CacheFlushTs:
    case EventType::ContextDone:
    case EventType::CacheFlush:
    case EventType::CsPartialFlush:
    case EventType::VgtStreamoutSync:
    case EventType::VgtStreamoutReset:
    case EventType::EndOfPipeIncrDe:
    case EventType::EndOfPipeIbEnd:
    case EventType::RstPixCnt:
    case EventType::VsPartialFlush:
    case EventType::PsPartialFlush:
    case EventType::FlushHsOutput:
    case EventType::FlushLsOutput:
    case EventType::CacheFlushAndInvTsEvent:
    case EventType::CacheFlushAndInvEvent:
    case EventType::FlushEsOutput:
    case EventType::FlushGsOutput:
    case EventType::ResetVtxCnt:
    case EventType::VgtFlush:
    case EventType::ScSendDbVpz:
    case EventType::BottomOfPipeTs:
    case EventType::DbCacheFlushAndInv:
    case EventType::FlushAndInvDbDataTs:
    case EventType::FlushAndInvDbMeta:
    case EventType::FlushAndInvCbDataTs:
    case EventType::FlushAndInvCbMeta:
    case EventType::CsDone:
    case EventType::PsDone:
    case EventType::FlushAndInvCbPixelData:
        break;
    default:
        g_b1_query_state = 2u;
        break;
    }
}
#endif

static const char* dcb_task_name{"DCB_TASK"};
static const char* ccb_task_name{"CCB_TASK"};

#define MAX_NAMES 56
static_assert(Liverpool::NumComputeRings <= MAX_NAMES);

#define NAME_NUM(z, n, name) BOOST_PP_STRINGIZE(name) BOOST_PP_STRINGIZE(n),
#define NAME_ARRAY(name, num) {BOOST_PP_REPEAT(num, NAME_NUM, name)}

static const char* acb_task_name[] = NAME_ARRAY(ACB_TASK, MAX_NAMES);

#ifdef ME1_CP_DIFF_BENCH
} // namespace AmdGpu
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>
namespace AmdGpu {
namespace {
struct CpAbCmdPair {
    std::vector<u32> dcb;
    std::vector<u32> ccb;
};
struct CpAbSubmitBatch {
    std::vector<CpAbCmdPair> cmds;
};
struct CpAbGuestRange {
    uint64_t begin;
    uint64_t end;
    std::vector<u8> bytes;
};
Liverpool* g_cp_ab_liverpool = nullptr;
bool g_cp_ab_replay_sync = false;
std::atomic<bool> g_cp_ab_capture_a{false};
std::mutex g_cp_ab_mutex;
std::vector<CpAbSubmitBatch> g_cp_ab_submits;
std::vector<CpAbGuestRange> g_cp_ab_guest_ranges;
size_t g_cp_ab_guest_bytes = 0;
constexpr size_t kCpAbMaxGuestBytes = 64u * 1024u * 1024u;
AmdGpu::Regs g_cp_ab_snap_regs{};
std::array<CbDbExtent, NUM_COLOR_BUFFERS> g_cp_ab_snap_cb_extent{};
CbDbExtent g_cp_ab_snap_db_extent{};
AmdGpu::Regs g_cp_ab_post_regs{};
std::array<CbDbExtent, NUM_COLOR_BUFFERS> g_cp_ab_post_cb_extent{};
CbDbExtent g_cp_ab_post_db_extent{};

bool CpAbGuestMapped(uint64_t a, uint64_t n) {
    if (a < Core::Memory::ManagedMinimum || a > T8::guest_size || n > T8::guest_size - a) {
        return false;
    }
    const uint64_t end = a + n;
    while (a < end) {
        uint64_t next = a;
        for (auto r : T8::mapped) {
            if (r.begin <= a && r.end > next) next = r.end;
        }
        if (next == a) return false;
        a = std::min(next, end);
    }
    return true;
}
} // namespace

extern "C" void me1_cp_ab_record_guest_range(uint64_t addr, uint64_t size) {
    if (!g_cp_ab_capture_a.load(std::memory_order_acquire) || size == 0 || size > 16u * 1024u * 1024u) {
        return;
    }
    if (!CpAbGuestMapped(addr, size)) {
        return;
    }
    const uint64_t begin = addr;
    const uint64_t end = addr + size;
    std::scoped_lock lk{g_cp_ab_mutex};
    for (const auto& r : g_cp_ab_guest_ranges) {
        if (r.begin <= begin && r.end >= end) {
            return;
        }
    }
    if (g_cp_ab_guest_bytes + size > kCpAbMaxGuestBytes) {
        return;
    }
    CpAbGuestRange rec{};
    rec.begin = begin;
    rec.end = end;
    rec.bytes.resize(size);
    std::memcpy(rec.bytes.data(), T8::GuestCast<const void*>(begin), size);
    g_cp_ab_guest_bytes += size;
    g_cp_ab_guest_ranges.push_back(std::move(rec));
}

extern "C" void me1_cp_ab_set_capture_a(int enable) {
    std::scoped_lock lk{g_cp_ab_mutex};
    if (enable) {
        g_cp_ab_submits.clear();
        g_cp_ab_guest_ranges.clear();
        g_cp_ab_guest_bytes = 0;
        g_cp_ab_capture_a.store(true, std::memory_order_release);
    } else {
        g_cp_ab_capture_a.store(false, std::memory_order_release);
    }
}

extern "C" void me1_cp_ab_snapshot_regs(void) {
    if (!g_cp_ab_liverpool) return;
    g_cp_ab_snap_regs = g_cp_ab_liverpool->regs;
    g_cp_ab_snap_cb_extent = g_cp_ab_liverpool->last_cb_extent;
    g_cp_ab_snap_db_extent = g_cp_ab_liverpool->last_db_extent;
}

extern "C" void me1_cp_ab_save_post_regs(void) {
    if (!g_cp_ab_liverpool) return;
    g_cp_ab_post_regs = g_cp_ab_liverpool->regs;
    g_cp_ab_post_cb_extent = g_cp_ab_liverpool->last_cb_extent;
    g_cp_ab_post_db_extent = g_cp_ab_liverpool->last_db_extent;
}

extern "C" void me1_cp_ab_restore_post_regs(void) {
    if (!g_cp_ab_liverpool) return;
    g_cp_ab_liverpool->regs = g_cp_ab_post_regs;
    g_cp_ab_liverpool->last_cb_extent = g_cp_ab_post_cb_extent;
    g_cp_ab_liverpool->last_db_extent = g_cp_ab_post_db_extent;
}

extern "C" void me1_cp_ab_replay_a(void) {
    if (!g_cp_ab_liverpool) return;
    struct ReplayGuard {
        bool prev;
        explicit ReplayGuard(bool& flag) : prev(flag) { flag = true; }
        ~ReplayGuard() { g_cp_ab_replay_sync = prev; }
    } guard(g_cp_ab_replay_sync);
    g_cp_ab_liverpool->regs = g_cp_ab_snap_regs;
    g_cp_ab_liverpool->last_cb_extent = g_cp_ab_snap_cb_extent;
    g_cp_ab_liverpool->last_db_extent = g_cp_ab_snap_db_extent;
    for (const auto& batch : g_cp_ab_submits) {
        for (const auto& cmd : batch.cmds) {
            g_cp_ab_liverpool->SubmitGfx(cmd.dcb, cmd.ccb);
        }
        if (auto* rast = g_cp_ab_liverpool->GetRasterizer()) {
            rast->OnSubmit();
            rast->Flush();
        }
    }
}

extern "C" uint64_t me1_cp_ab_hash_submits(void) {
    uint64_t h = 14695981039346656037ULL;
    for (const auto& batch : g_cp_ab_submits) {
        for (const auto& cmd : batch.cmds) {
            for (u32 w : cmd.dcb) {
                h ^= w;
                h *= 1099511628211ULL;
            }
            for (u32 w : cmd.ccb) {
                h ^= w;
                h *= 1099511628211ULL;
            }
        }
    }
    return h;
}
#endif

#define YIELD(name)                                                                                \
    FIBER_EXIT;                                                                                    \
    { auto r0p_saved = T3018::Pause();                                                          \
    co_yield {};                                                                                   \
    T3018::Resume(r0p_saved); }                                                                                   \
    FIBER_ENTER(name);

#define YIELD_CE() YIELD(ccb_task_name)
#define YIELD_GFX() YIELD(dcb_task_name)
#define YIELD_ASC(id) YIELD(acb_task_name[id])

#define RESUME(task, name)                                                                         \
    FIBER_EXIT;                                                                                    \
    { auto r0p_parent = T3018::Pause();                                                         \
    T3018::Enter(r0p_parent.ticket,T2736::Id(task.handle.address()));                                                                        \
    { T8_CP_PROF_SCOPE(Liverpool_ProcessCeStep); task.handle.resume(); }                                                                          \
    T3018::Leave(); T3018::Resume(r0p_parent); }                                                                          \
    FIBER_ENTER(name);

#define RESUME_CE(task) RESUME(task, ccb_task_name)
#define RESUME_GFX(task) RESUME(task, dcb_task_name)
#define RESUME_ASC(task, id) RESUME(task, acb_task_name[id])

std::array<u8, 48_KB> Liverpool::ConstantEngine::constants_heap;

static std::span<const u32> NextPacket(std::span<const u32> span, size_t offset) {
    if (offset > span.size()) {
        LOG_ERROR(
            Lib_GnmDriver,
            ": packet length exceeds remaining submission size. Packet dword count={}, remaining "
            "submission dwords={}",
            offset, span.size());
        // Return empty subspan so check for next packet bails out
        return {};
    }

    return span.subspan(offset);
}

Liverpool::Liverpool() {
    num_counter_pairs = Libraries::Kernel::sceKernelIsNeoMode() ? 16 : 8;
    process_thread = std::jthread{std::bind_front(&Liverpool::Process, this)};
}

Liverpool::~Liverpool() {
    process_thread.request_stop();
    submit_cv.notify_all();
    process_thread.join();
    // Owners outlive Liverpool; destroy suspended graphics, CE and indirect tasks first.
    for(auto& queue : mapped_queues) {
        while(!queue.submits.empty()){queue.submits.front().destroy();queue.submits.pop();}
    }
}

void Liverpool::ProcessCommands() {
    T8_CP_PROF_SCOPE(Liverpool_ProcessCommands);
    if (num_commands.load(std::memory_order_relaxed) == 0) [[likely]] {
        return;
    }
    // Process incoming commands with high priority
    while (num_commands.load(std::memory_order_relaxed) != 0) {
        Common::UniqueFunction<void> callback{};
        {
            std::scoped_lock lk{submit_mutex};
            if (command_queue.empty()) {
                break;
            }
            callback = std::move(command_queue.front());
            command_queue.pop();
            --num_commands;
        }
        callback();
    }
}

void Liverpool::Process(std::stop_token stoken) {
#ifdef ME1_CP_DIFF_BENCH
    g_cp_ab_liverpool = this;
#endif
    Common::SetCurrentThreadName("shadPS4:GpuCommandProcessor");
    gpu_id = std::this_thread::get_id();
    T8::CpProf::BindCpThread();
#ifdef LIFT_PC_SAMPLER
    const CpSamplerRegistration cp_sampler_registration;
#endif

    bool capture_open = false;
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
    {
        std::scoped_lock lk{g_l2_ec_wake_mu};
        g_l2_ec_wake_fn = [this]() { submit_cv.notify_all(); };
    }
    me1_l2_ec_act_set_cp_ready(1);
#endif
    while (!stoken.stop_requested()) {
        {
            std::unique_lock lk{submit_mutex};
#if defined(T8_OCCLUSION_QUERY) && T8_OCCLUSION_QUERY
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
            while (!stoken.stop_requested() && !(num_commands || num_submits || submit_done || me1_l2_ec_act_cp_has_slice())) {
#else
            while (!stoken.stop_requested() && !(num_commands || num_submits || submit_done)) {
#endif
                if (rasterizer && T8::OcclusionQuery::HasPending(rasterizer->GetScheduler())) {
                    lk.unlock();
                    auto& sched = rasterizer->GetScheduler();
                    if (T8::OcclusionQuery::HasPendingInCurrentTick(sched)) {
                        rasterizer->Flush();
                    }
                    T8::OcclusionQuery::PollCompleted(sched);
                    lk.lock();
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
                    if (stoken.stop_requested() || num_commands || num_submits || submit_done || me1_l2_ec_act_cp_has_slice()) {
#else
                    if (stoken.stop_requested() || num_commands || num_submits || submit_done) {
#endif
                        break;
                    }
                    if (T8::OcclusionQuery::HasPending(sched)) {
                        LIFT_PC_WAIT_SCOPE(4);
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
                        submit_cv.wait_for(lk, std::chrono::microseconds(250), [this, &stoken] {
                            return num_commands || num_submits || submit_done ||
                                   stoken.stop_requested() || me1_l2_ec_act_cp_has_slice() != 0;
                        });
#else
                        submit_cv.wait_for(lk, std::chrono::milliseconds(5), [this, &stoken] {
                            return num_commands || num_submits || submit_done ||
                                   stoken.stop_requested();
                        });
#endif
                    }
                } else {
                    LIFT_PC_WAIT_SCOPE(4);
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
                    submit_cv.wait_for(lk, std::chrono::microseconds(250), [this, &stoken] {
                        return num_commands || num_submits || submit_done ||
                               stoken.stop_requested() || me1_l2_ec_act_cp_has_slice() != 0;
                    });
#else
                    Common::CondvarWait(
                        submit_cv, lk, stoken,
                        [this] { return num_commands || num_submits || submit_done; });
#endif
                }
            }
#else
            {
                LIFT_PC_WAIT_SCOPE(4);
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
                submit_cv.wait_for(lk, std::chrono::microseconds(250), [this, &stoken] {
                    return num_commands || num_submits || submit_done ||
                           stoken.stop_requested() || me1_l2_ec_act_cp_has_slice() != 0;
                });
#else
                Common::CondvarWait(submit_cv, lk, stoken,
                                    [this] { return num_commands || num_submits || submit_done; });
#endif
            }
#endif
            if (!stoken.stop_requested()) cp_processing = true;
        }
        if (stoken.stop_requested()) {
            break;
        }

#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
        {
            uint64_t ec_fid = 0;
            const uint32_t* ec_words = nullptr;
            uint32_t ec_dw = 0;
            while (num_submits.load(std::memory_order_acquire) == 0 && !stoken.stop_requested() &&
                   me1_l2_ec_act_cp_pop(&ec_fid, &ec_words, &ec_dw)) {
                const u32 prev_qid = curr_qid;
                curr_qid = GfxQueueId;
                if (!capture_open) { VideoCore::StartCapture(); capture_open = true; }
                auto task = ProcessGraphics(std::span<const u32>{ec_words, ec_dw}, {});
                while (!task.handle.done()) {
                    if (num_commands.load(std::memory_order_relaxed) != 0) [[unlikely]] {
                        ProcessCommands();
                    }
                    CP_RESUME(task.handle);
                }
                curr_qid = prev_qid;
                me1_l2_ec_act_cp_done(ec_fid, ec_dw);
            }
        }
#endif



        curr_qid = -1;

        while ((num_submits || num_commands) && !stoken.stop_requested()) {
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            g_c2_cp_nsub.store(num_submits.load(std::memory_order_relaxed), std::memory_order_relaxed);
            g_c2_cp_ncmd.store(num_commands.load(std::memory_order_relaxed), std::memory_order_relaxed);
            g_c2_cp_req.store(cp_submit_requested, std::memory_order_relaxed);
            g_c2_cp_comp.store(cp_submit_completed, std::memory_order_relaxed);
#endif
            T8::Profile::Scope cp_iter_scope{T8::Profile::cp_wall_ns};
            if (num_commands.load(std::memory_order_relaxed) != 0) [[unlikely]] {
                ProcessCommands();
            }
#if defined(T8_OCCLUSION_QUERY) && T8_OCCLUSION_QUERY
            if (rasterizer) {
                T8::OcclusionQuery::PollCompleted(rasterizer->GetScheduler());
            }
#endif
            if (num_submits.load(std::memory_order_acquire) == 0) {
                continue;
            }

            curr_qid = (curr_qid + 1) % num_mapped_queues.load(std::memory_order_acquire);

            auto& queue = mapped_queues[curr_qid];

            Task::Handle task{};
            {
                std::scoped_lock lock{queue.m_access};
                if (queue.submits.empty()) {
                    continue;
                }
                task = queue.submits.front();
            }
            if (!capture_open) { VideoCore::StartCapture(); capture_open = true; }
            T3018::Leave(); // Close before r0p_ticket mutates the profiling context.
            T3018::Enter(r0p_ticket(T2736::Id(task.address())),T2736::Id(task.address()));
#if ME1_G3_TRACE
            {
                std::scoped_lock lock{g3_tasks_mutex};
                const auto entry = g3_tasks.find(task.address());
                lift_g3_cp_ticket = 0;
                if (entry != g3_tasks.end()) {
                    auto& [ticket, first] = entry->second;
                    lift_g3_cp_ticket = ticket;
                    if (first) G3(CP_BEGIN, ticket, 0, 0, 0, 0);
                    first = false;
                }
            }
#endif
            T2736::Enter(this,task.address(),static_cast<unsigned>(curr_qid));
            {
                T8::CpProf::Scope _t8_cp_step(curr_qid == 0 ? T8::CpProf::ID_Liverpool_ProcessGfxStep : T8::CpProf::ID_Liverpool_ProcessComputeStep);
                CP_RESUME(task);
            }
            T2736::Leave(this,task.address());
            T3018::Leave();

            if (task.done()) {
                const u64 completed_ticket = task.promise().completion_ticket;
#if ME1_G3_TRACE
                if (lift_g3_cp_ticket) {
                    std::scoped_lock lock{g3_tasks_mutex};
                    g3_tasks.erase(task.address());
                }
#endif
                task.destroy(); // Nested CE/indirect consumers precede their FIFO marker.
                if (completed_ticket) {
#ifdef T8_DRAIN_TEST
                    if(const char* delay=std::getenv("T8_CP_TAIL_DELAY_MS")) {
                        const auto ms=std::min<unsigned long>(std::strtoul(delay,nullptr,10),2000);
                        std::fprintf(stderr,"T8_CP_TAIL_BEGIN delay_ms=%lu ticket=%llu\n",ms,(unsigned long long)completed_ticket);
                        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                    }
#endif
                    VideoCore::EndCapture(); capture_open = false;
                    if (rasterizer) {
#ifdef T8_DRAW_PIPE
                        rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonSubmissionEnd);
#ifdef T8_DRAW_PIPE_EOS
                        ClearPendingEosFences();
#endif
#endif
                        {T3157::Scope scope(T3157::OnSubmit,0,257,0,completed_ticket);rasterizer->OnSubmit();} {T3157::Scope scope(T3157::Flush,0,257,0,completed_ticket);rasterizer->Flush();}
                    }
#if ME1_ORBIS_RHI_B1_SHADOW
                    if (g_b1_active_ticket && me1_orbis_b1_cp_end) {
                        const u64 last_gpu_tick = g_b1_last_gpu_use
                            ? g_b1_last_gpu_use
                            : (rasterizer ? rasterizer->GetScheduler().CurrentTick() : 0ULL);
                        me1_orbis_b1_cp_end(g_b1_active_dcb_guest, completed_ticket, last_gpu_tick);
                    }
                    g_b1_active_ticket = 0;
                    g_b1_active_dcb_guest = 0;
                    g_b1_last_gpu_use = 0;
#endif
                }

                std::scoped_lock lock{queue.m_access};
                queue.submits.pop();

                std::scoped_lock lock2{submit_mutex};
#if ME1_G3_TRACE
                if (completed_ticket && lift_g3_cp_ticket) G3(CP_END, completed_ticket, 0, 0, 0, 0);
#endif
                if (completed_ticket) {T2736::Emit(RV_CP_DONE,this,nullptr,nullptr,completed_ticket);cp_submit_completed = completed_ticket;}
                --num_submits;
                submit_cv.notify_all();
            }
#if ME1_G3_TRACE
            lift_g3_cp_ticket = 0;
#endif
        }
        Platform::IrqC::Instance()->Signal(Platform::InterruptId::GpuIdle);
        {
            std::scoped_lock lk{submit_mutex};
            cp_processing = false;
            submit_cv.notify_all();
        }
    }
    {
        std::scoped_lock lk{submit_mutex};
        cp_processing = false;
        cp_stopped = true;
        submit_cv.notify_all();
    }
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
    me1_l2_ec_act_set_cp_ready(0);
    {
        std::scoped_lock lk{g_l2_ec_wake_mu};
        g_l2_ec_wake_fn = nullptr;
    }
#endif
}

#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
void Liverpool::NotePendingFence(VAddr addr, u64 pkt) {
    if (pkt == 0) {
        return;
    }
    if (pkt > last_eos_pkt) {
        last_eos_pkt = pkt;
    }
    if (!rasterizer || pending_eos_overflow) {
        return;
    }
    u32 write_idx = 0;
    bool found = false;
    for (u32 i = 0; i < pending_eos_count; ++i) {
        const auto& e = pending_eos_fences[i];
        if (rasterizer->ReachedPipePacket(e.pkt)) {
            continue;
        }
        if (e.addr == addr) {
            pending_eos_fences[write_idx++] = {addr, pkt};
            found = true;
        } else {
            pending_eos_fences[write_idx++] = e;
        }
    }
    pending_eos_count = write_idx;
    if (!found) {
        if (pending_eos_count < pending_eos_fences.size()) {
            pending_eos_fences[pending_eos_count++] = {addr, pkt};
        } else {
            pending_eos_overflow = true;
        }
    }
}

void Liverpool::WaitPendingFenceFor(VAddr addr, u32 opcode) {
    if (!rasterizer || (!pending_eos_overflow && pending_eos_count == 0)) {
        return;
    }
    if (pending_eos_overflow) {
#if OVERLAP_TRACE
        const OverlapCpWait overlap_wait{OverlapCpWait::Clock::now(), false, true};
#endif
        rasterizer->WaitForPipePacket(last_eos_pkt, opcode);
        ClearPendingEosFences();
        return;
    }
    for (u32 i = 0; i < pending_eos_count; ++i) {
        const auto& e = pending_eos_fences[i];
        if (e.addr == addr) {
            if (!rasterizer->ReachedPipePacket(e.pkt)) {
#if OVERLAP_TRACE
                const OverlapCpWait overlap_wait{OverlapCpWait::Clock::now(), false, true};
#endif
                rasterizer->WaitForPipePacket(e.pkt, opcode);
            }
            pending_eos_fences[i] = pending_eos_fences[--pending_eos_count];
            return;
        }
    }
}
#endif

Liverpool::Task Liverpool::ProcessCeUpdate(std::span<const u32> ccb) {
    FIBER_ENTER(ccb_task_name);
    T2736::Emit(RV_STREAM,this,nullptr,&ccb,0,ccb.data(),ccb.size(),0,1);

    while (!ccb.empty()) {
        if (num_commands.load(std::memory_order_relaxed) != 0) [[unlikely]] {
            ProcessCommands();
        }

        T2736::Packet(this,&ccb,ccb.data(),ccb.size(),1);
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
        T3018::Packet r0p_packet(1,*ccb.data());
#endif
        const auto* header = reinterpret_cast<const PM4Header*>(ccb.data());
        const u32 type = header->type;
        if (type != 3) {
            // No other types of packets were spotted so far
            UNREACHABLE_MSG("Invalid PM4 type {}", type);
        }

        const PM4ItOpcode opcode = header->type3.opcode;
        const auto* it_body = reinterpret_cast<const u32*>(header) + 1;
        switch (opcode) {
        case PM4ItOpcode::Nop: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
            const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
            if (nop->header.count.Value() >= 2 && nop->data_block[0] == 0x55453342u) {
                const uint32_t packed = nop->data_block[2];
                const uint32_t slot_idx =
                    (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                me1_ue3_bp_shadow_on_token(nop->data_block[1], (packed >> 16) & 0xFFFFu,
                                           packed & 0xFFFFu, slot_idx);
            }
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
            const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
            if (nop->header.count.Value() >= 2 && nop->data_block[0] == 0x55453342u) {
                const uint32_t w1 = nop->data_block[1];
                const uint32_t packed = nop->data_block[2];
                const uint32_t slot_idx =
                    (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                me1_ue3_bp_active_on_token((w1 >> 28) & 0xFu, w1 & 0x0FFFFFFFu,
                                           (packed >> 16) & 0xFFFFu, packed & 0xFFFFu, slot_idx,
                                           0ULL);
            }
#endif
            // const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
            break;
        }
        case PM4ItOpcode::WriteConstRam: {
            const auto* write_const = reinterpret_cast<const PM4WriteConstRam*>(header);
            auto* destination=cblock.constants_heap.data()+write_const->Offset();
            const auto bytes=write_const->Size();
            memcpy(destination,&write_const->data,bytes);
            T2736::Emit(RV_CPU_WRITE,this,nullptr,&ccb,0,destination,bytes,0,1,1,destination,bytes);
            break;
        }
        case PM4ItOpcode::DumpConstRam: {
#ifdef T8_DRAW_PIPE
            if (rasterizer) {
                rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonConstRam);
            }
#endif
            const auto* dump_const = reinterpret_cast<const PM4DumpConstRam*>(header);
            auto* destination=dump_const->Address<void*>();
            const auto* source=cblock.constants_heap.data()+dump_const->Offset();
            const auto bytes=dump_const->Size();
            memcpy(destination,source,bytes);
            T2736::Emit(RV_CPU_WRITE,this,nullptr,&ccb,0,destination,bytes,0,1,2,destination,bytes);
            break;
        }
        case PM4ItOpcode::IncrementCeCounter: {
            ++cblock.ce_count;
            break;
        }
        case PM4ItOpcode::WaitOnDeCounterDiff: {
            const auto diff = it_body[0];
            while ((cblock.de_count - cblock.ce_count) >= diff) {
                YIELD_CE();
            }
            break;
        }
        case PM4ItOpcode::IndirectBufferConst: {
            const auto* indirect_buffer = reinterpret_cast<const PM4CmdIndirectBuffer*>(header);
#ifdef ME1_CP_DIFF_BENCH
            if (g_cp_ab_capture_a.load(std::memory_order_relaxed)) {
                me1_cp_ab_record_guest_range(
                    reinterpret_cast<uint64_t>(indirect_buffer->Address<const u32>()),
                    uint64_t(indirect_buffer->ib_size) * sizeof(u32));
            }
#endif
#if ME1_FASE0_DIAG
            Fase0Count(2, indirect_buffer->ib_size);
#endif
            T2736::Emit(RV_EDGE,this,nullptr,&ccb,0,indirect_buffer->Address<const u32>(),indirect_buffer->ib_size,(uint64_t(reinterpret_cast<const u32*>(header)[1])|(uint64_t(reinterpret_cast<const u32*>(header)[2]&0xffff)<<32)),1);
            auto task =
                ProcessCeUpdate({indirect_buffer->Address<const u32>(), indirect_buffer->ib_size});
            RESUME_CE(task);

            while (!task.handle.done()) {
                YIELD_CE();
                RESUME_CE(task);
            }
            break;
        }
        default:
            const u32 count = header->type3.NumWords();
            UNREACHABLE_MSG("Unknown PM4 type 3 opcode {:#x} with count {}",
                            static_cast<u32>(opcode), count);
        }
        ccb = NextPacket(ccb, header->type3.NumWords() + 1);
    }

    FIBER_EXIT;
}

#if defined(ME1_F1_SH_GEN) || defined(ME1_F1_SH_GEN_VERIFY)
namespace {
constexpr bool IsGraphicsShaderUserDataOnly(u32 reg_offset, u32 num_words) noexcept {
    if (num_words == 0) {
        return false;
    }
    const u32 end = reg_offset + num_words;
    if (end < reg_offset) {
        return false;
    }
    constexpr u32 kUdOffsetInProgram = offsetof(AmdGpu::ShaderProgram, user_data) / sizeof(u32);
    constexpr u32 kUdWords = AmdGpu::NUM_USER_DATA;
    constexpr std::array<u32, 6> kStageBases = {
        static_cast<u32>(offsetof(AmdGpu::Regs, ps_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
        static_cast<u32>(offsetof(AmdGpu::Regs, vs_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
        static_cast<u32>(offsetof(AmdGpu::Regs, gs_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
        static_cast<u32>(offsetof(AmdGpu::Regs, es_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
        static_cast<u32>(offsetof(AmdGpu::Regs, hs_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
        static_cast<u32>(offsetof(AmdGpu::Regs, ls_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
    };
    static_assert(kUdOffsetInProgram == 4);
    static_assert(kUdWords == 16);
    static_assert(kStageBases[0] == 8 && kStageBases[1] == 72 && kStageBases[2] == 136 &&
                  kStageBases[3] == 200 && kStageBases[4] == 264 && kStageBases[5] == 328);
    for (const u32 base : kStageBases) {
        const u32 ud_start = base + kUdOffsetInProgram;
        const u32 ud_end = ud_start + kUdWords;
        if (reg_offset >= ud_start && end <= ud_end) {
            return true;
        }
    }
    return false;
}
} // namespace
#endif

#ifdef ME1_F1_DYN_DIRTY
namespace {
constexpr u32 kDynDirtyViewportScissor = 1u << 0;
constexpr u32 kDynDirtyDepthStencil = 1u << 1;
constexpr u32 kDynDirtyBlend = 1u << 2;
constexpr u32 kDynDirtyRasterizer = 1u << 3;
constexpr u32 kDynDirtyOther = 1u << 4;
constexpr u32 kDynDirtyAll = 0x1Fu;

constexpr u32 kCtxDynTableBase = AmdGpu::Regs::ContextRegWordOffset;
constexpr u32 kCtxDynTableSize = 1024u;

constexpr std::array<u8, kCtxDynTableSize> kCtxDynGroupMask = []() {
    std::array<u8, kCtxDynTableSize> table{};
    const auto mark = [&](u32 byte_offset, u32 byte_size, u8 group_bits) {
        const u32 word_begin = byte_offset / sizeof(u32);
        const u32 word_count = (byte_size + sizeof(u32) - 1) / sizeof(u32);
        for (u32 i = 0; i < word_count; ++i) {
            const u32 addr = word_begin + i;
            if (addr >= kCtxDynTableBase && addr < kCtxDynTableBase + kCtxDynTableSize) {
                table[addr - kCtxDynTableBase] |= group_bits;
            }
        }
    };
    using R = AmdGpu::Regs;
    mark(offsetof(R, screen_scissor), sizeof(R::screen_scissor), kDynDirtyViewportScissor);
    mark(offsetof(R, window_offset), sizeof(R::window_offset), kDynDirtyViewportScissor);
    mark(offsetof(R, window_scissor), sizeof(R::window_scissor), kDynDirtyViewportScissor);
    mark(offsetof(R, generic_scissor), sizeof(R::generic_scissor), kDynDirtyViewportScissor);
    mark(offsetof(R, viewport_scissors), sizeof(R::viewport_scissors), kDynDirtyViewportScissor);
    mark(offsetof(R, viewport_depths), sizeof(R::viewport_depths), kDynDirtyViewportScissor);
    mark(offsetof(R, viewports), sizeof(R::viewports), kDynDirtyViewportScissor);
    mark(offsetof(R, clipper_control), sizeof(R::clipper_control),
         kDynDirtyViewportScissor | kDynDirtyOther);
    mark(offsetof(R, polygon_control), sizeof(R::polygon_control),
         kDynDirtyViewportScissor | kDynDirtyDepthStencil | kDynDirtyOther);
    mark(offsetof(R, viewport_control), sizeof(R::viewport_control), kDynDirtyViewportScissor);
    mark(offsetof(R, mode_control), sizeof(R::mode_control), kDynDirtyViewportScissor);
    mark(offsetof(R, depth_render_control), sizeof(R::depth_render_control), kDynDirtyDepthStencil);
    mark(offsetof(R, depth_bounds_min), sizeof(R::depth_bounds_min), kDynDirtyDepthStencil);
    mark(offsetof(R, depth_bounds_max), sizeof(R::depth_bounds_max), kDynDirtyDepthStencil);
    mark(offsetof(R, depth_buffer), sizeof(R::depth_buffer), kDynDirtyDepthStencil);
    mark(offsetof(R, stencil_control), sizeof(R::stencil_control), kDynDirtyDepthStencil);
    mark(offsetof(R, stencil_ref_front), sizeof(R::stencil_ref_front), kDynDirtyDepthStencil);
    mark(offsetof(R, stencil_ref_back), sizeof(R::stencil_ref_back), kDynDirtyDepthStencil);
    mark(offsetof(R, depth_control), sizeof(R::depth_control), kDynDirtyDepthStencil);
    mark(offsetof(R, poly_offset), sizeof(R::poly_offset), kDynDirtyDepthStencil);
    mark(offsetof(R, blend_constants), sizeof(R::blend_constants), kDynDirtyBlend);
    mark(offsetof(R, line_control), sizeof(R::line_control), kDynDirtyRasterizer);
    mark(offsetof(R, primitive_restart_index), sizeof(R::primitive_restart_index), kDynDirtyOther);
    mark(offsetof(R, enable_primitive_restart), sizeof(R::enable_primitive_restart),
         kDynDirtyOther);
    return table;
}();

std::atomic<u32> g_f1_dyn_dirty{kDynDirtyAll};

void MarkDynDirtyContextRange(u32 reg_addr, u32 num_words) noexcept {
    if (num_words == 0) {
        return;
    }
    if (reg_addr < kCtxDynTableBase ||
        reg_addr + num_words > kCtxDynTableBase + kCtxDynTableSize) {
        g_f1_dyn_dirty.store(kDynDirtyAll, std::memory_order_relaxed);
        return;
    }
    u32 mask = 0;
    const u32 base = reg_addr - kCtxDynTableBase;
    for (u32 i = 0; i < num_words; ++i) {
        mask |= kCtxDynGroupMask[base + i];
    }
    if (mask != 0) {
        g_f1_dyn_dirty.fetch_or(mask, std::memory_order_relaxed);
    }
}

void MarkDynDirtyUconfigRange(u32 reg_addr, u32 num_words) noexcept {
    if (num_words == 0) {
        return;
    }
    constexpr u32 kPrimTypeAddr = offsetof(AmdGpu::Regs, primitive_type) / sizeof(u32);
    if (reg_addr <= kPrimTypeAddr && reg_addr + num_words > kPrimTypeAddr) {
        g_f1_dyn_dirty.fetch_or(kDynDirtyViewportScissor | kDynDirtyOther,
                                std::memory_order_relaxed);
    }
}
} // namespace

extern "C" {
u32 Me1F1DynDirtyGet() noexcept {
    return g_f1_dyn_dirty.load(std::memory_order_relaxed);
}
void Me1F1DynDirtyClear(u32 mask) noexcept {
    g_f1_dyn_dirty.fetch_and(~mask, std::memory_order_relaxed);
}
void Me1F1DynDirtyMarkAll() noexcept {
    g_f1_dyn_dirty.store(kDynDirtyAll, std::memory_order_relaxed);
}
}
#endif

Liverpool::Task Liverpool::ProcessGraphics(std::span<const u32> dcb, std::span<const u32> ccb) {
    FIBER_ENTER(dcb_task_name);
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    const uint64_t ue3_bp_dcb_base = reinterpret_cast<uintptr_t>(dcb.data());
#endif
    T2736::Emit(RV_STREAM,this,nullptr,&dcb,0,dcb.data(),dcb.size(),0,0);
#if ME1_FASE0_DIAG
    Fase0Count(fase0_nested_gfx ? 2 : 0, dcb.size());
    Fase0Count(1, ccb.size());
#endif

    cblock.Reset();
#ifdef ME1_F1_DYN_DIRTY
    Me1F1DynDirtyMarkAll();
#endif

    // TODO: potentially, ASCs also can depend on CE and in this case the
    // CE task should be moved into more global scope
    Task ce_task{};

    if (!ccb.empty()) {
        // In case of CCB provided kick off CE asap to have the constant heap ready to use
        ce_task = ProcessCeUpdate(ccb);
        RESUME_GFX(ce_task);
    }
    const bool host_markers_enabled = rasterizer && EmulatorSettings.IsVkHostMarkersEnabled();
    const bool guest_markers_enabled = rasterizer && EmulatorSettings.IsVkGuestMarkersEnabled();

    const auto base_addr = reinterpret_cast<uintptr_t>(dcb.data());
#if ME1_ORBIS_RHI_B1_SHADOW
    {
        B1DcbInfo info{};
        bool found = false;
        {
            std::scoped_lock lk{g_b1_map_mutex};
            if (auto it = g_b1_dcb_map.find(dcb.data()); it != g_b1_dcb_map.end()) {
                info = it->second;
                g_b1_dcb_map.erase(it);
                found = true;
            }
        }
        if (found) {
            g_b1_active_dcb_guest = info.dcb_guest;
            g_b1_active_ticket = info.ticket;
            g_b1_ib_depth = 0;
            g_b1_pred_active = 0;
            g_b1_query_state = 0;
            g_b1_last_gpu_use = 0;
            u64 completed_gpu_tick = 0;
            if (rasterizer) {
                if (auto* sem = rasterizer->GetScheduler().GetMasterSemaphore()) {
                    sem->Refresh();
                    completed_gpu_tick = sem->KnownGpuTick();
                }
            }
            if (me1_orbis_b1_cp_begin) {
                me1_orbis_b1_cp_begin(g_b1_active_dcb_guest, g_b1_active_ticket, completed_gpu_tick);
            }
        }
    }
    uintptr_t b1_cond_exec_end = 0;
#endif
    while (!dcb.empty()) {
        if (num_commands.load(std::memory_order_relaxed) != 0) [[unlikely]] {
            ProcessCommands();
        }

        T2736::Packet(this,&dcb,dcb.data(),dcb.size(),0);
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
        T3018::Packet r0p_packet(0,*dcb.data());
#endif
        const auto* header = reinterpret_cast<const PM4Header*>(dcb.data());
        const u32 type = header->type;

        switch (type) {
        default:
            UNREACHABLE_MSG("Wrong PM4 type {}", type);
            break;
        case 0:
            UNREACHABLE_MSG("Unimplemented PM4 type 0, base reg: {}, size: {}",
                            header->type0.base.Value(), header->type0.NumWords());
            break;
        case 2:
            // Type-2 packet are used for padding purposes
            dcb = NextPacket(dcb, 1);
            continue;
        case 3:
            const u32 count = header->type3.NumWords();
            const PM4ItOpcode opcode = header->type3.opcode;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            g_c2_cp_last_op.store(static_cast<uint32_t>(opcode), std::memory_order_relaxed);
#endif
            switch (opcode) {
            case PM4ItOpcode::Nop: {
                const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
                if (nop->header.count.Value() == 0) {
                    break;
                }

                switch (nop->data_block[0]) {
                case PM4CmdNop::PayloadType::PatchedFlip: {
                    // There is no evidence that GPU CP drives flip events by parsing
                    // special NOP packets. For convenience lets assume that it does.
                    Platform::IrqC::Instance()->Signal(Platform::InterruptId::GfxFlip);
                    break;
                }
                case PM4CmdNop::PayloadType::DebugMarkerPush: {
                    if (guest_markers_enabled) {
                        const auto marker_sz = nop->header.count.Value() * 2;
                        const std::string_view label{
                            reinterpret_cast<const char*>(&nop->data_block[1]), marker_sz};
                        rasterizer->ScopeMarkerBegin(label, true);
                    }
                    break;
                }
                case PM4CmdNop::PayloadType::DebugColorMarkerPush: {
                    if (guest_markers_enabled) {
                        const auto marker_sz = nop->header.count.Value() * 2;
                        const std::string_view label{
                            reinterpret_cast<const char*>(&nop->data_block[1]), marker_sz};
                        const u32 color = *reinterpret_cast<const u32*>(
                            reinterpret_cast<const u8*>(&nop->data_block[1]) + marker_sz);
                        rasterizer->ScopedMarkerInsertColor(label, color, true);
                    }
                    break;
                }
                case PM4CmdNop::PayloadType::DebugMarkerPop: {
                    if (guest_markers_enabled) {
                        rasterizer->ScopeMarkerEnd(true);
                    }
                    break;
                }
                default:
#if ME1_NATIVE_PASS_DCB_TOKEN && NATIVE_PASS_CORE_ENABLED
                    if (nop->header.count.Value() >= 2 &&
                        nop->data_block[0] == 0x4E504153u) {
                        me1_native_pass_on_dcb_token(rasterizer, nop->data_block[1],
                                                     nop->data_block[2]);
                    }
#endif
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                    if (nop->header.count.Value() >= 2 &&
                        nop->data_block[0] == 0x55453342u) {
                        const uint32_t packed = nop->data_block[2];
                        const uint32_t slot_idx =
                            (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                        me1_ue3_bp_shadow_on_token(nop->data_block[1], (packed >> 16) & 0xFFFFu,
                                                   packed & 0xFFFFu, slot_idx);
                    }
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                    if (nop->header.count.Value() >= 2 &&
                        nop->data_block[0] == 0x55453342u) {
                        const uint32_t w1 = nop->data_block[1];
                        const uint32_t packed = nop->data_block[2];
                        const uint32_t slot_idx =
                            (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                        me1_ue3_bp_active_on_token((w1 >> 28) & 0xFu, w1 & 0x0FFFFFFFu,
                                                   (packed >> 16) & 0xFFFFu, packed & 0xFFFFu,
                                                   slot_idx, ue3_bp_dcb_base);
                    }
#endif
#if defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS
                    if (nop->header.count.Value() >= 2 &&
                        nop->data_block[0] == 0x55453344u) {
                        me1_ue3_native_depth_on_dcb_token(rasterizer, nop->data_block[1],
                                                          nop->data_block[2]);
                    }
#endif
                    if (nop->header.count.Value() >= 2 &&
                        nop->data_block[0] == 0x5545334Fu &&
                        me1_ue3_native_occl_on_dcb_token) {
                        me1_ue3_native_occl_on_dcb_token(rasterizer, nop->data_block[1],
                                                         nop->data_block[2]);
                    }
                    break;
                }
                break;
            }
            case PM4ItOpcode::ContextControl: {
                break;
            }
            case PM4ItOpcode::ClearState: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
                OnPm4ClearState();
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
#ifdef ME1_ORBIS_RHI_P1B_STAGES_MEMO
                orbis_rhi_p1b_stg_bump_epoch();
#endif
                pipe_dirty.Clear();
                pipe_dirty.reset = true;
#ifdef ME1_F1_DYN_DIRTY
                Me1F1DynDirtyMarkAll();
#endif
                break;
            }
            case PM4ItOpcode::SetConfigReg: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
                const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
                const auto reg_addr = Regs::ConfigRegWordOffset + set_data->reg_offset;
                const auto* payload = reinterpret_cast<const u32*>(header + 2);
                std::memcpy(&regs.reg_array[reg_addr], payload, (count - 1) * sizeof(u32));
#ifdef T8_DRAW_PIPE
                pipe_dirty.Mark(reg_addr, count - 1);
#endif
                break;
            }
            case PM4ItOpcode::SetContextReg: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
                const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
                const auto reg_addr = Regs::ContextRegWordOffset + set_data->reg_offset;
                const auto* payload = reinterpret_cast<const u32*>(header + 2);

#ifdef LIFT_PC_SAMPLER
                if (Regs::ContextRegAffectsGraphicsPipeline(reg_addr, count - 1)) {
                    ctx_writes.fetch_add(1, std::memory_order_relaxed);
                    if (std::memcmp(&regs.reg_array[reg_addr], payload, (count - 1) * sizeof(u32)) == 0) {
                        ctx_same_bytes.fetch_add(1, std::memory_order_relaxed);
                    }
                }
#endif
#ifdef ME1_F1_SH_GEN
                if (std::memcmp(&regs.reg_array[reg_addr], payload, (count - 1) * sizeof(u32)) != 0) {
#endif
#ifdef ME1_F1_DYN_DIRTY
                if (std::memcmp(&regs.reg_array[reg_addr], payload, (count - 1) * sizeof(u32)) != 0) {
                    MarkDynDirtyContextRange(reg_addr, count - 1);
                }
#endif
                std::memcpy(&regs.reg_array[reg_addr], payload, (count - 1) * sizeof(u32));
                OnPm4SetContextReg(set_data->reg_offset, count - 1);
                pipe_dirty.Mark(reg_addr, count - 1);
#ifdef ME1_F1_SH_GEN
                }
#endif

                // In the case of HW, render target memory has alignment as color block operates on
                // tiles. There is no information of actual resource extents stored in CB context
                // regs, so any deduction of it from slices/pitch will lead to a larger surface
                // created. The same applies to the depth targets. Fortunately, the guest always
                // sends a trailing NOP packet right after the context regs setup, so we can use the
                // heuristic below and extract the hint to determine actual resource dims.

                switch (reg_addr) {
                case ContextRegs::CbColor0Base:
                case ContextRegs::CbColor1Base:
                case ContextRegs::CbColor2Base:
                case ContextRegs::CbColor3Base:
                case ContextRegs::CbColor4Base:
                case ContextRegs::CbColor5Base:
                case ContextRegs::CbColor6Base:
                case ContextRegs::CbColor7Base: {
                    const auto col_buf_id = (reg_addr - ContextRegs::CbColor0Base) /
                                            (ContextRegs::CbColor1Base - ContextRegs::CbColor0Base);
                    ASSERT(col_buf_id < NUM_COLOR_BUFFERS);

                    const auto nop_offset = header->type3.count;
                    if (nop_offset == 0x0e || nop_offset == 0x0d || nop_offset == 0x0b) {
                        ASSERT_MSG(payload[nop_offset] == 0xc0001000,
                                   "NOP hint is missing in CB setup sequence");
                        last_cb_extent[col_buf_id].raw = payload[nop_offset + 1];
                    } else {
                        last_cb_extent[col_buf_id].raw = 0;
                    }
                    break;
                }
                case ContextRegs::CbColor0Cmask:
                case ContextRegs::CbColor1Cmask:
                case ContextRegs::CbColor2Cmask:
                case ContextRegs::CbColor3Cmask:
                case ContextRegs::CbColor4Cmask:
                case ContextRegs::CbColor5Cmask:
                case ContextRegs::CbColor6Cmask:
                case ContextRegs::CbColor7Cmask: {
                    const auto col_buf_id =
                        (reg_addr - ContextRegs::CbColor0Cmask) /
                        (ContextRegs::CbColor1Cmask - ContextRegs::CbColor0Cmask);
                    ASSERT(col_buf_id < NUM_COLOR_BUFFERS);

                    const auto nop_offset = header->type3.count;
                    if (nop_offset == 0x04) {
                        ASSERT_MSG(payload[nop_offset] == 0xc0001000,
                                   "NOP hint is missing in CB setup sequence");
                        last_cb_extent[col_buf_id].raw = payload[nop_offset + 1];
                    }
                    break;
                }
                case ContextRegs::DbZInfo: {
                    if (header->type3.count == 8) {
                        ASSERT_MSG(payload[20] == 0xc0001000,
                                   "NOP hint is missing in DB setup sequence");
                        last_db_extent.raw = payload[21];
                    } else {
                        last_db_extent.raw = 0;
                    }
                    break;
                }
                default:
                    break;
                }
                break;
            }
            case PM4ItOpcode::SetShReg: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
                const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
                const auto set_size = (count - 1) * sizeof(u32);

                if (set_data->reg_offset >= 0x200 &&
                    set_data->reg_offset <= (0x200 + sizeof(ComputeProgram) / 4)) {
                    ASSERT(set_size <= sizeof(ComputeProgram));
                    auto* addr = reinterpret_cast<u32*>(&mapped_queues[GfxQueueId].cs_state) +
                                 (set_data->reg_offset - 0x200);
                    std::memcpy(addr, header + 2, set_size);
                } else {
#ifdef LIFT_PC_SAMPLER
                    if (set_size != 0) {
                        sh_writes.fetch_add(1, std::memory_order_relaxed);
                        if (std::memcmp(&regs.reg_array[Regs::ShRegWordOffset + set_data->reg_offset],
                                        header + 2, set_size) == 0) {
                            sh_same_bytes.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
#endif
#ifdef ME1_F1_SH_GEN
                    if (std::memcmp(&regs.reg_array[Regs::ShRegWordOffset + set_data->reg_offset],
                                    header + 2, set_size) == 0) {
                        break;
                    }
#endif
                    std::memcpy(&regs.reg_array[Regs::ShRegWordOffset + set_data->reg_offset],
                                header + 2, set_size);
#ifdef ME1_F1_SH_GEN
                    if (!IsGraphicsShaderUserDataOnly(set_data->reg_offset, count - 1)) {
                        OnPm4SetShReg(set_data->reg_offset, count - 1);
                    }
#else
#ifdef ME1_F1_SH_GEN_VERIFY
                    if (IsGraphicsShaderUserDataOnly(set_data->reg_offset, count - 1)) {
                        g_f1_sh_gen_verify_skipped_bumps.fetch_add(1, std::memory_order_relaxed);
                    }
#endif
                    OnPm4SetShReg(set_data->reg_offset, count - 1);
#endif
                    pipe_dirty.Mark(Regs::ShRegWordOffset + set_data->reg_offset, count - 1);
                }
                break;
            }
            case PM4ItOpcode::SetUconfigReg: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
                const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
#ifdef ME1_F1_DYN_DIRTY
                {
                    const u32 ureg_addr = Regs::UconfigRegWordOffset + set_data->reg_offset;
                    if (std::memcmp(&regs.reg_array[ureg_addr], header + 2,
                                    (count - 1) * sizeof(u32)) != 0) {
                        MarkDynDirtyUconfigRange(ureg_addr, count - 1);
                    }
                }
#endif
                std::memcpy(&regs.reg_array[Regs::UconfigRegWordOffset + set_data->reg_offset],
                            header + 2, (count - 1) * sizeof(u32));
                OnPm4SetUconfigReg(set_data->reg_offset, count - 1);
                pipe_dirty.Mark(Regs::UconfigRegWordOffset + set_data->reg_offset, count - 1);
                break;
            }
            case PM4ItOpcode::SetPredication: {
#if ME1_ORBIS_RHI_B1_SHADOW
                g_b1_pred_active = 1;
#endif
                LOG_WARNING(Render, "Unimplemented IT_SET_PREDICATION");
                break;
            }
            case PM4ItOpcode::IndexType: {
                const auto* index_type = reinterpret_cast<const PM4CmdDrawIndexType*>(header);
                regs.index_buffer_type.raw = index_type->raw;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.index_buffer_type);
#endif
                break;
            }
            case PM4ItOpcode::DrawIndex2: {
                const auto* draw_index = reinterpret_cast<const PM4CmdDrawIndex2*>(header);
                regs.max_index_size = draw_index->max_size;
                regs.index_base_address.base_addr_lo = draw_index->index_base_lo;
                regs.index_base_address.base_addr_hi = draw_index->index_base_hi;
                regs.num_indices = draw_index->index_count;
                regs.draw_initiator = draw_index->draw_initiator;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.max_index_size);
                pipe_dirty.MarkField(regs, regs.index_base_address);
                pipe_dirty.MarkField(regs, regs.num_indices);
                pipe_dirty.MarkField(regs, regs.draw_initiator);
#endif
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
#if ME1_ORBIS_RHI_B1_SHADOW
                    if (g_b1_active_ticket && me1_orbis_b1_cp_pm4_draw) {
                        const u32 packet_dw = static_cast<u32>((reinterpret_cast<uintptr_t>(header) - base_addr) >> 2);
                        const u32 pred = (g_b1_pred_active || (b1_cond_exec_end && reinterpret_cast<uintptr_t>(header) < b1_cond_exec_end)) ? 1u : 0u;
                        me1_orbis_b1_cp_pm4_draw(packet_dw, g_b1_ib_depth, pred, g_b1_query_state);
                    }
#endif
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(fmt::format("gfx:{}:DrawIndex2", cmd_address));
                        rasterizer->Draw(true);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->Draw(true);
                    }
#if ME1_ORBIS_RHI_B1_SHADOW
                    if (g_b1_active_ticket) {
                        g_b1_last_gpu_use = std::max(g_b1_last_gpu_use, rasterizer->GetScheduler().CurrentTick());
                    }
#endif
                }
                break;
            }
            case PM4ItOpcode::DrawIndexOffset2: {
                const auto* draw_index_off =
                    reinterpret_cast<const PM4CmdDrawIndexOffset2*>(header);
                regs.max_index_size = draw_index_off->max_size;
                regs.num_indices = draw_index_off->index_count;
                regs.draw_initiator = draw_index_off->draw_initiator;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.max_index_size);
                pipe_dirty.MarkField(regs, regs.num_indices);
                pipe_dirty.MarkField(regs, regs.draw_initiator);
#endif
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndexOffset2", cmd_address));
                        rasterizer->Draw(true, draw_index_off->index_offset);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->Draw(true, draw_index_off->index_offset);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndexAuto: {
                const auto* draw_index = reinterpret_cast<const PM4CmdDrawIndexAuto*>(header);
                regs.num_indices = draw_index->index_count;
                regs.draw_initiator = draw_index->draw_initiator;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.num_indices);
                pipe_dirty.MarkField(regs, regs.draw_initiator);
#endif
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndexAuto", cmd_address));
                        rasterizer->Draw(false);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->Draw(false);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndirect: {
                const auto* draw_indirect = reinterpret_cast<const PM4CmdDrawIndirect*>(header);
                const auto offset = draw_indirect->data_offset;
                const auto stride = sizeof(DrawIndirectArgs);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndirect", cmd_address));
                        rasterizer->DrawIndirect(false, indirect_args_addr, offset, stride, 1, 0);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DrawIndirect(false, indirect_args_addr, offset, stride, 1, 0);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndirectMulti: {
                const auto* draw_indirect =
                    reinterpret_cast<const PM4CmdDrawIndirectMulti*>(header);
                const auto offset = draw_indirect->data_offset;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndirectMulti", cmd_address));
                        rasterizer->DrawIndirect(false, indirect_args_addr, offset,
                                                 draw_indirect->stride, draw_indirect->count, 0);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DrawIndirect(false, indirect_args_addr, offset,
                                                 draw_indirect->stride, draw_indirect->count, 0);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndexIndirect: {
                const auto* draw_index_indirect =
                    reinterpret_cast<const PM4CmdDrawIndexIndirect*>(header);
                const auto offset = draw_index_indirect->data_offset;
                const auto stride = sizeof(DrawIndexedIndirectArgs);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndexIndirect", cmd_address));
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset, stride, 1, 0);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset, stride, 1, 0);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndexIndirectMulti: {
                const auto* draw_index_indirect =
                    reinterpret_cast<const PM4CmdDrawIndexIndirectMulti*>(header);
                const auto offset = draw_index_indirect->data_offset;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndexIndirectMulti", cmd_address));
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset,
                                                 draw_index_indirect->stride,
                                                 draw_index_indirect->count, 0);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset,
                                                 draw_index_indirect->stride,
                                                 draw_index_indirect->count, 0);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndexIndirectCountMulti: {
                const auto* draw_index_indirect =
                    reinterpret_cast<const PM4CmdDrawIndexIndirectCountMulti*>(header);
                const auto offset = draw_index_indirect->data_offset;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndexIndirectCountMulti", cmd_address));
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset,
                                                 draw_index_indirect->stride,
                                                 draw_index_indirect->count,
                                                 draw_index_indirect->count_indirect_enable.Value()
                                                     ? draw_index_indirect->count_addr
                                                     : 0);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset,
                                                 draw_index_indirect->stride,
                                                 draw_index_indirect->count,
                                                 draw_index_indirect->count_indirect_enable.Value()
                                                     ? draw_index_indirect->count_addr
                                                     : 0);
                    }
                }
                break;
            }
            case PM4ItOpcode::DispatchDirect: {
                const auto* dispatch_direct = reinterpret_cast<const PM4CmdDispatchDirect*>(header);
                auto& cs_program = GetCsRegs();
                cs_program.dim_x = dispatch_direct->dim_x;
                cs_program.dim_y = dispatch_direct->dim_y;
                cs_program.dim_z = dispatch_direct->dim_z;
                cs_program.dispatch_initiator = dispatch_direct->dispatch_initiator;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                                   cs_program);
                }
                if (rasterizer && (cs_program.dispatch_initiator & 1)) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DispatchDirect", cmd_address));
                        rasterizer->DispatchDirect();
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DispatchDirect();
                    }
                }
                break;
            }
            case PM4ItOpcode::DispatchIndirect: {
                const auto* dispatch_indirect =
                    reinterpret_cast<const PM4CmdDispatchIndirect*>(header);
                auto& cs_program = GetCsRegs();
                const auto offset = dispatch_indirect->data_offset;
                const auto size = sizeof(PM4CmdDispatchIndirect::GroupDimensions);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                                   cs_program);
                }
                if (rasterizer && (cs_program.dispatch_initiator & 1)) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DispatchIndirect", cmd_address));
                        rasterizer->DispatchIndirect(indirect_args_addr, offset, size);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DispatchIndirect(indirect_args_addr, offset, size);
                    }
                }
                break;
            }
            case PM4ItOpcode::NumInstances: {
                const auto* num_instances = reinterpret_cast<const PM4CmdDrawNumInstances*>(header);
                regs.num_instances.num_instances = num_instances->num_instances;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.num_instances);
#endif
                break;
            }
            case PM4ItOpcode::IndexBase: {
                const auto* index_base = reinterpret_cast<const PM4CmdDrawIndexBase*>(header);
                regs.index_base_address.base_addr_lo = index_base->addr_lo;
                regs.index_base_address.base_addr_hi = index_base->addr_hi;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.index_base_address);
#endif
                break;
            }
            case PM4ItOpcode::IndexBufferSize: {
                const auto* index_size = reinterpret_cast<const PM4CmdDrawIndexBufferSize*>(header);
                regs.num_indices = index_size->num_indices;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.num_indices);
#endif
                break;
            }
            case PM4ItOpcode::SetBase: {
                const auto* set_base = reinterpret_cast<const PM4CmdSetBase*>(header);
                ASSERT(set_base->base_index == PM4CmdSetBase::BaseIndex::DrawIndexIndirPatchTable);
                indirect_args_addr = set_base->Address<u64>();
                break;
            }
            case PM4ItOpcode::EventWrite: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
                const auto* event = reinterpret_cast<const PM4CmdEventWrite*>(header);
#if ME1_ORBIS_RHI_B1_SHADOW
                b1_update_query_state(event);
#endif
                LOG_DEBUG(Render, "Encountered EventWrite: event_type = {}, event_index = {}",
                          magic_enum::enum_name(event->event_type.Value()),
                          magic_enum::enum_name(event->event_index.Value()));
                if (event->event_type.Value() == EventType::SoVgtStreamoutFlush) {
                    // TODO: handle proper synchronization, for now signal that update is done
                    // immediately
                    regs.cp_strmout_cntl.offset_update_done = 1;
#ifdef T8_DRAW_PIPE
                    pipe_dirty.MarkField(regs, regs.cp_strmout_cntl);
#endif
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
                } else if (event->event_type.Value() == EventType::PixelPipeStatControl &&
                           header->type3.count.Value() >= 1) {
                    const auto* dwords = reinterpret_cast<const u32*>(header);
                    const u32 dw2 = dwords[2];
                    const u32 stride_enum = (dw2 >> 9) & 0x3;
                    static constexpr std::array<u32, 4> Strides = {4, 8, 16, 32};
                    s_pipe_stat_control.stride = Strides[stride_enum];
                    s_pipe_stat_control.instance_mask = (dw2 >> 11) & 0x1fffff;
                    s_pipe_stat_control.num_dbs = std::popcount(s_pipe_stat_control.instance_mask);
                    if (s_pipe_stat_control.num_dbs == 0) {
                        s_pipe_stat_control.num_dbs = num_counter_pairs;
                    }
                } else if ((event->event_type.Value() == EventType::PixelPipeStatDump ||
                            event->event_type.Value() == EventType::ZpassDone ||
                            event->event_index.Value() == EventIndex::ZpassDone) &&
                           header->type3.count.Value() >= 2) {
                    const VAddr addr = reinterpret_cast<VAddr>(event->Address<u64*>());
                    const u32 num_dbs =
                        s_pipe_stat_control.num_dbs ? s_pipe_stat_control.num_dbs : num_counter_pairs;
                    const u32 stride = s_pipe_stat_control.stride ? s_pipe_stat_control.stride : 16;
                    bool dumped = false;
                    if (rasterizer) {
                        dumped = rasterizer->OcclusionDump(addr, num_dbs, stride);
                    }
                    if (!dumped && addr != 0) {
                        static constexpr u64 OcclusionCounterValidMask = 0x8000000000000000ULL;
                        u8* ptr = reinterpret_cast<u8*>(addr);
                        for (u32 i = 0; i < num_dbs; ++i) {
                            *reinterpret_cast<u64*>(ptr + i * stride) =
                                pixel_counter | OcclusionCounterValidMask;
                        }
                        if (rasterizer) {
                            rasterizer->InvalidateMemory(addr,
                                                         static_cast<u64>(num_dbs) * stride);
                        }
                        pixel_counter += 0x2FFFFFFULL;
                    }
#endif
                } else if (event->event_index.Value() == EventIndex::ZpassDone) {
                    if (event->event_type.Value() == EventType::PixelPipeStatDump) {
                        static constexpr u64 OcclusionCounterValidMask = 0x8000000000000000ULL;
                        u64* results = event->Address<u64*>();
#ifdef T8_OCCLUSION_QUERY
                        static bool occlusion_query_open = false;
                        u64* const base_results = results;
                        if (!occlusion_query_open) {
                            occlusion_query_open = true;
                            for (s32 i = 0; i < num_counter_pairs; ++i, results += 2) {
                                *results = OcclusionCounterValidMask;
                            }
                            if (rasterizer) {
#ifdef T8_DRAW_PIPE
                                auto* sched_ptr = &rasterizer->GetScheduler();
                                rasterizer->RunInOrder(
                                    [](void* raw) {
                                        auto* sched = *static_cast<Vulkan::Scheduler**>(raw);
                                        T8::OcclusionQuery::BeginQuery(*sched);
                                    },
                                    &sched_ptr, sizeof(sched_ptr));
#else
                                T8::OcclusionQuery::BeginQuery(rasterizer->GetScheduler());
#endif
                            }
                        } else {
                            occlusion_query_open = false;
                            if (num_counter_pairs > 0) {
                                *base_results = 0;
                                for (s32 i = 1; i < num_counter_pairs; ++i) {
                                    base_results[i * 2] = OcclusionCounterValidMask;
                                }
                            }
                            if (rasterizer) {
#ifdef T8_DRAW_PIPE
                                struct OcclEndArgs {
                                    Vulkan::Scheduler* sched;
                                    u64* base_results;
                                };
                                static_assert(std::is_trivially_copyable_v<OcclEndArgs>);
                                const OcclEndArgs args{&rasterizer->GetScheduler(), base_results};
                                rasterizer->RunInOrder(
                                    [](void* raw) {
                                        const auto* a = static_cast<const OcclEndArgs*>(raw);
                                        T8::OcclusionQuery::EndQuery(*a->sched, a->base_results);
                                    },
                                    &args, sizeof(args));
#else
                                T8::OcclusionQuery::EndQuery(rasterizer->GetScheduler(),
                                                             base_results);
#endif
                            }
                        }
#elif defined(T8_OCCL_HIDDEN)
                        for (s32 i = 0; i < num_counter_pairs; ++i, results += 2) {
                            *results = OcclusionCounterValidMask;
                        }
#else
                        static constexpr u64 OcclusionCounterStep = 0x2FFFFFFULL;
                        for (s32 i = 0; i < num_counter_pairs; ++i, results += 2) {
                            *results = pixel_counter | OcclusionCounterValidMask;
                        }
                        pixel_counter += OcclusionCounterStep;
#endif
                    }
                }
                break;
            }
            case PM4ItOpcode::EventWriteEos: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
                const auto* event_eos = reinterpret_cast<const PM4CmdEventWriteEos*>(header);
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
                if (rasterizer) {
                    rasterizer->OnFence();
                }
#endif
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
                if (rasterizer && event_eos->command == PM4CmdEventWriteEos::Command::SignalFence) {
                    struct EosPipeArgs {
                        Liverpool* liverpool;
                        Vulkan::Rasterizer* rasterizer;
                        PM4CmdEventWriteEos eos;
                    };
                    static_assert(std::is_trivially_copyable_v<EosPipeArgs>);
                    const EosPipeArgs args{this, rasterizer, *event_eos};
                    const u64 pkt = rasterizer->RunInOrder(
                        [](void* raw) {
                            const auto* a = static_cast<const EosPipeArgs*>(raw);
                            a->rasterizer->ProcessDownloadImages();
                            a->eos.SignalFence([a](void* address, u64 data, u32 num_bytes) {
                                auto* memory = Core::Memory::Instance();
                                if (!memory->TryWriteBacking(address, &data, num_bytes)) {
                                    memcpy(address, &data, num_bytes);
                                }
#ifdef ME1_OVERLAP_TRACE
                                lift_overlap_trace_guest_write(0);
#endif
                                if (a->rasterizer) {
                                    a->rasterizer->InvalidateMemory(T8::GuestOffset(address),
                                                                    num_bytes);
                                }
                            });
                        },
                        &args, sizeof(args));
                    NotePendingFence(T8::GuestOffset(event_eos->Address()), pkt);
                    break;
                }
#endif
                if (rasterizer) {
#ifdef T8_DRAW_PIPE
                    rasterizer->DrainDrawPipe(u32(opcode));
#endif
                    rasterizer->ProcessDownloadImages();
                }
#if OVERLAP_TRACE
                const OverlapCpWait overlap_wait{OverlapCpWait::Clock::now(), false, true};
#endif
                // C2: the label is written here, when the CP reaches the packet. No Flush: one GPU
                // submit per EOS (~52/frame) cost ~33 ms in p403a.
                event_eos->SignalFence([this](void* address, u64 data, u32 num_bytes) {
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
                    std::atomic_thread_fence(std::memory_order_release);
                    if (lift_c2_note_translator_label) {
                        lift_c2_note_translator_label();
                    }
#endif
                    auto* memory = Core::Memory::Instance();
                    if (!memory->TryWriteBacking(address, &data, num_bytes)) {
                        memcpy(address, &data, num_bytes);
                    }
#ifdef ME1_OVERLAP_TRACE
                    lift_overlap_trace_guest_write(0);
#endif
                    if(rasterizer)rasterizer->InvalidateMemory(T8::GuestOffset(address),num_bytes);
                });
                if (event_eos->command == PM4CmdEventWriteEos::Command::GdsStore) {
                    ASSERT(event_eos->size == 1);
                    if (rasterizer) {
                        rasterizer->Finish();
                        const u32 value = rasterizer->ReadDataFromGds(event_eos->gds_index);
                        *event_eos->Address() = value;
#ifdef ME1_OVERLAP_TRACE
                        lift_overlap_trace_guest_write(0);
#endif
                    }
                }
                break;
            }
            case PM4ItOpcode::EventWriteEop: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
                const auto* event_eop = reinterpret_cast<const PM4CmdEventWriteEop*>(header);
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
                if (rasterizer) {
                    rasterizer->OnFence();
                }
#endif
                Candidate115::CheckDestination("EOP",(uint64_t(event_eop->address_lo)|(uint64_t(event_eop->address_hi)<<32)),
                    event_eop->data_sel.Value()==DataSelect::None ? 0 : event_eop->data_sel.Value()==DataSelect::Data32Low ? 4 : 8);
                if (rasterizer) {
#ifdef T8_DRAW_PIPE
                    rasterizer->DrainDrawPipe(u32(opcode));
#endif
                    rasterizer->ProcessDownloadImages();
                }

                if (rasterizer) {
                    const auto packet = *event_eop;
                    auto* gpu_rasterizer = rasterizer;
                    auto& scheduler = rasterizer->GetScheduler();
                    if (T8::Diag::Get(T8_DIAG_EOP)==T8_EOP_FINISH) {
                        auto done=std::make_shared<std::binary_semaphore>(0);
                        scheduler.DeferPriorityOperation([done]{done->release();});
                        rasterizer->Flush(); done->acquire(); { T8::Profile::FinishScope site{T8::Profile::FinishSite::Eop}; rasterizer->Finish(); }
                        ++t419_eop_finishes;
                    }
#if ME1_G3_TRACE
                    const auto eop_id = G3(EOP_ARM, lift_g3_cp_ticket,
                        reinterpret_cast<uintptr_t>(&scheduler), scheduler.CurrentTick(),
                        u64(packet.address_lo) | (u64(packet.address_hi) << 32),
                        packet.data_sel.Value() == DataSelect::Data32Low ? packet.DataDWord() : packet.DataQWord());
#endif
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
                    // t21 polls the EOP label of N-1 right after submitting N. Signing it at the
                    // end of the GPU tick makes t21 wait for the GPU; signing it at submit lets it
                    // run ahead of the CP. Sign it when the CP reaches the packet. The GPU lifetime
                    // of N-1 is still covered by vo_flip (lift_vc_c2_wait_present_tick).
                    packet.SignalFence(
                        [this](void* address, u64 data, u32 size) {
                            std::atomic_thread_fence(std::memory_order_release);
                            auto* memory = Core::Memory::Instance();
                            if (!memory->TryWriteBacking(address, &data, size))
                                std::memcpy(address, &data, size);
#ifdef ME1_OVERLAP_TRACE
                            lift_overlap_trace_guest_write(1);
#endif
                            if (lift_c2_note_translator_label) {
                                lift_c2_note_translator_label();
                            }
                            rasterizer->InvalidateMemory(T8::GuestOffset(address), size);
                        },
                        [] {});
#endif
                    scheduler.DeferPriorityOperation([this, packet, gpu_rasterizer
#if ME1_G3_TRACE
                                                     , eop_id
#endif
                    ] {
                        packet.SignalFence(
                            [this, gpu_rasterizer
#if ME1_G3_TRACE
                             , eop_id
#endif
                            ](void* address, u64 data, u32 size) {
#if !defined(LIFT_EARLYFLIP_C2) || !LIFT_EARLYFLIP_C2
                                auto* memory = Core::Memory::Instance();
                                if (!memory->TryWriteBacking(address, &data, size))
                                    std::memcpy(address, &data, size);
#ifdef ME1_OVERLAP_TRACE
                                lift_overlap_trace_guest_write(1);
#endif
                                std::atomic_thread_fence(std::memory_order_release);
                                const auto offset = T8::GuestOffset(address);
                                G3(EOP_WRITE, eop_id, offset, data, size, 0);
                                SendCommand<false>([gpu_rasterizer, offset, size] {
                                    gpu_rasterizer->InvalidateMemory(offset, size);
                                });
#endif
                            },
                            [
#if ME1_G3_TRACE
                             eop_id
#endif
                            ] {
                                std::atomic_thread_fence(std::memory_order_release);
                                G3(EOP_IRQ, eop_id, 0, 0, 0, 0);
                                Platform::IrqC::Instance()->Signal(Platform::InterruptId::GfxEop);
                            });
                    });
                    rasterizer->Flush();
                } else {
                    event_eop->SignalFence(
                        [](void* address, u64 data, u32 size) {
                            auto* memory = Core::Memory::Instance();
                            if (!memory->TryWriteBacking(address, &data, size))
                                std::memcpy(address, &data, size);
#ifdef ME1_OVERLAP_TRACE
                            lift_overlap_trace_guest_write(1);
#endif
                            std::atomic_thread_fence(std::memory_order_release);
                        },
                        [] { Platform::IrqC::Instance()->Signal(Platform::InterruptId::GfxEop); });
                }
                break;
            }
            case PM4ItOpcode::DmaData: {
                const auto* dma_data = reinterpret_cast<const PM4DmaData*>(header);
                if (dma_data->dst_addr_lo == 0x3022C || !rasterizer) {
                    break;
                }
#ifdef T8_DRAW_PIPE
                rasterizer->DrainDrawPipe(u32(opcode));
#endif
                if (dma_data->src_sel == DmaDataSrc::Data && dma_data->dst_sel == DmaDataDst::Gds) {
                    T2736::GpuCall(this,&dcb,0,1,[this](auto... args){rasterizer->FillBuffer(args...);},dma_data->dst_addr_lo, dma_data->NumBytes(),
                                           dma_data->data, true);
                } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                            dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
                           dma_data->dst_sel == DmaDataDst::Gds) {
                    T2736::GpuCall(this,&dcb,0,2,[this](auto... args){rasterizer->CopyBuffer(args...);},dma_data->dst_addr_lo, dma_data->SrcAddress<VAddr>(),
                                           dma_data->NumBytes(), true, false);
                } else if (dma_data->src_sel == DmaDataSrc::Data &&
                           (dma_data->dst_sel == DmaDataDst::Memory ||
                            dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                    T2736::GpuCall(this,&dcb,0,1,[this](auto... args){rasterizer->FillBuffer(args...);},dma_data->DstAddress<VAddr>(), dma_data->NumBytes(),
                                           dma_data->data, false);
#ifdef ME1_OVERLAP_TRACE
                    if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
                } else if (dma_data->src_sel == DmaDataSrc::Gds &&
                           (dma_data->dst_sel == DmaDataDst::Memory ||
                            dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                    T2736::GpuCall(this,&dcb,0,2,[this](auto... args){rasterizer->CopyBuffer(args...);},dma_data->DstAddress<VAddr>(), dma_data->src_addr_lo,
                                           dma_data->NumBytes(), false, true);
#ifdef ME1_OVERLAP_TRACE
                    if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
                } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                            dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
                           (dma_data->dst_sel == DmaDataDst::Memory ||
                            dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                    T2736::GpuCall(this,&dcb,0,2,[this](auto... args){rasterizer->CopyBuffer(args...);},dma_data->DstAddress<VAddr>(),
                                           dma_data->SrcAddress<VAddr>(), dma_data->NumBytes(),
                                           false, false);
#ifdef ME1_OVERLAP_TRACE
                    if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
                } else {
                    UNREACHABLE_MSG("WriteData src_sel = {}, dst_sel = {}",
                                    u32(dma_data->src_sel.Value()), u32(dma_data->dst_sel.Value()));
                }
                break;
            }
            case PM4ItOpcode::WriteData: {
#ifdef T8_DRAW_PIPE
                if (rasterizer) {
                    rasterizer->DrainDrawPipe(u32(opcode));
                }
#endif
                const auto* write_data = reinterpret_cast<const PM4CmdWriteData*>(header);
                ASSERT(write_data->dst_sel.Value() == 2 || write_data->dst_sel.Value() == 5);
                const u32 data_size = (header->type3.count.Value() - 2) * 4;
                Candidate115::CheckDestination("WRITE_DATA",write_data->Address<VAddr>(),
                    write_data->wr_one_addr.Value() && data_size ? 4 : data_size);
                u64* address = write_data->Address<u64*>();
                if (!write_data->wr_one_addr.Value()) {
                    std::memcpy(address, write_data->data, data_size);
#ifdef ME1_OVERLAP_TRACE
                    if (data_size > 0) lift_overlap_trace_guest_write(2);
#endif
                    T2736::Emit(RV_CPU_WRITE,this,nullptr,&dcb,0,address,data_size,0,0,3,address,data_size);
                    if(rasterizer)rasterizer->InvalidateMemory(write_data->Address<VAddr>(),data_size);
                } else {
                    UNREACHABLE();
                }
                break;
            }
            case PM4ItOpcode::CopyData: {
                const auto* copy_data = reinterpret_cast<const PM4CmdCopyData*>(header);
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
                if (copy_data->src_sel.Value() == CopyDataSrc::Memory ||
                    copy_data->src_sel.Value() == CopyDataSrc::TCL2) {
                    const VAddr src_addr = copy_data->SrcAddress<VAddr>();
                    WaitPendingFenceFor(src_addr, u32(opcode));
                    if (copy_data->count_sel.Value() != 0) {
                        WaitPendingFenceFor(src_addr + 4, u32(opcode));
                    }
                }
#endif
                LOG_WARNING(Render,
                            "unhandled IT_COPY_DATA src_sel = {}, dst_sel = {}, "
                            "count_sel = {}, wr_confirm = {}, engine_sel = {}",
                            u32(copy_data->src_sel.Value()), u32(copy_data->dst_sel.Value()),
                            copy_data->count_sel.Value(), copy_data->wr_confirm.Value(),
                            u32(copy_data->engine_sel.Value()));
                break;
            }
            case PM4ItOpcode::MemSemaphore: {
                const auto* mem_semaphore = reinterpret_cast<const PM4CmdMemSemaphore*>(header);
                if (mem_semaphore->IsSignaling()) {
                    mem_semaphore->Signal();
#ifdef ME1_OVERLAP_TRACE
                    lift_overlap_trace_guest_write(4);
#endif
                } else {
                    LIFT_PC_WAIT_SCOPE(4);
                    while (!mem_semaphore->Signaled()) {
                        YIELD_GFX();
                    }
                    mem_semaphore->Decrement();
                }
                break;
            }
            case PM4ItOpcode::AcquireMem: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
                // const auto* acquire_mem = reinterpret_cast<PM4CmdAcquireMem*>(header);
                break;
            }
            case PM4ItOpcode::Rewind: {
                if (!rasterizer) {
                    break;
                }
                const PM4CmdRewind* rewind = reinterpret_cast<const PM4CmdRewind*>(header);
                while (!rewind->Valid()) {
                    YIELD_GFX();
                }
                break;
            }
            case PM4ItOpcode::WaitRegMem: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
                T3157::Scope wait_scope(T3157::WaitRegMem);
                LIFT_PC_WAIT_SCOPE(4);
                const auto* wait_reg_mem = reinterpret_cast<const PM4CmdWaitRegMem*>(header);
                // ASSERT(wait_reg_mem->engine.Value() == PM4CmdWaitRegMem::Engine::Me);
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
                if (wait_reg_mem->mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Memory &&
                    !wait_reg_mem->Test(regs.reg_array)) {
                    WaitPendingFenceFor(T8::GuestOffset(wait_reg_mem->Address()), u32(opcode));
                }
#endif
                // Optimization: VO label waits are special because the emulator
                // will write to the label when presentation is finished. So if
                // there are no other submits to yield to we can sleep the thread
                // instead and allow other tasks to run.
                const u64* wait_addr = wait_reg_mem->Address<u64*>();
#if OVERLAP_TRACE
                const OverlapCpWait overlap_wait{
                    wait_reg_mem->Test(regs.reg_array) ? OverlapCpWait::Clock::time_point{}
                                                      : OverlapCpWait::Clock::now(),
                    vo_port->IsVoLabel(wait_addr), false, true};
#endif
                if (vo_port->IsVoLabel(wait_addr) &&
                    num_submits == mapped_queues[GfxQueueId].submits.size()) {
                    vo_port->WaitVoLabel([&] { return wait_reg_mem->Test(regs.reg_array); });
                    break;
                }
                while (!wait_reg_mem->Test(regs.reg_array)) {
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
                    const bool is_mem = wait_reg_mem->mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Memory;
                    g_c2_cp_wrm_addr.store(is_mem ? T8::GuestOffset(wait_addr) : 0ull, std::memory_order_relaxed);
                    g_c2_cp_wrm_cur.store(is_mem ? *reinterpret_cast<const uint32_t*>(wait_addr) : 0u, std::memory_order_relaxed);
                    g_c2_cp_wrm_ref.store(wait_reg_mem->ref, std::memory_order_relaxed);
#endif
                    YIELD_GFX();
                }
                break;
            }
            case PM4ItOpcode::IndirectBuffer: {
                const auto* indirect_buffer = reinterpret_cast<const PM4CmdIndirectBuffer*>(header);
#ifdef ME1_CP_DIFF_BENCH
                if (g_cp_ab_capture_a.load(std::memory_order_relaxed)) {
                    me1_cp_ab_record_guest_range(
                        reinterpret_cast<uint64_t>(indirect_buffer->Address<const u32>()),
                        uint64_t(indirect_buffer->ib_size) * sizeof(u32));
                }
#endif
            T2736::Emit(RV_EDGE,this,nullptr,&dcb,0,indirect_buffer->Address<const u32>(),indirect_buffer->ib_size,(uint64_t(reinterpret_cast<const u32*>(header)[1])|(uint64_t(reinterpret_cast<const u32*>(header)[2]&0xffff)<<32)),0);
#if ME1_ORBIS_RHI_B1_SHADOW
                ++g_b1_ib_depth;
#endif
                auto task = ProcessGraphics(
                    {indirect_buffer->Address<const u32>(), indirect_buffer->ib_size}, {});
#if ME1_FASE0_DIAG
                const bool parent_nested = std::exchange(fase0_nested_gfx, true);
#endif
                RESUME_GFX(task);
#if ME1_FASE0_DIAG
                fase0_nested_gfx = parent_nested;
#endif

                while (!task.handle.done()) {
                    YIELD_GFX();
                    RESUME_GFX(task);
                }
#if ME1_ORBIS_RHI_B1_SHADOW
                if (g_b1_ib_depth > 0) {
                    --g_b1_ib_depth;
                }
#endif
                break;
            }
            case PM4ItOpcode::IncrementDeCounter: {
                ++cblock.de_count;
                break;
            }
            case PM4ItOpcode::WaitOnCeCounter: {
                LIFT_PC_WAIT_SCOPE(4);
                while (cblock.ce_count <= cblock.de_count && !ce_task.handle.done()) {
                    RESUME_GFX(ce_task);
                }
                break;
            }
            case PM4ItOpcode::PfpSyncMe: {
                if (rasterizer) {
                    rasterizer->CpSync();
                }
                break;
            }
            case PM4ItOpcode::StrmoutBufferUpdate: {
                const auto* strmout = reinterpret_cast<const PM4CmdStrmoutBufferUpdate*>(header);
                LOG_WARNING(Render_Vulkan,
                            "Unimplemented IT_STRMOUT_BUFFER_UPDATE, update_memory = {}, "
                            "source_select = {}, buffer_select = {}",
                            strmout->update_memory.Value(),
                            magic_enum::enum_name(strmout->source_select.Value()),
                            strmout->buffer_select.Value());
                break;
            }
            case PM4ItOpcode::GetLodStats: {
                LOG_WARNING(Render_Vulkan, "Unimplemented IT_GET_LOD_STATS");
                break;
            }
            case PM4ItOpcode::CondExec: {
                const auto* cond_exec = reinterpret_cast<const PM4CmdCondExec*>(header);
                if (cond_exec->command.Value() != 0) {
                    LOG_WARNING(Render, "IT_COND_EXEC used a reserved command");
                }
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
                WaitPendingFenceFor(T8::GuestOffset(cond_exec->Address()), u32(opcode));
#endif
                const auto skip = *cond_exec->Address() == false;
                if (skip) {
                    dcb = NextPacket(dcb,
                                     header->type3.NumWords() + 1 + cond_exec->exec_count.Value());
                    continue;
                }
#if ME1_ORBIS_RHI_B1_SHADOW
                b1_cond_exec_end = reinterpret_cast<uintptr_t>(header) +
                                   (uintptr_t(header->type3.NumWords()) + 1 + cond_exec->exec_count.Value()) * sizeof(u32);
#endif
                break;
            }
            default:
                UNREACHABLE_MSG("Unknown PM4 type 3 opcode {:#x} with count {}",
                                static_cast<u32>(opcode), count);
            }
            dcb = NextPacket(dcb, header->type3.NumWords() + 1);
            break;
        }
    }

    if (ce_task.handle) {
        while (!ce_task.handle.done()) {
            RESUME_GFX(ce_task);
        }
        ce_task.Reset();
    }

    FIBER_EXIT;
}

template <bool is_indirect>
Liverpool::Task Liverpool::ProcessCompute(std::span<const u32> acb, u32 vqid) {
    FIBER_ENTER(acb_task_name[vqid]);
    T2736::Emit(RV_STREAM,this,nullptr,&acb,0,acb.data(),acb.size(),0,2);
    auto& queue = asc_queues[{vqid}];
    const bool host_markers_enabled = rasterizer && EmulatorSettings.IsVkHostMarkersEnabled();

    struct IndirectPatch {
        const PM4Header* header;
        VAddr indirect_addr;
    };
    boost::container::small_vector<IndirectPatch, 4> indirect_patches;

    auto base_addr = reinterpret_cast<VAddr>(acb.data());
    size_t acb_size = acb.size_bytes();
    while (!acb.empty()) {
        if (num_commands.load(std::memory_order_relaxed) != 0) [[unlikely]] {
            ProcessCommands();
        }

        T2736::Packet(this,&acb,acb.data(),acb.size(),2);
        auto* header = reinterpret_cast<const PM4Header*>(acb.data());
        u32 next_dw_off = header->type3.NumWords() + 1;

        // If we have a buffered packet, use it.
        if (queue.tmp_dwords > 0) [[unlikely]] {
            header = reinterpret_cast<const PM4Header*>(queue.tmp_packet.data());
            next_dw_off = header->type3.NumWords() + 1 - queue.tmp_dwords;
            std::memcpy(queue.tmp_packet.data() + queue.tmp_dwords, acb.data(),
                        next_dw_off * sizeof(u32));
            queue.tmp_dwords = 0;
        }

        // If the packet is split across ring boundary, buffer until next submission
        if (next_dw_off > acb.size()) [[unlikely]] {
            std::memcpy(queue.tmp_packet.data(), acb.data(), acb.size_bytes());
            queue.tmp_dwords = acb.size();
            if constexpr (!is_indirect) {
                *queue.read_addr += acb.size();
                *queue.read_addr %= queue.ring_size_dw;
            }
            break;
        }

        // Attribute only the completed effective header, including buffered ring packets.
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
        T3018::Packet r0p_packet(2,*reinterpret_cast<const u32*>(header));
#endif
        if (header->type == 2) {
            // Type-2 packet are used for padding purposes
            next_dw_off = 1;
            acb = NextPacket(acb, next_dw_off);
            if constexpr (!is_indirect) {
                *queue.read_addr += next_dw_off;
                *queue.read_addr %= queue.ring_size_dw;
            }
            continue;
        }

        if (header->type != 3) {
            // No other types of packets were spotted so far
            UNREACHABLE_MSG("Invalid PM4 type {}", header->type.Value());
        }

        if(reinterpret_cast<const u32*>(header)!=acb.data())T2736::Packet(this,&acb,reinterpret_cast<const u32*>(header),header->type3.NumWords()+1,3);
        const PM4ItOpcode opcode = header->type3.opcode;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
        g_c2_cp_last_op.store(static_cast<uint32_t>(opcode), std::memory_order_relaxed);
#endif

        const auto* it_body = reinterpret_cast<const u32*>(header) + 1;
        switch (opcode) {
        case PM4ItOpcode::Nop: {
            const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
            if (nop->header.count.Value() >= 2 && nop->data_block[0] == 0x55453342u) {
                const uint32_t packed = nop->data_block[2];
                const uint32_t slot_idx =
                    (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                me1_ue3_bp_shadow_on_token(nop->data_block[1], (packed >> 16) & 0xFFFFu,
                                           packed & 0xFFFFu, slot_idx);
            }
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
            if (nop->header.count.Value() >= 2 && nop->data_block[0] == 0x55453342u) {
                const uint32_t w1 = nop->data_block[1];
                const uint32_t packed = nop->data_block[2];
                const uint32_t slot_idx =
                    (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                me1_ue3_bp_active_on_token((w1 >> 28) & 0xFu, w1 & 0x0FFFFFFFu,
                                           (packed >> 16) & 0xFFFFu, packed & 0xFFFFu, slot_idx,
                                           0ULL);
            }
#endif
            break;
        }
        case PM4ItOpcode::IndirectBuffer: {
            const auto* indirect_buffer = reinterpret_cast<const PM4CmdIndirectBuffer*>(header);
#if ME1_FASE0_DIAG
            Fase0Count(2, indirect_buffer->ib_size);
#endif
            T2736::Emit(RV_EDGE,this,nullptr,&acb,0,indirect_buffer->Address<const u32>(),indirect_buffer->ib_size,(uint64_t(reinterpret_cast<const u32*>(header)[1])|(uint64_t(reinterpret_cast<const u32*>(header)[2]&0xffff)<<32)),2);
            auto task = ProcessCompute<true>(
                {indirect_buffer->Address<const u32>(), indirect_buffer->ib_size}, vqid);
            RESUME_ASC(task, vqid);

            while (!task.handle.done()) {
                YIELD_ASC(vqid);
                RESUME_ASC(task, vqid);
            }
            break;
        }
        case PM4ItOpcode::DmaData: {
            const auto* dma_data = reinterpret_cast<const PM4DmaData*>(header);
            if (dma_data->dst_addr_lo == 0x3022C || !rasterizer) {
                break;
            }
#ifdef T8_DRAW_PIPE
            rasterizer->DrainDrawPipe(u32(opcode));
#endif
            if (dma_data->src_sel == DmaDataSrc::Data && dma_data->dst_sel == DmaDataDst::Gds) {
                T2736::GpuCall(this,&acb,2,1,[this](auto... args){rasterizer->FillBuffer(args...);},dma_data->dst_addr_lo, dma_data->NumBytes(), dma_data->data,
                                       true);
            } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                        dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
                       dma_data->dst_sel == DmaDataDst::Gds) {
                T2736::GpuCall(this,&acb,2,2,[this](auto... args){rasterizer->CopyBuffer(args...);},dma_data->dst_addr_lo, dma_data->SrcAddress<VAddr>(),
                                       dma_data->NumBytes(), true, false);
            } else if (dma_data->src_sel == DmaDataSrc::Data &&
                       (dma_data->dst_sel == DmaDataDst::Memory ||
                        dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                T2736::GpuCall(this,&acb,2,1,[this](auto... args){rasterizer->FillBuffer(args...);},dma_data->DstAddress<VAddr>(), dma_data->NumBytes(),
                                       dma_data->data, false);
#ifdef ME1_OVERLAP_TRACE
                if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
            } else if (dma_data->src_sel == DmaDataSrc::Gds &&
                       (dma_data->dst_sel == DmaDataDst::Memory ||
                        dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                T2736::GpuCall(this,&acb,2,2,[this](auto... args){rasterizer->CopyBuffer(args...);},dma_data->DstAddress<VAddr>(), dma_data->src_addr_lo,
                                       dma_data->NumBytes(), false, true);
#ifdef ME1_OVERLAP_TRACE
                if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
            } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                        dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
                       (dma_data->dst_sel == DmaDataDst::Memory ||
                        dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                const u32 num_bytes = dma_data->NumBytes();
                const VAddr src_addr = dma_data->SrcAddress<VAddr>();
                const VAddr dst_addr = dma_data->DstAddress<VAddr>();
                const PM4Header* header =
                    reinterpret_cast<const PM4Header*>(dst_addr - sizeof(PM4Header));
                if (dst_addr >= base_addr && dst_addr < base_addr + acb_size &&
                    num_bytes == sizeof(PM4CmdDispatchIndirect::GroupDimensions) &&
                    header->type == 3 && header->type3.opcode == PM4ItOpcode::DispatchDirect) {
                    indirect_patches.emplace_back(header, src_addr);
                } else {
                    T2736::GpuCall(this,&acb,2,2,[this](auto... args){rasterizer->CopyBuffer(args...);},dst_addr, src_addr, num_bytes, false, false);
#ifdef ME1_OVERLAP_TRACE
                    if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
                }
            } else {
                UNREACHABLE_MSG("WriteData src_sel = {}, dst_sel = {}",
                                u32(dma_data->src_sel.Value()), u32(dma_data->dst_sel.Value()));
            }
            break;
        }
        case PM4ItOpcode::AcquireMem: {
            break;
        }
        case PM4ItOpcode::Rewind: {
            if (!rasterizer) {
                break;
            }
            const PM4CmdRewind* rewind = reinterpret_cast<const PM4CmdRewind*>(header);
            while (!rewind->Valid()) {
                YIELD_ASC(vqid);
            }
            break;
        }
        case PM4ItOpcode::SetShReg: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
            const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
            const auto set_size = (header->type3.NumWords() - 1) * sizeof(u32);

            if (set_data->reg_offset >= 0x200 &&
                set_data->reg_offset <= (0x200 + sizeof(ComputeProgram) / 4)) {
                ASSERT(set_size <= sizeof(ComputeProgram));
                auto* addr = reinterpret_cast<u32*>(&mapped_queues[vqid + 1].cs_state) +
                             (set_data->reg_offset - 0x200);
                std::memcpy(addr, header + 2, set_size);
            } else {
                std::memcpy(&regs.reg_array[Regs::ShRegWordOffset + set_data->reg_offset],
                            header + 2, set_size);
#ifdef T8_DRAW_PIPE
                pipe_dirty.Mark(Regs::ShRegWordOffset + set_data->reg_offset,
                                header->type3.NumWords() - 1);
#endif
            }
            break;
        }
        case PM4ItOpcode::SetQueueReg: {
            const auto* set_data = reinterpret_cast<const PM4CmdSetQueueReg*>(header);
            LOG_WARNING(Render, "Encountered compute SetQueueReg: vqid = {}, reg_offset = {:#x}",
                        set_data->vqid.Value(), set_data->reg_offset.Value());
            break;
        }
        case PM4ItOpcode::DispatchDirect: {
            const auto* dispatch_direct = reinterpret_cast<const PM4CmdDispatchDirect*>(header);
            if (auto it = std::ranges::find(indirect_patches, header, &IndirectPatch::header);
                it != indirect_patches.end()) {
                const auto size = sizeof(PM4CmdDispatchIndirect::GroupDimensions);
                rasterizer->DispatchIndirect(it->indirect_addr, 0, size);
                break;
            }
            auto& cs_program = GetCsRegs();
            cs_program.dim_x = dispatch_direct->dim_x;
            cs_program.dim_y = dispatch_direct->dim_y;
            cs_program.dim_z = dispatch_direct->dim_z;
            cs_program.dispatch_initiator = dispatch_direct->dispatch_initiator;
            if (DebugState.DumpingCurrentReg()) {
                DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                               cs_program);
            }
            if (rasterizer && (cs_program.dispatch_initiator & 1)) {
                const auto cmd_address = reinterpret_cast<const void*>(header);
                if (host_markers_enabled) {
                    rasterizer->ScopeMarkerBegin(
                        fmt::format("asc[{}]:{}:DispatchDirect", vqid, cmd_address));
                    rasterizer->DispatchDirect();
                    rasterizer->ScopeMarkerEnd();
                } else {
                    rasterizer->DispatchDirect();
                }
            }
            break;
        }
        case PM4ItOpcode::DispatchIndirect: {
            const auto* dispatch_indirect =
                reinterpret_cast<const PM4CmdDispatchIndirectMec*>(header);
            auto& cs_program = GetCsRegs();
            const auto ib_address = dispatch_indirect->Address<VAddr>();
            const auto size = sizeof(PM4CmdDispatchIndirect::GroupDimensions);
            if (DebugState.DumpingCurrentReg()) {
                DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                               cs_program);
            }
            if (rasterizer && (cs_program.dispatch_initiator & 1)) {
                const auto cmd_address = reinterpret_cast<const void*>(header);
                if (host_markers_enabled) {
                    rasterizer->ScopeMarkerBegin(
                        fmt::format("asc[{}]:{}:DispatchIndirect", vqid, cmd_address));
                    rasterizer->DispatchIndirect(ib_address, 0, size);
                    rasterizer->ScopeMarkerEnd();
                } else {
                    rasterizer->DispatchIndirect(ib_address, 0, size);
                }
            }
            break;
        }
        case PM4ItOpcode::WriteData: {
#ifdef T8_DRAW_PIPE
            if (rasterizer) {
                rasterizer->DrainDrawPipe(u32(opcode));
            }
#endif
            const auto* write_data = reinterpret_cast<const PM4CmdWriteData*>(header);
            ASSERT(write_data->dst_sel.Value() == 2 || write_data->dst_sel.Value() == 5);
            const u32 data_size = (header->type3.count.Value() - 2) * 4;
                Candidate115::CheckDestination("WRITE_DATA",write_data->Address<VAddr>(),
                    write_data->wr_one_addr.Value() && data_size ? 4 : data_size);
            if (!write_data->wr_one_addr.Value()) {
                auto* destination=write_data->Address<void*>();
                std::memcpy(destination, write_data->data, data_size);
#ifdef ME1_OVERLAP_TRACE
                if (data_size > 0) lift_overlap_trace_guest_write(2);
#endif
                T2736::Emit(RV_CPU_WRITE,this,nullptr,&acb,0,destination,data_size,0,2,3,destination,data_size);
            } else {
                UNREACHABLE();
            }
            break;
        }
        case PM4ItOpcode::MemSemaphore: {
            const auto* mem_semaphore = reinterpret_cast<const PM4CmdMemSemaphore*>(header);
            if (mem_semaphore->IsSignaling()) {
                mem_semaphore->Signal();
#ifdef ME1_OVERLAP_TRACE
                lift_overlap_trace_guest_write(4);
#endif
            } else {
                LIFT_PC_WAIT_SCOPE(4);
                while (!mem_semaphore->Signaled()) {
                    YIELD_ASC(vqid);
                }
                mem_semaphore->Decrement();
            }
            break;
        }
        case PM4ItOpcode::WaitRegMem: {
            T3157::Scope wait_scope(T3157::WaitRegMem);
            LIFT_PC_WAIT_SCOPE(4);
                const auto* wait_reg_mem = reinterpret_cast<const PM4CmdWaitRegMem*>(header);
            ASSERT(wait_reg_mem->engine.Value() == PM4CmdWaitRegMem::Engine::Me);
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
            if (wait_reg_mem->mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Memory &&
                !wait_reg_mem->Test(regs.reg_array)) {
                WaitPendingFenceFor(T8::GuestOffset(wait_reg_mem->Address()), u32(opcode));
            }
#endif
#if OVERLAP_TRACE
            const OverlapCpWait overlap_wait{
                wait_reg_mem->Test(regs.reg_array) ? OverlapCpWait::Clock::time_point{}
                                                  : OverlapCpWait::Clock::now(),
                false, false, true};
#endif
            while (!wait_reg_mem->Test(regs.reg_array)) {
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
                const bool is_mem = wait_reg_mem->mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Memory;
                g_c2_cp_wrm_addr.store(is_mem ? T8::GuestOffset(wait_reg_mem->Address<const void*>()) : 0ull, std::memory_order_relaxed);
                g_c2_cp_wrm_cur.store(is_mem ? *wait_reg_mem->Address<const uint32_t*>() : 0u, std::memory_order_relaxed);
                g_c2_cp_wrm_ref.store(wait_reg_mem->ref, std::memory_order_relaxed);
#endif
                YIELD_ASC(vqid);
            }
            break;
        }
        case PM4ItOpcode::ReleaseMem: {
            const auto* release_mem = reinterpret_cast<const PM4CmdReleaseMem*>(header);
            Candidate115::CheckDestination("RELEASE_MEM",release_mem->Address<VAddr>(),
                release_mem->data_sel.Value()==DataSelect::None ? 0 :
                release_mem->data_sel.Value()==DataSelect::GdsMemStore ? uint64_t(release_mem->num_dw)*4 :
                release_mem->data_sel.Value()==DataSelect::Data32Low ? 4 : 8);
            if (rasterizer) {
#ifdef T8_DRAW_PIPE
                rasterizer->DrainDrawPipe(u32(opcode));
#endif
                rasterizer->ProcessDownloadImages();
            }

            if (rasterizer && release_mem->data_sel.Value() != DataSelect::GdsMemStore) {
                const auto packet = *release_mem;
                const auto pipe_id = queue.pipe_id;
                auto* gpu_rasterizer = rasterizer;
                auto& scheduler = rasterizer->GetScheduler();
                    if (T8::Diag::Get(T8_DIAG_EOP)==T8_EOP_FINISH) {
                        auto done=std::make_shared<std::binary_semaphore>(0);
                        scheduler.DeferPriorityOperation([done]{done->release();});
                        rasterizer->Flush(); done->acquire(); { T8::Profile::FinishScope site{T8::Profile::FinishSite::Relmem}; rasterizer->Finish(); }
                        ++t419_eop_finishes;
                    }
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
                {   // Same rule as EOP: label at the CP, interrupt at the end of the GPU tick.
                    u64 data = 0;
                    u32 size = 0;
                    switch (packet.data_sel.Value()) {
                    case DataSelect::None: break;
                    case DataSelect::Data32Low: data = packet.DataDWord(); size = 4; break;
                    case DataSelect::Data64: data = packet.DataQWord(); size = 8; break;
                    case DataSelect::GpuClock64: data = GetGpuClock64(); size = 8; break;
                    case DataSelect::PerfCounter: data = GetGpuPerfCounter(); size = 8; break;
                    default: UNREACHABLE();
                    }
                    if (size) {
                        auto* address = packet.Address<void*>();
                        std::atomic_thread_fence(std::memory_order_release);
                        auto* memory = Core::Memory::Instance();
                        if (!memory->TryWriteBacking(address, &data, size))
                            std::memcpy(address, &data, size);
#ifdef ME1_OVERLAP_TRACE
                        lift_overlap_trace_guest_write(1);
#endif
                        if (lift_c2_note_translator_label) {
                            lift_c2_note_translator_label();
                        }
                        gpu_rasterizer->InvalidateMemory(T8::GuestOffset(address), size);
                    }
                }
#endif
                scheduler.DeferPriorityOperation([this, packet, pipe_id, gpu_rasterizer] {
#if !defined(LIFT_EARLYFLIP_C2) || !LIFT_EARLYFLIP_C2
                    u64 data = 0;
                    u32 size = 0;
                    switch (packet.data_sel.Value()) {
                    case DataSelect::None: break;
                    case DataSelect::Data32Low: data = packet.DataDWord(); size = 4; break;
                    case DataSelect::Data64: data = packet.DataQWord(); size = 8; break;
                    case DataSelect::GpuClock64: data = GetGpuClock64(); size = 8; break;
                    case DataSelect::PerfCounter: data = GetGpuPerfCounter(); size = 8; break;
                    default: UNREACHABLE();
                    }
                    if (size) {
                        auto* address = packet.Address<void*>();
                        auto* memory = Core::Memory::Instance();
                        if (!memory->TryWriteBacking(address, &data, size))
                            std::memcpy(address, &data, size);
#ifdef ME1_OVERLAP_TRACE
                        lift_overlap_trace_guest_write(1);
#endif
                        std::atomic_thread_fence(std::memory_order_release);
                        const auto offset = T8::GuestOffset(address);
                        SendCommand<false>([gpu_rasterizer, offset, size] {
                            gpu_rasterizer->InvalidateMemory(offset, size);
                        });
                    } else {
                        std::atomic_thread_fence(std::memory_order_release);
                    }
#endif
                    switch (packet.int_sel.Value()) {
                    case InterruptSelect::None: break;
                    case InterruptSelect::IrqUndocumented:
                    case InterruptSelect::IrqWhenWriteConfirm:
                        Platform::IrqC::Instance()->Signal(static_cast<Platform::InterruptId>(pipe_id));
                        break;
                    default: UNREACHABLE();
                    }
                });
                rasterizer->Flush();
            } else {
                if (rasterizer) {
                    auto earlier_done = std::make_shared<std::binary_semaphore>(0);
                    auto& scheduler = rasterizer->GetScheduler();
                    scheduler.DeferPriorityOperation([earlier_done] { earlier_done->release(); });
                    rasterizer->Flush();
                    earlier_done->acquire();
                    { T8::Profile::FinishScope site{T8::Profile::FinishSite::Relmem}; rasterizer->Finish(); }
                    t419_eop_finishes.fetch_add(1, std::memory_order_relaxed);
                }
            release_mem->SignalFence(
                [pipe_id = queue.pipe_id] {
                    Platform::IrqC::Instance()->Signal(static_cast<Platform::InterruptId>(pipe_id));
                },
                [this,r0_task=T2736::On()?T2736::current_task:nullptr,r0_stream=&acb](VAddr dst, u16 gds_index, u16 num_dwords) {
                    rasterizer->CopyBuffer(dst, gds_index, num_dwords * sizeof(u32), false, true);
#ifdef ME1_OVERLAP_TRACE
                    if (num_dwords > 0) lift_overlap_trace_guest_write(1);
#endif
                    const uint64_t args[]={dst,gds_index,num_dwords};
                    T2736::Emit(RV_GPU_RECORD,this,r0_task,r0_stream,0,nullptr,num_dwords,0,2,4,args,sizeof args);
                });
#ifdef ME1_OVERLAP_TRACE
                if (release_mem->data_sel.Value() != DataSelect::GdsMemStore) lift_overlap_trace_guest_write(1);
#endif
            }
            break;
        }
        case PM4ItOpcode::EventWrite: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
            me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
            me1_ue3_bp_active_on_barrier();
#endif
            // const auto* event = reinterpret_cast<const PM4CmdEventWrite*>(header);
            break;
        }
        default:
            UNREACHABLE_MSG("Unknown PM4 type 3 opcode {:#x} with count {}",
                            static_cast<u32>(opcode), header->type3.NumWords());
        }

        acb = NextPacket(acb, next_dw_off);

        if constexpr (!is_indirect) {
            *queue.read_addr += next_dw_off;
            *queue.read_addr %= queue.ring_size_dw;
        }
    }

    FIBER_EXIT;
}

Liverpool::CmdBuffer Liverpool::CopyCmdBuffers(std::span<const u32> dcb, std::span<const u32> ccb) {
    auto& queue = mapped_queues[GfxQueueId];
    ASSERT_MSG(queue.dcb_buffer.capacity() >= queue.dcb_buffer_offset + dcb.size(),
               "dcb copy buffer out of reserved space");
    ASSERT_MSG(queue.ccb_buffer.capacity() >= queue.ccb_buffer_offset + ccb.size(),
               "ccb copy buffer out of reserved space");

    queue.dcb_buffer.resize(
        std::max(queue.dcb_buffer.size(), queue.dcb_buffer_offset + dcb.size()));
    queue.ccb_buffer.resize(
        std::max(queue.ccb_buffer.size(), queue.ccb_buffer_offset + ccb.size()));

    const u32 prev_dcb_buffer_offset = queue.dcb_buffer_offset;
    const u32 prev_ccb_buffer_offset = queue.ccb_buffer_offset;
    if (!dcb.empty()) {
        std::memcpy(queue.dcb_buffer.data() + queue.dcb_buffer_offset, dcb.data(),
                    dcb.size_bytes());
        queue.dcb_buffer_offset += dcb.size();
        dcb = std::span<const u32>{queue.dcb_buffer.begin() + prev_dcb_buffer_offset,
                                   queue.dcb_buffer.begin() + queue.dcb_buffer_offset};
    }

    if (!ccb.empty()) {
        std::memcpy(queue.ccb_buffer.data() + queue.ccb_buffer_offset, ccb.data(),
                    ccb.size_bytes());
        queue.ccb_buffer_offset += ccb.size();
        ccb = std::span<const u32>{queue.ccb_buffer.begin() + prev_ccb_buffer_offset,
                                   queue.ccb_buffer.begin() + queue.ccb_buffer_offset};
    }

    return std::make_pair(dcb, ccb);
}

Liverpool::Task Liverpool::ProcessSubmitDone() { co_return; }

Liverpool::Task Liverpool::ProcessFifoTask(std::function<void()> fn) {
    if (fn) {
        fn();
    }
    co_return;
}

u64 Liverpool::SubmitFifoTask(std::function<void()> fn) {
    Task::Handle handle = ProcessFifoTask(std::move(fn)).Detach();
    auto& queue = mapped_queues[GfxQueueId];
    std::scoped_lock qlock{queue.m_access};
    std::scoped_lock slock{submit_mutex};
    queue.submits.emplace(handle);
    ++num_submits;
    const u64 ticket = ++cp_submit_requested;
    handle.promise().completion_ticket = ticket;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
    g_c2_cp_req.store(cp_submit_requested, std::memory_order_relaxed);
    g_c2_cp_nsub.store(num_submits.load(std::memory_order_relaxed), std::memory_order_relaxed);
#endif
    submit_cv.notify_all();
    return ticket;
}

#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
void Liverpool::SubmitFifoPrologue(std::function<void()> fn) {
    Task::Handle handle = ProcessFifoTask(std::move(fn)).Detach();
    auto& queue = mapped_queues[GfxQueueId];
    std::scoped_lock qlock{queue.m_access};
    std::scoped_lock slock{submit_mutex};
    queue.submits.emplace(handle);
    ++num_submits;
    submit_cv.notify_all();
}
#endif

u64 Liverpool::SubmitDone() {
    bool published = false;
    return SubmitOwnedGfx({}, published);
}

u64 Liverpool::SubmitOwnedGfx(std::span<const CmdBuffer> buffers, bool& published) {
#ifdef ME1_CP_DIFF_BENCH
    g_cp_ab_liverpool = this;
    if (g_cp_ab_capture_a.load(std::memory_order_acquire)) {
        CpAbSubmitBatch batch;
        batch.cmds.reserve(buffers.size());
        for (const auto& [dcb, ccb] : buffers) {
            CpAbCmdPair pair;
            pair.dcb.assign(dcb.begin(), dcb.end());
            pair.ccb.assign(ccb.begin(), ccb.end());
            batch.cmds.push_back(std::move(pair));
        }
        std::scoped_lock lk{g_cp_ab_mutex};
        if (g_cp_ab_capture_a.load(std::memory_order_relaxed)) {
            g_cp_ab_submits.push_back(std::move(batch));
        }
    }
#endif
    published = false;
    std::vector<Task::Handle> prepared;
    prepared.reserve(buffers.size()+1);
    size_t transferred = 0;
    try {
        for (const auto& [dcb, ccb] : buffers) prepared.push_back(ProcessGraphics(dcb, ccb).Detach());
        prepared.push_back(ProcessSubmitDone().Detach());
        auto& queue = mapped_queues[GfxQueueId];
        std::scoped_lock qlock{queue.m_access};
        std::scoped_lock slock{submit_mutex};
        try {
            for (auto handle : prepared) {
                queue.submits.emplace(handle); // Can fail after earlier handles were published.
                ++transferred; ++num_submits; published = true;
            }
        } catch (...) { submit_cv.notify_all(); throw; }
        const u64 ticket = ++cp_submit_requested;
#if ME1_ORBIS_RHI_B1_SHADOW
        {
            std::scoped_lock b1_lock{g_b1_map_mutex};
            for (const auto& [dcb, ccb] : buffers) {
                u64 dcb_guest = 0;
                if (auto it = g_b1_pending_guest_map.find(dcb.data()); it != g_b1_pending_guest_map.end()) {
                    dcb_guest = it->second;
                    g_b1_pending_guest_map.erase(it);
                }
                g_b1_dcb_map.insert_or_assign(dcb.data(), B1DcbInfo{dcb_guest, ticket});
                if (me1_orbis_b1_on_submit_ticket) {
                    me1_orbis_b1_on_submit_ticket(dcb_guest, ticket);
                }
            }
        }
#endif
#if ME1_G3_TRACE
        lift_g3_ticket = 0;
        if (lift_g3_copy) {
            lift_g3_ticket = ticket;
            G3(TICKET, ticket, lift_g3_copy, buffers.size(), 0, 0);
            std::scoped_lock lock{g3_tasks_mutex};
            for (const auto handle : prepared)
                g3_tasks.emplace(handle.address(), std::pair{ticket, handle == prepared.front()});
        }
#endif
        prepared.back().promise().completion_ticket = ticket;
        lift_r0v3_admit(ticket,prepared.size()); // Both admission locks still held; generation precedes RV_BIND.
        for(size_t i=0;i<prepared.size();++i){
            T2736::Emit(RV_BIND,this,prepared[i].address(),nullptr,ticket);
            if(i<buffers.size()){const auto& [d,c]=buffers[i];
                T2736::Emit(RV_BIND,this,prepared[i].address(),nullptr,ticket,d.data(),d.size(),0,0);
                if(!c.empty())T2736::Emit(RV_BIND,this,prepared[i].address(),nullptr,ticket,c.data(),c.size(),0,1);}}

        submit_cv.notify_all();
        return ticket;
    } catch (...) {
        for (size_t i=transferred;i<prepared.size();++i) prepared[i].destroy();
        throw;
    }
}

void Liverpool::SubmitGfx(std::span<const u32> dcb, std::span<const u32> ccb) {
#ifdef ME1_CP_DIFF_BENCH
    if (g_cp_ab_replay_sync) {
        const u32 prev_qid = curr_qid;
        curr_qid = GfxQueueId;
        auto task = ProcessGraphics(dcb, ccb);
        while (!task.handle.done()) {
            CP_RESUME(task.handle);
        }
        curr_qid = prev_qid;
        return;
    }
    g_cp_ab_liverpool = this;
    if (g_cp_ab_capture_a.load(std::memory_order_acquire)) {
        CpAbSubmitBatch batch;
        CpAbCmdPair pair;
        pair.dcb.assign(dcb.begin(), dcb.end());
        pair.ccb.assign(ccb.begin(), ccb.end());
        batch.cmds.push_back(std::move(pair));
        std::scoped_lock lk{g_cp_ab_mutex};
        if (g_cp_ab_capture_a.load(std::memory_order_relaxed)) {
            g_cp_ab_submits.push_back(std::move(batch));
        }
    }
#endif
    T3077::External(false);
    auto& queue = mapped_queues[GfxQueueId];

    if (EmulatorSettings.IsCopyGpuBuffers()) {
        std::tie(dcb, ccb) = CopyCmdBuffers(dcb, ccb);
    }

    auto task = ProcessGraphics(dcb, ccb);
    T2736::Emit(RV_EXTERNAL_ROOT,this,task.handle.address(),nullptr,0,dcb.data(),dcb.size(),0,0,0,dcb.data(),dcb.size_bytes());
    if(!ccb.empty())T2736::Emit(RV_EXTERNAL_ROOT,this,task.handle.address(),nullptr,0,ccb.data(),ccb.size(),0,1,0,ccb.data(),ccb.size_bytes());
    {
        std::scoped_lock lock{queue.m_access};
        std::scoped_lock lk{submit_mutex};
        queue.submits.emplace(task.handle);
        T2736::Emit(RV_BIND,this,task.handle.address());
        (void)task.Detach();
        ++num_submits;
        submit_cv.notify_all();
    }
}

void Liverpool::SubmitAsc(u32 gnm_vqid, std::span<const u32> acb) {
    T3077::External(true);
    ASSERT_MSG(gnm_vqid > 0 && gnm_vqid < NumTotalQueues, "Invalid virtual ASC queue index");
    auto& queue = mapped_queues[gnm_vqid];

    const auto vqid = gnm_vqid - 1;
    auto task = ProcessCompute(acb, vqid);
    T2736::Emit(RV_EXTERNAL_ROOT,this,task.handle.address(),nullptr,0,acb.data(),acb.size(),0,2,gnm_vqid,acb.data(),acb.size_bytes());
    {
        std::scoped_lock lock{queue.m_access};
        std::scoped_lock lk{submit_mutex};
        queue.submits.emplace(task.handle);
        T2736::Emit(RV_BIND,this,task.handle.address());
        (void)task.Detach();
        num_mapped_queues.store(std::max(num_mapped_queues.load(), gnm_vqid + 1),std::memory_order_release);
        ++num_submits;
        submit_cv.notify_all();
    }
}

} // namespace AmdGpu

#else
// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
#include <functional>
#include <mutex>
extern "C" {
void me1_l2_ec_act_set_cp_ready(uint32_t ready);
int me1_l2_ec_act_cp_has_slice(void);
int me1_l2_ec_act_cp_pop(uint64_t* out_frame_id, const uint32_t** out_words, uint32_t* out_dwords);
void me1_l2_ec_act_cp_done(uint64_t frame_id, uint32_t dwords);
}
namespace {
std::mutex g_l2_ec_wake_mu;
std::function<void()> g_l2_ec_wake_fn;
} // namespace
extern "C" void me1_l2_ec_act_wake_cp(void) {
    std::scoped_lock lk{g_l2_ec_wake_mu};
    if (g_l2_ec_wake_fn) {
        g_l2_ec_wake_fn();
    }
}
#endif

#include <boost/preprocessor/stringize.hpp>

#include "common/assert.h"
#include "common/debug.h"
#include "common/polyfill_thread.h"
#include "common/thread.h"
#include "core/debug_state.h"
#include "core/emulator_settings.h"
#include "core/libraries/kernel/process.h"
#include "core/libraries/videoout/driver.h"
#include "core/memory.h"
#include "core/platform.h"
#include "video_core/amdgpu/liverpool.h"
#include "video_core/amdgpu/pm4_cmds.h"
#include "video_core/renderdoc.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"

namespace Candidate115 {
static void CheckDestination(const char* kind, uint64_t addr, uint64_t bytes) {
    static std::array<std::atomic<uint64_t>,3> reported{};
    Destination(addr,bytes,[](uint64_t a,uint64_t n) {
        if(a<Core::Memory::ManagedMinimum || a>T8::guest_size || n>T8::guest_size-a) return false;
        const auto end=a+n;
        while(a<end) {
            uint64_t next=a;
            for(auto r:T8::mapped) if(r.begin<=a && r.end>next) next=r.end;
            if(next==a) return false;
            a=std::min(next,end);
        }
        return true;
    },[kind](uint64_t a,uint64_t n) {
        const size_t index=kind[0]=='E' ? 0 : kind[0]=='R' ? 1 : 2;
        if(reported[index].fetch_add(1)>=32) return; // exact first 32 per opcode; total remains counted
        Candidate115::Evidence("115 unmapped_destination kind=%s address=0x%llx bytes=%llu\n",kind,
                     (unsigned long long)a,(unsigned long long)n);
    });
}
}
namespace AmdGpu {

#if ME1_ORBIS_RHI_B1_SHADOW
/**
 * Updates g_b1_query_state on PM4 EventWrite:
 * 0 = no active ZPass query, 1 = active ZPass query, 2 = unknown/other query.
 * Flushes, syncs, and control/reset events leave the ZPass query state intact.
 */
static inline void b1_update_query_state(const PM4CmdEventWrite* event) {
    const auto etype = event->event_type.Value();
    const auto eidx = event->event_index.Value();
    if (etype == EventType::PixelPipeStatDump ||
        etype == EventType::ZpassDone ||
        eidx == EventIndex::ZpassDone) {
        if (g_b1_query_state == 0u) {
            g_b1_query_state = 1u;
        } else if (g_b1_query_state == 1u) {
            g_b1_query_state = 0u;
        }
        return;
    }
    switch (etype) {
    case EventType::SoVgtStreamoutFlush:
    case EventType::PixelPipeStatControl:
    case EventType::PixelPipeStatReset:
    case EventType::CacheFlushTs:
    case EventType::ContextDone:
    case EventType::CacheFlush:
    case EventType::CsPartialFlush:
    case EventType::VgtStreamoutSync:
    case EventType::VgtStreamoutReset:
    case EventType::EndOfPipeIncrDe:
    case EventType::EndOfPipeIbEnd:
    case EventType::RstPixCnt:
    case EventType::VsPartialFlush:
    case EventType::PsPartialFlush:
    case EventType::FlushHsOutput:
    case EventType::FlushLsOutput:
    case EventType::CacheFlushAndInvTsEvent:
    case EventType::CacheFlushAndInvEvent:
    case EventType::FlushEsOutput:
    case EventType::FlushGsOutput:
    case EventType::ResetVtxCnt:
    case EventType::VgtFlush:
    case EventType::ScSendDbVpz:
    case EventType::BottomOfPipeTs:
    case EventType::DbCacheFlushAndInv:
    case EventType::FlushAndInvDbDataTs:
    case EventType::FlushAndInvDbMeta:
    case EventType::FlushAndInvCbDataTs:
    case EventType::FlushAndInvCbMeta:
    case EventType::CsDone:
    case EventType::PsDone:
    case EventType::FlushAndInvCbPixelData:
        break;
    default:
        g_b1_query_state = 2u;
        break;
    }
}
#endif

static const char* dcb_task_name{"DCB_TASK"};
static const char* ccb_task_name{"CCB_TASK"};

#define MAX_NAMES 56
static_assert(Liverpool::NumComputeRings <= MAX_NAMES);

#define NAME_NUM(z, n, name) BOOST_PP_STRINGIZE(name) BOOST_PP_STRINGIZE(n),
#define NAME_ARRAY(name, num) {BOOST_PP_REPEAT(num, NAME_NUM, name)}

static const char* acb_task_name[] = NAME_ARRAY(ACB_TASK, MAX_NAMES);

#ifdef ME1_CP_DIFF_BENCH
} // namespace AmdGpu
#include <atomic>
#include <cstring>
#include <mutex>
#include <vector>
namespace AmdGpu {
namespace {
struct CpAbCmdPair {
    std::vector<u32> dcb;
    std::vector<u32> ccb;
};
struct CpAbSubmitBatch {
    std::vector<CpAbCmdPair> cmds;
};
struct CpAbGuestRange {
    uint64_t begin;
    uint64_t end;
    std::vector<u8> bytes;
};
Liverpool* g_cp_ab_liverpool = nullptr;
bool g_cp_ab_replay_sync = false;
std::atomic<bool> g_cp_ab_capture_a{false};
std::mutex g_cp_ab_mutex;
std::vector<CpAbSubmitBatch> g_cp_ab_submits;
std::vector<CpAbGuestRange> g_cp_ab_guest_ranges;
size_t g_cp_ab_guest_bytes = 0;
constexpr size_t kCpAbMaxGuestBytes = 64u * 1024u * 1024u;
AmdGpu::Regs g_cp_ab_snap_regs{};
std::array<CbDbExtent, NUM_COLOR_BUFFERS> g_cp_ab_snap_cb_extent{};
CbDbExtent g_cp_ab_snap_db_extent{};
AmdGpu::Regs g_cp_ab_post_regs{};
std::array<CbDbExtent, NUM_COLOR_BUFFERS> g_cp_ab_post_cb_extent{};
CbDbExtent g_cp_ab_post_db_extent{};

bool CpAbGuestMapped(uint64_t a, uint64_t n) {
    if (a < Core::Memory::ManagedMinimum || a > T8::guest_size || n > T8::guest_size - a) {
        return false;
    }
    const uint64_t end = a + n;
    while (a < end) {
        uint64_t next = a;
        for (auto r : T8::mapped) {
            if (r.begin <= a && r.end > next) next = r.end;
        }
        if (next == a) return false;
        a = std::min(next, end);
    }
    return true;
}
} // namespace

extern "C" void me1_cp_ab_record_guest_range(uint64_t addr, uint64_t size) {
    if (!g_cp_ab_capture_a.load(std::memory_order_acquire) || size == 0 || size > 16u * 1024u * 1024u) {
        return;
    }
    if (!CpAbGuestMapped(addr, size)) {
        return;
    }
    const uint64_t begin = addr;
    const uint64_t end = addr + size;
    std::scoped_lock lk{g_cp_ab_mutex};
    for (const auto& r : g_cp_ab_guest_ranges) {
        if (r.begin <= begin && r.end >= end) {
            return;
        }
    }
    if (g_cp_ab_guest_bytes + size > kCpAbMaxGuestBytes) {
        return;
    }
    CpAbGuestRange rec{};
    rec.begin = begin;
    rec.end = end;
    rec.bytes.resize(size);
    std::memcpy(rec.bytes.data(), T8::GuestCast<const void*>(begin), size);
    g_cp_ab_guest_bytes += size;
    g_cp_ab_guest_ranges.push_back(std::move(rec));
}

extern "C" void me1_cp_ab_set_capture_a(int enable) {
    std::scoped_lock lk{g_cp_ab_mutex};
    if (enable) {
        g_cp_ab_submits.clear();
        g_cp_ab_guest_ranges.clear();
        g_cp_ab_guest_bytes = 0;
        g_cp_ab_capture_a.store(true, std::memory_order_release);
    } else {
        g_cp_ab_capture_a.store(false, std::memory_order_release);
    }
}

extern "C" void me1_cp_ab_snapshot_regs(void) {
    if (!g_cp_ab_liverpool) return;
    g_cp_ab_snap_regs = g_cp_ab_liverpool->regs;
    g_cp_ab_snap_cb_extent = g_cp_ab_liverpool->last_cb_extent;
    g_cp_ab_snap_db_extent = g_cp_ab_liverpool->last_db_extent;
}

extern "C" void me1_cp_ab_save_post_regs(void) {
    if (!g_cp_ab_liverpool) return;
    g_cp_ab_post_regs = g_cp_ab_liverpool->regs;
    g_cp_ab_post_cb_extent = g_cp_ab_liverpool->last_cb_extent;
    g_cp_ab_post_db_extent = g_cp_ab_liverpool->last_db_extent;
}

extern "C" void me1_cp_ab_restore_post_regs(void) {
    if (!g_cp_ab_liverpool) return;
    g_cp_ab_liverpool->regs = g_cp_ab_post_regs;
    g_cp_ab_liverpool->last_cb_extent = g_cp_ab_post_cb_extent;
    g_cp_ab_liverpool->last_db_extent = g_cp_ab_post_db_extent;
}

extern "C" void me1_cp_ab_replay_a(void) {
    if (!g_cp_ab_liverpool) return;
    struct ReplayGuard {
        bool prev;
        explicit ReplayGuard(bool& flag) : prev(flag) { flag = true; }
        ~ReplayGuard() { g_cp_ab_replay_sync = prev; }
    } guard(g_cp_ab_replay_sync);
    g_cp_ab_liverpool->regs = g_cp_ab_snap_regs;
    g_cp_ab_liverpool->last_cb_extent = g_cp_ab_snap_cb_extent;
    g_cp_ab_liverpool->last_db_extent = g_cp_ab_snap_db_extent;
    for (const auto& batch : g_cp_ab_submits) {
        for (const auto& cmd : batch.cmds) {
            g_cp_ab_liverpool->SubmitGfx(cmd.dcb, cmd.ccb);
        }
        if (auto* rast = g_cp_ab_liverpool->GetRasterizer()) {
            rast->OnSubmit();
            rast->Flush();
        }
    }
}

extern "C" uint64_t me1_cp_ab_hash_submits(void) {
    uint64_t h = 14695981039346656037ULL;
    for (const auto& batch : g_cp_ab_submits) {
        for (const auto& cmd : batch.cmds) {
            for (u32 w : cmd.dcb) {
                h ^= w;
                h *= 1099511628211ULL;
            }
            for (u32 w : cmd.ccb) {
                h ^= w;
                h *= 1099511628211ULL;
            }
        }
    }
    return h;
}
#endif

#define YIELD(name)                                                                                \
    FIBER_EXIT;                                                                                    \
    { auto r0p_saved = T3018::Pause();                                                          \
    co_yield {};                                                                                   \
    T3018::Resume(r0p_saved); }                                                                                   \
    FIBER_ENTER(name);

#define YIELD_CE() YIELD(ccb_task_name)
#define YIELD_GFX() YIELD(dcb_task_name)
#define YIELD_ASC(id) YIELD(acb_task_name[id])

#define RESUME(task, name)                                                                         \
    FIBER_EXIT;                                                                                    \
    { auto r0p_parent = T3018::Pause();                                                         \
    T3018::Enter(r0p_parent.ticket,T2736::Id(task.handle.address()));                                                                        \
    { T8_CP_PROF_SCOPE(Liverpool_ProcessCeStep); task.handle.resume(); }                                                                          \
    T3018::Leave(); T3018::Resume(r0p_parent); }                                                                          \
    FIBER_ENTER(name);

#define RESUME_CE(task) RESUME(task, ccb_task_name)
#define RESUME_GFX(task) RESUME(task, dcb_task_name)
#define RESUME_ASC(task, id) RESUME(task, acb_task_name[id])

std::array<u8, 48_KB> Liverpool::ConstantEngine::constants_heap;

static std::span<const u32> NextPacket(std::span<const u32> span, size_t offset) {
    if (offset > span.size()) {
        LOG_ERROR(
            Lib_GnmDriver,
            ": packet length exceeds remaining submission size. Packet dword count={}, remaining "
            "submission dwords={}",
            offset, span.size());
        // Return empty subspan so check for next packet bails out
        return {};
    }

    return span.subspan(offset);
}

Liverpool::Liverpool() {
    num_counter_pairs = Libraries::Kernel::sceKernelIsNeoMode() ? 16 : 8;
    process_thread = std::jthread{std::bind_front(&Liverpool::Process, this)};
}

Liverpool::~Liverpool() {
    process_thread.request_stop();
    submit_cv.notify_all();
    process_thread.join();
    // Owners outlive Liverpool; destroy suspended graphics, CE and indirect tasks first.
    for(auto& queue : mapped_queues) {
        while(!queue.submits.empty()){queue.submits.front().destroy();queue.submits.pop();}
    }
}

void Liverpool::ProcessCommands() {
    T8_CP_PROF_SCOPE(Liverpool_ProcessCommands);
    if (num_commands.load(std::memory_order_relaxed) == 0) [[likely]] {
        return;
    }
    // Process incoming commands with high priority
    while (num_commands.load(std::memory_order_relaxed) != 0) {
        Common::UniqueFunction<void> callback{};
        {
            std::scoped_lock lk{submit_mutex};
            if (command_queue.empty()) {
                break;
            }
            callback = std::move(command_queue.front());
            command_queue.pop();
            --num_commands;
        }
        callback();
    }
}

void Liverpool::Process(std::stop_token stoken) {
#ifdef ME1_CP_DIFF_BENCH
    g_cp_ab_liverpool = this;
#endif
    Common::SetCurrentThreadName("shadPS4:GpuCommandProcessor");
    gpu_id = std::this_thread::get_id();
    T8::CpProf::BindCpThread();
#ifdef LIFT_PC_SAMPLER
    const CpSamplerRegistration cp_sampler_registration;
#endif

    bool capture_open = false;
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
    {
        std::scoped_lock lk{g_l2_ec_wake_mu};
        g_l2_ec_wake_fn = [this]() { submit_cv.notify_all(); };
    }
    me1_l2_ec_act_set_cp_ready(1);
#endif
    while (!stoken.stop_requested()) {
        {
            std::unique_lock lk{submit_mutex};
#if defined(T8_OCCLUSION_QUERY) && T8_OCCLUSION_QUERY
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
            while (!stoken.stop_requested() && !(num_commands || num_submits || submit_done || me1_l2_ec_act_cp_has_slice())) {
#else
            while (!stoken.stop_requested() && !(num_commands || num_submits || submit_done)) {
#endif
                if (rasterizer && T8::OcclusionQuery::HasPending(rasterizer->GetScheduler())) {
                    lk.unlock();
                    auto& sched = rasterizer->GetScheduler();
                    if (T8::OcclusionQuery::HasPendingInCurrentTick(sched)) {
                        rasterizer->Flush();
                    }
                    T8::OcclusionQuery::PollCompleted(sched);
                    lk.lock();
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
                    if (stoken.stop_requested() || num_commands || num_submits || submit_done || me1_l2_ec_act_cp_has_slice()) {
#else
                    if (stoken.stop_requested() || num_commands || num_submits || submit_done) {
#endif
                        break;
                    }
                    if (T8::OcclusionQuery::HasPending(sched)) {
                        LIFT_PC_WAIT_SCOPE(4);
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
                        submit_cv.wait_for(lk, std::chrono::microseconds(250), [this, &stoken] {
                            return num_commands || num_submits || submit_done ||
                                   stoken.stop_requested() || me1_l2_ec_act_cp_has_slice() != 0;
                        });
#else
                        submit_cv.wait_for(lk, std::chrono::milliseconds(5), [this, &stoken] {
                            return num_commands || num_submits || submit_done ||
                                   stoken.stop_requested();
                        });
#endif
                    }
                } else {
                    LIFT_PC_WAIT_SCOPE(4);
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
                    submit_cv.wait_for(lk, std::chrono::microseconds(250), [this, &stoken] {
                        return num_commands || num_submits || submit_done ||
                               stoken.stop_requested() || me1_l2_ec_act_cp_has_slice() != 0;
                    });
#else
                    Common::CondvarWait(
                        submit_cv, lk, stoken,
                        [this] { return num_commands || num_submits || submit_done; });
#endif
                }
            }
#else
            {
                LIFT_PC_WAIT_SCOPE(4);
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
                submit_cv.wait_for(lk, std::chrono::microseconds(250), [this, &stoken] {
                    return num_commands || num_submits || submit_done ||
                           stoken.stop_requested() || me1_l2_ec_act_cp_has_slice() != 0;
                });
#else
                Common::CondvarWait(submit_cv, lk, stoken,
                                    [this] { return num_commands || num_submits || submit_done; });
#endif
            }
#endif
            if (!stoken.stop_requested()) cp_processing = true;
        }
        if (stoken.stop_requested()) {
            break;
        }

#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
        {
            uint64_t ec_fid = 0;
            const uint32_t* ec_words = nullptr;
            uint32_t ec_dw = 0;
            while (num_submits.load(std::memory_order_acquire) == 0 && !stoken.stop_requested() &&
                   me1_l2_ec_act_cp_pop(&ec_fid, &ec_words, &ec_dw)) {
                const u32 prev_qid = curr_qid;
                curr_qid = GfxQueueId;
                if (!capture_open) { VideoCore::StartCapture(); capture_open = true; }
                auto task = ProcessGraphics(std::span<const u32>{ec_words, ec_dw}, {});
                while (!task.handle.done()) {
                    if (num_commands.load(std::memory_order_relaxed) != 0) [[unlikely]] {
                        ProcessCommands();
                    }
                    CP_RESUME(task.handle);
                }
                curr_qid = prev_qid;
                me1_l2_ec_act_cp_done(ec_fid, ec_dw);
            }
        }
#endif



        curr_qid = -1;

        while ((num_submits || num_commands) && !stoken.stop_requested()) {
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            g_c2_cp_nsub.store(num_submits.load(std::memory_order_relaxed), std::memory_order_relaxed);
            g_c2_cp_ncmd.store(num_commands.load(std::memory_order_relaxed), std::memory_order_relaxed);
            g_c2_cp_req.store(cp_submit_requested, std::memory_order_relaxed);
            g_c2_cp_comp.store(cp_submit_completed, std::memory_order_relaxed);
#endif
            T8::Profile::Scope cp_iter_scope{T8::Profile::cp_wall_ns};
            if (num_commands.load(std::memory_order_relaxed) != 0) [[unlikely]] {
                ProcessCommands();
            }
#if defined(T8_OCCLUSION_QUERY) && T8_OCCLUSION_QUERY
            if (rasterizer) {
                T8::OcclusionQuery::PollCompleted(rasterizer->GetScheduler());
            }
#endif
            if (num_submits.load(std::memory_order_acquire) == 0) {
                continue;
            }

            curr_qid = (curr_qid + 1) % num_mapped_queues.load(std::memory_order_acquire);

            auto& queue = mapped_queues[curr_qid];

            Task::Handle task{};
            {
                std::scoped_lock lock{queue.m_access};
                if (queue.submits.empty()) {
                    continue;
                }
                task = queue.submits.front();
            }
            if (!capture_open) { VideoCore::StartCapture(); capture_open = true; }
            T3018::Leave(); // Close before r0p_ticket mutates the profiling context.
            T3018::Enter(r0p_ticket(T2736::Id(task.address())),T2736::Id(task.address()));
            CP_RESUME(task);
            T3018::Leave();

            if (task.done()) {
                const u64 completed_ticket = task.promise().completion_ticket;
                task.destroy(); // Nested CE/indirect consumers precede their FIFO marker.
                if (completed_ticket) {
#ifdef T8_DRAIN_TEST
                    if(const char* delay=std::getenv("T8_CP_TAIL_DELAY_MS")) {
                        const auto ms=std::min<unsigned long>(std::strtoul(delay,nullptr,10),2000);
                        std::fprintf(stderr,"T8_CP_TAIL_BEGIN delay_ms=%lu ticket=%llu\n",ms,(unsigned long long)completed_ticket);
                        std::this_thread::sleep_for(std::chrono::milliseconds(ms));
                    }
#endif
                    VideoCore::EndCapture(); capture_open = false;
                    if (rasterizer) {
#ifdef T8_DRAW_PIPE
                        rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonSubmissionEnd);
#ifdef T8_DRAW_PIPE_EOS
                        ClearPendingEosFences();
#endif
#endif
                        {T3157::Scope scope(T3157::OnSubmit,0,257,0,completed_ticket);rasterizer->OnSubmit();} {T3157::Scope scope(T3157::Flush,0,257,0,completed_ticket);rasterizer->Flush();}
                    }
#if ME1_ORBIS_RHI_B1_SHADOW
                    if (g_b1_active_ticket && me1_orbis_b1_cp_end) {
                        const u64 last_gpu_tick = g_b1_last_gpu_use
                            ? g_b1_last_gpu_use
                            : (rasterizer ? rasterizer->GetScheduler().CurrentTick() : 0ULL);
                        me1_orbis_b1_cp_end(g_b1_active_dcb_guest, completed_ticket, last_gpu_tick);
                    }
                    g_b1_active_ticket = 0;
                    g_b1_active_dcb_guest = 0;
                    g_b1_last_gpu_use = 0;
#endif
                }

                std::scoped_lock lock{queue.m_access};
                queue.submits.pop();

                std::scoped_lock lock2{submit_mutex};
                if (completed_ticket) cp_submit_completed = completed_ticket;
                --num_submits;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
                g_c2_cp_comp.store(cp_submit_completed, std::memory_order_relaxed);
                g_c2_cp_nsub.store(num_submits.load(std::memory_order_relaxed), std::memory_order_relaxed);
#endif
                submit_cv.notify_all();
            }
        }

        Platform::IrqC::Instance()->Signal(Platform::InterruptId::GpuIdle);
        {
            std::scoped_lock lk{submit_mutex};
            cp_processing = false;
            submit_cv.notify_all();
        }
    }
    {
        std::scoped_lock lk{submit_mutex};
        cp_processing = false;
        cp_stopped = true;
        submit_cv.notify_all();
    }
#if defined(ME1_L2_EARLY_CONSUME_ACTIVE) && ME1_L2_EARLY_CONSUME_ACTIVE
    me1_l2_ec_act_set_cp_ready(0);
    {
        std::scoped_lock lk{g_l2_ec_wake_mu};
        g_l2_ec_wake_fn = nullptr;
    }
#endif
}

#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
void Liverpool::NotePendingFence(VAddr addr, u64 pkt) {
    if (pkt == 0) {
        return;
    }
    if (pkt > last_eos_pkt) {
        last_eos_pkt = pkt;
    }
    if (!rasterizer || pending_eos_overflow) {
        return;
    }
    u32 write_idx = 0;
    bool found = false;
    for (u32 i = 0; i < pending_eos_count; ++i) {
        const auto& e = pending_eos_fences[i];
        if (rasterizer->ReachedPipePacket(e.pkt)) {
            continue;
        }
        if (e.addr == addr) {
            pending_eos_fences[write_idx++] = {addr, pkt};
            found = true;
        } else {
            pending_eos_fences[write_idx++] = e;
        }
    }
    pending_eos_count = write_idx;
    if (!found) {
        if (pending_eos_count < pending_eos_fences.size()) {
            pending_eos_fences[pending_eos_count++] = {addr, pkt};
        } else {
            pending_eos_overflow = true;
        }
    }
}

void Liverpool::WaitPendingFenceFor(VAddr addr, u32 opcode) {
    if (!rasterizer || (!pending_eos_overflow && pending_eos_count == 0)) {
        return;
    }
    if (pending_eos_overflow) {
#if OVERLAP_TRACE
        const OverlapCpWait overlap_wait{OverlapCpWait::Clock::now(), false, true};
#endif
        rasterizer->WaitForPipePacket(last_eos_pkt, opcode);
        ClearPendingEosFences();
        return;
    }
    for (u32 i = 0; i < pending_eos_count; ++i) {
        const auto& e = pending_eos_fences[i];
        if (e.addr == addr) {
            if (!rasterizer->ReachedPipePacket(e.pkt)) {
#if OVERLAP_TRACE
                const OverlapCpWait overlap_wait{OverlapCpWait::Clock::now(), false, true};
#endif
                rasterizer->WaitForPipePacket(e.pkt, opcode);
            }
            pending_eos_fences[i] = pending_eos_fences[--pending_eos_count];
            return;
        }
    }
}
#endif

Liverpool::Task Liverpool::ProcessCeUpdate(std::span<const u32> ccb) {
    FIBER_ENTER(ccb_task_name);

    while (!ccb.empty()) {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
        T3018::Packet r0p_packet(1,*ccb.data());
#endif
        if (num_commands.load(std::memory_order_relaxed) != 0) [[unlikely]] {
            ProcessCommands();
        }

        const auto* header = reinterpret_cast<const PM4Header*>(ccb.data());
        const u32 type = header->type;
        if (type != 3) {
            // No other types of packets were spotted so far
            UNREACHABLE_MSG("Invalid PM4 type {}", type);
        }

        const PM4ItOpcode opcode = header->type3.opcode;
        const auto* it_body = reinterpret_cast<const u32*>(header) + 1;
        switch (opcode) {
        case PM4ItOpcode::Nop: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
            const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
            if (nop->header.count.Value() >= 2 && nop->data_block[0] == 0x55453342u) {
                const uint32_t packed = nop->data_block[2];
                const uint32_t slot_idx =
                    (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                me1_ue3_bp_shadow_on_token(nop->data_block[1], (packed >> 16) & 0xFFFFu,
                                           packed & 0xFFFFu, slot_idx);
            }
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
            const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
            if (nop->header.count.Value() >= 2 && nop->data_block[0] == 0x55453342u) {
                const uint32_t w1 = nop->data_block[1];
                const uint32_t packed = nop->data_block[2];
                const uint32_t slot_idx =
                    (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                me1_ue3_bp_active_on_token((w1 >> 28) & 0xFu, w1 & 0x0FFFFFFFu,
                                           (packed >> 16) & 0xFFFFu, packed & 0xFFFFu, slot_idx,
                                           0ULL);
            }
#endif
            // const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
            break;
        }
        case PM4ItOpcode::WriteConstRam: {
            const auto* write_const = reinterpret_cast<const PM4WriteConstRam*>(header);
            memcpy(cblock.constants_heap.data() + write_const->Offset(), &write_const->data,
                   write_const->Size());
            break;
        }
        case PM4ItOpcode::DumpConstRam: {
#ifdef T8_DRAW_PIPE
            if (rasterizer) {
                rasterizer->DrainDrawPipe(Vulkan::DrawPipe::ReasonConstRam);
            }
#endif
            const auto* dump_const = reinterpret_cast<const PM4DumpConstRam*>(header);
            memcpy(dump_const->Address<void*>(),
                   cblock.constants_heap.data() + dump_const->Offset(), dump_const->Size());
            break;
        }
        case PM4ItOpcode::IncrementCeCounter: {
            ++cblock.ce_count;
            break;
        }
        case PM4ItOpcode::WaitOnDeCounterDiff: {
            const auto diff = it_body[0];
            while ((cblock.de_count - cblock.ce_count) >= diff) {
                YIELD_CE();
            }
            break;
        }
        case PM4ItOpcode::IndirectBufferConst: {
            const auto* indirect_buffer = reinterpret_cast<const PM4CmdIndirectBuffer*>(header);
#ifdef ME1_CP_DIFF_BENCH
            if (g_cp_ab_capture_a.load(std::memory_order_relaxed)) {
                me1_cp_ab_record_guest_range(
                    reinterpret_cast<uint64_t>(indirect_buffer->Address<const u32>()),
                    uint64_t(indirect_buffer->ib_size) * sizeof(u32));
            }
#endif
            auto task =
                ProcessCeUpdate({indirect_buffer->Address<const u32>(), indirect_buffer->ib_size});
            RESUME_CE(task);

            while (!task.handle.done()) {
                YIELD_CE();
                RESUME_CE(task);
            }
            break;
        }
        default:
            const u32 count = header->type3.NumWords();
            UNREACHABLE_MSG("Unknown PM4 type 3 opcode {:#x} with count {}",
                            static_cast<u32>(opcode), count);
        }
        ccb = NextPacket(ccb, header->type3.NumWords() + 1);
    }

    FIBER_EXIT;
}

#if defined(ME1_F1_SH_GEN) || defined(ME1_F1_SH_GEN_VERIFY)
namespace {
constexpr bool IsGraphicsShaderUserDataOnly(u32 reg_offset, u32 num_words) noexcept {
    if (num_words == 0) {
        return false;
    }
    const u32 end = reg_offset + num_words;
    if (end < reg_offset) {
        return false;
    }
    constexpr u32 kUdOffsetInProgram = offsetof(AmdGpu::ShaderProgram, user_data) / sizeof(u32);
    constexpr u32 kUdWords = AmdGpu::NUM_USER_DATA;
    constexpr std::array<u32, 6> kStageBases = {
        static_cast<u32>(offsetof(AmdGpu::Regs, ps_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
        static_cast<u32>(offsetof(AmdGpu::Regs, vs_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
        static_cast<u32>(offsetof(AmdGpu::Regs, gs_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
        static_cast<u32>(offsetof(AmdGpu::Regs, es_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
        static_cast<u32>(offsetof(AmdGpu::Regs, hs_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
        static_cast<u32>(offsetof(AmdGpu::Regs, ls_program) / sizeof(u32) -
                         AmdGpu::Regs::ShRegWordOffset),
    };
    for (const u32 base : kStageBases) {
        const u32 ud_start = base + kUdOffsetInProgram;
        const u32 ud_end = ud_start + kUdWords;
        if (reg_offset >= ud_start && end <= ud_end) {
            return true;
        }
    }
    return false;
}
} // namespace
#endif

#ifdef ME1_F1_DYN_DIRTY
namespace {
constexpr u32 kDynDirtyViewportScissor = 1u << 0;
constexpr u32 kDynDirtyDepthStencil = 1u << 1;
constexpr u32 kDynDirtyBlend = 1u << 2;
constexpr u32 kDynDirtyRasterizer = 1u << 3;
constexpr u32 kDynDirtyOther = 1u << 4;
constexpr u32 kDynDirtyAll = 0x1Fu;

constexpr u32 kCtxDynTableBase = AmdGpu::Regs::ContextRegWordOffset;
constexpr u32 kCtxDynTableSize = 1024u;

constexpr std::array<u8, kCtxDynTableSize> kCtxDynGroupMask = []() {
    std::array<u8, kCtxDynTableSize> table{};
    const auto mark = [&](u32 byte_offset, u32 byte_size, u8 group_bits) {
        const u32 word_begin = byte_offset / sizeof(u32);
        const u32 word_count = (byte_size + sizeof(u32) - 1) / sizeof(u32);
        for (u32 i = 0; i < word_count; ++i) {
            const u32 addr = word_begin + i;
            if (addr >= kCtxDynTableBase && addr < kCtxDynTableBase + kCtxDynTableSize) {
                table[addr - kCtxDynTableBase] |= group_bits;
            }
        }
    };
    using R = AmdGpu::Regs;
    mark(offsetof(R, screen_scissor), sizeof(R::screen_scissor), kDynDirtyViewportScissor);
    mark(offsetof(R, window_offset), sizeof(R::window_offset), kDynDirtyViewportScissor);
    mark(offsetof(R, window_scissor), sizeof(R::window_scissor), kDynDirtyViewportScissor);
    mark(offsetof(R, generic_scissor), sizeof(R::generic_scissor), kDynDirtyViewportScissor);
    mark(offsetof(R, viewport_scissors), sizeof(R::viewport_scissors), kDynDirtyViewportScissor);
    mark(offsetof(R, viewport_depths), sizeof(R::viewport_depths), kDynDirtyViewportScissor);
    mark(offsetof(R, viewports), sizeof(R::viewports), kDynDirtyViewportScissor);
    mark(offsetof(R, clipper_control), sizeof(R::clipper_control),
         kDynDirtyViewportScissor | kDynDirtyOther);
    mark(offsetof(R, polygon_control), sizeof(R::polygon_control),
         kDynDirtyViewportScissor | kDynDirtyDepthStencil | kDynDirtyOther);
    mark(offsetof(R, viewport_control), sizeof(R::viewport_control), kDynDirtyViewportScissor);
    mark(offsetof(R, mode_control), sizeof(R::mode_control), kDynDirtyViewportScissor);
    mark(offsetof(R, depth_render_control), sizeof(R::depth_render_control), kDynDirtyDepthStencil);
    mark(offsetof(R, depth_bounds_min), sizeof(R::depth_bounds_min), kDynDirtyDepthStencil);
    mark(offsetof(R, depth_bounds_max), sizeof(R::depth_bounds_max), kDynDirtyDepthStencil);
    mark(offsetof(R, depth_buffer), sizeof(R::depth_buffer), kDynDirtyDepthStencil);
    mark(offsetof(R, stencil_control), sizeof(R::stencil_control), kDynDirtyDepthStencil);
    mark(offsetof(R, stencil_ref_front), sizeof(R::stencil_ref_front), kDynDirtyDepthStencil);
    mark(offsetof(R, stencil_ref_back), sizeof(R::stencil_ref_back), kDynDirtyDepthStencil);
    mark(offsetof(R, depth_control), sizeof(R::depth_control), kDynDirtyDepthStencil);
    mark(offsetof(R, poly_offset), sizeof(R::poly_offset), kDynDirtyDepthStencil);
    mark(offsetof(R, blend_constants), sizeof(R::blend_constants), kDynDirtyBlend);
    mark(offsetof(R, line_control), sizeof(R::line_control), kDynDirtyRasterizer);
    mark(offsetof(R, primitive_restart_index), sizeof(R::primitive_restart_index), kDynDirtyOther);
    mark(offsetof(R, enable_primitive_restart), sizeof(R::enable_primitive_restart),
         kDynDirtyOther);
    return table;
}();

std::atomic<u32> g_f1_dyn_dirty{kDynDirtyAll};

void MarkDynDirtyContextRange(u32 reg_addr, u32 num_words) noexcept {
    if (num_words == 0) {
        return;
    }
    if (reg_addr < kCtxDynTableBase ||
        reg_addr + num_words > kCtxDynTableBase + kCtxDynTableSize) {
        g_f1_dyn_dirty.store(kDynDirtyAll, std::memory_order_relaxed);
        return;
    }
    u32 mask = 0;
    const u32 base = reg_addr - kCtxDynTableBase;
    for (u32 i = 0; i < num_words; ++i) {
        mask |= kCtxDynGroupMask[base + i];
    }
    if (mask != 0) {
        g_f1_dyn_dirty.fetch_or(mask, std::memory_order_relaxed);
    }
}

void MarkDynDirtyUconfigRange(u32 reg_addr, u32 num_words) noexcept {
    if (num_words == 0) {
        return;
    }
    constexpr u32 kPrimTypeAddr = offsetof(AmdGpu::Regs, primitive_type) / sizeof(u32);
    if (reg_addr <= kPrimTypeAddr && reg_addr + num_words > kPrimTypeAddr) {
        g_f1_dyn_dirty.fetch_or(kDynDirtyViewportScissor | kDynDirtyOther,
                                std::memory_order_relaxed);
    }
}
} // namespace

extern "C" {
u32 Me1F1DynDirtyGet() noexcept {
    return g_f1_dyn_dirty.load(std::memory_order_relaxed);
}
void Me1F1DynDirtyClear(u32 mask) noexcept {
    g_f1_dyn_dirty.fetch_and(~mask, std::memory_order_relaxed);
}
void Me1F1DynDirtyMarkAll() noexcept {
    g_f1_dyn_dirty.store(kDynDirtyAll, std::memory_order_relaxed);
}
}
#endif

Liverpool::Task Liverpool::ProcessGraphics(std::span<const u32> dcb, std::span<const u32> ccb) {
    FIBER_ENTER(dcb_task_name);
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
    const uint64_t ue3_bp_dcb_base = reinterpret_cast<uintptr_t>(dcb.data());
#endif

    cblock.Reset();
#ifdef ME1_F1_DYN_DIRTY
    Me1F1DynDirtyMarkAll();
#endif

    // TODO: potentially, ASCs also can depend on CE and in this case the
    // CE task should be moved into more global scope
    Task ce_task{};

    if (!ccb.empty()) {
        // In case of CCB provided kick off CE asap to have the constant heap ready to use
        ce_task = ProcessCeUpdate(ccb);
        RESUME_GFX(ce_task);
    }
    const bool host_markers_enabled = rasterizer && EmulatorSettings.IsVkHostMarkersEnabled();
    const bool guest_markers_enabled = rasterizer && EmulatorSettings.IsVkGuestMarkersEnabled();

    const auto base_addr = reinterpret_cast<uintptr_t>(dcb.data());
#if ME1_ORBIS_RHI_B1_SHADOW
    {
        B1DcbInfo info{};
        bool found = false;
        {
            std::scoped_lock lk{g_b1_map_mutex};
            if (auto it = g_b1_dcb_map.find(dcb.data()); it != g_b1_dcb_map.end()) {
                info = it->second;
                g_b1_dcb_map.erase(it);
                found = true;
            }
        }
        if (found) {
            g_b1_active_dcb_guest = info.dcb_guest;
            g_b1_active_ticket = info.ticket;
            g_b1_ib_depth = 0;
            g_b1_pred_active = 0;
            g_b1_query_state = 0;
            g_b1_last_gpu_use = 0;
            u64 completed_gpu_tick = 0;
            if (rasterizer) {
                if (auto* sem = rasterizer->GetScheduler().GetMasterSemaphore()) {
                    sem->Refresh();
                    completed_gpu_tick = sem->KnownGpuTick();
                }
            }
            if (me1_orbis_b1_cp_begin) {
                me1_orbis_b1_cp_begin(g_b1_active_dcb_guest, g_b1_active_ticket, completed_gpu_tick);
            }
        }
    }
    uintptr_t b1_cond_exec_end = 0;
#endif
    while (!dcb.empty()) {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
        T3018::Packet r0p_packet(0,*dcb.data());
#endif
        if (num_commands.load(std::memory_order_relaxed) != 0) [[unlikely]] {
            ProcessCommands();
        }

        const auto* header = reinterpret_cast<const PM4Header*>(dcb.data());
        const u32 type = header->type;

        switch (type) {
        default:
            UNREACHABLE_MSG("Wrong PM4 type {}", type);
            break;
        case 0:
            UNREACHABLE_MSG("Unimplemented PM4 type 0, base reg: {}, size: {}",
                            header->type0.base.Value(), header->type0.NumWords());
            break;
        case 2:
            // Type-2 packet are used for padding purposes
            dcb = NextPacket(dcb, 1);
            continue;
        case 3:
            const u32 count = header->type3.NumWords();
            const PM4ItOpcode opcode = header->type3.opcode;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
            g_c2_cp_last_op.store(static_cast<uint32_t>(opcode), std::memory_order_relaxed);
#endif
            switch (opcode) {
            case PM4ItOpcode::Nop: {
                const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
                if (nop->header.count.Value() == 0) {
                    break;
                }

                switch (nop->data_block[0]) {
                case PM4CmdNop::PayloadType::PatchedFlip: {
                    // There is no evidence that GPU CP drives flip events by parsing
                    // special NOP packets. For convenience lets assume that it does.
                    Platform::IrqC::Instance()->Signal(Platform::InterruptId::GfxFlip);
                    break;
                }
                case PM4CmdNop::PayloadType::DebugMarkerPush: {
                    if (guest_markers_enabled) {
                        const auto marker_sz = nop->header.count.Value() * 2;
                        const std::string_view label{
                            reinterpret_cast<const char*>(&nop->data_block[1]), marker_sz};
                        rasterizer->ScopeMarkerBegin(label, true);
                    }
                    break;
                }
                case PM4CmdNop::PayloadType::DebugColorMarkerPush: {
                    if (guest_markers_enabled) {
                        const auto marker_sz = nop->header.count.Value() * 2;
                        const std::string_view label{
                            reinterpret_cast<const char*>(&nop->data_block[1]), marker_sz};
                        const u32 color = *reinterpret_cast<const u32*>(
                            reinterpret_cast<const u8*>(&nop->data_block[1]) + marker_sz);
                        rasterizer->ScopedMarkerInsertColor(label, color, true);
                    }
                    break;
                }
                case PM4CmdNop::PayloadType::DebugMarkerPop: {
                    if (guest_markers_enabled) {
                        rasterizer->ScopeMarkerEnd(true);
                    }
                    break;
                }
                default:
#if ME1_NATIVE_PASS_DCB_TOKEN && NATIVE_PASS_CORE_ENABLED
                    if (nop->header.count.Value() >= 2 &&
                        nop->data_block[0] == 0x4E504153u) {
                        me1_native_pass_on_dcb_token(rasterizer, nop->data_block[1],
                                                     nop->data_block[2]);
                    }
#endif
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                    if (nop->header.count.Value() >= 2 &&
                        nop->data_block[0] == 0x55453342u) {
                        const uint32_t packed = nop->data_block[2];
                        const uint32_t slot_idx =
                            (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                        me1_ue3_bp_shadow_on_token(nop->data_block[1], (packed >> 16) & 0xFFFFu,
                                                   packed & 0xFFFFu, slot_idx);
                    }
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                    if (nop->header.count.Value() >= 2 &&
                        nop->data_block[0] == 0x55453342u) {
                        const uint32_t w1 = nop->data_block[1];
                        const uint32_t packed = nop->data_block[2];
                        const uint32_t slot_idx =
                            (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                        me1_ue3_bp_active_on_token((w1 >> 28) & 0xFu, w1 & 0x0FFFFFFFu,
                                                   (packed >> 16) & 0xFFFFu, packed & 0xFFFFu,
                                                   slot_idx, ue3_bp_dcb_base);
                    }
#endif
#if defined(ME1_UE3_NATIVE_DEPTH_PASS) && ME1_UE3_NATIVE_DEPTH_PASS
                    if (nop->header.count.Value() >= 2 &&
                        nop->data_block[0] == 0x55453344u) {
                        me1_ue3_native_depth_on_dcb_token(rasterizer, nop->data_block[1],
                                                          nop->data_block[2]);
                    }
#endif
                    if (nop->header.count.Value() >= 2 &&
                        nop->data_block[0] == 0x5545334Fu &&
                        me1_ue3_native_occl_on_dcb_token) {
                        me1_ue3_native_occl_on_dcb_token(rasterizer, nop->data_block[1],
                                                         nop->data_block[2]);
                    }
                    break;
                }
                break;
            }
            case PM4ItOpcode::ContextControl: {
                break;
            }
            case PM4ItOpcode::ClearState: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
                OnPm4ClearState();
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
#ifdef ME1_ORBIS_RHI_P1B_STAGES_MEMO
                orbis_rhi_p1b_stg_bump_epoch();
#endif
                pipe_dirty.Clear();
                pipe_dirty.reset = true;
#ifdef ME1_F1_DYN_DIRTY
                Me1F1DynDirtyMarkAll();
#endif
                break;
            }
            case PM4ItOpcode::SetConfigReg: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
                const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
                const auto reg_addr = Regs::ConfigRegWordOffset + set_data->reg_offset;
                const auto* payload = reinterpret_cast<const u32*>(header + 2);
                std::memcpy(&regs.reg_array[reg_addr], payload, (count - 1) * sizeof(u32));
#ifdef T8_DRAW_PIPE
                pipe_dirty.Mark(reg_addr, count - 1);
#endif
                break;
            }
            case PM4ItOpcode::SetContextReg: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
                const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
                const auto reg_addr = Regs::ContextRegWordOffset + set_data->reg_offset;
                const auto* payload = reinterpret_cast<const u32*>(header + 2);

#ifdef LIFT_PC_SAMPLER
                if (Regs::ContextRegAffectsGraphicsPipeline(reg_addr, count - 1)) {
                    ctx_writes.fetch_add(1, std::memory_order_relaxed);
                    if (std::memcmp(&regs.reg_array[reg_addr], payload, (count - 1) * sizeof(u32)) == 0) {
                        ctx_same_bytes.fetch_add(1, std::memory_order_relaxed);
                    }
                }
#endif
#ifdef ME1_F1_SH_GEN
                if (std::memcmp(&regs.reg_array[reg_addr], payload, (count - 1) * sizeof(u32)) != 0) {
#endif
#ifdef ME1_F1_DYN_DIRTY
                if (std::memcmp(&regs.reg_array[reg_addr], payload, (count - 1) * sizeof(u32)) != 0) {
                    MarkDynDirtyContextRange(reg_addr, count - 1);
                }
#endif
                std::memcpy(&regs.reg_array[reg_addr], payload, (count - 1) * sizeof(u32));
                OnPm4SetContextReg(set_data->reg_offset, count - 1);
                pipe_dirty.Mark(reg_addr, count - 1);
#ifdef ME1_F1_SH_GEN
                }
#endif

                // In the case of HW, render target memory has alignment as color block operates on
                // tiles. There is no information of actual resource extents stored in CB context
                // regs, so any deduction of it from slices/pitch will lead to a larger surface
                // created. The same applies to the depth targets. Fortunately, the guest always
                // sends a trailing NOP packet right after the context regs setup, so we can use the
                // heuristic below and extract the hint to determine actual resource dims.

                switch (reg_addr) {
                case ContextRegs::CbColor0Base:
                case ContextRegs::CbColor1Base:
                case ContextRegs::CbColor2Base:
                case ContextRegs::CbColor3Base:
                case ContextRegs::CbColor4Base:
                case ContextRegs::CbColor5Base:
                case ContextRegs::CbColor6Base:
                case ContextRegs::CbColor7Base: {
                    const auto col_buf_id = (reg_addr - ContextRegs::CbColor0Base) /
                                            (ContextRegs::CbColor1Base - ContextRegs::CbColor0Base);
                    ASSERT(col_buf_id < NUM_COLOR_BUFFERS);

                    const auto nop_offset = header->type3.count;
                    if (nop_offset == 0x0e || nop_offset == 0x0d || nop_offset == 0x0b) {
                        ASSERT_MSG(payload[nop_offset] == 0xc0001000,
                                   "NOP hint is missing in CB setup sequence");
                        last_cb_extent[col_buf_id].raw = payload[nop_offset + 1];
                    } else {
                        last_cb_extent[col_buf_id].raw = 0;
                    }
                    break;
                }
                case ContextRegs::CbColor0Cmask:
                case ContextRegs::CbColor1Cmask:
                case ContextRegs::CbColor2Cmask:
                case ContextRegs::CbColor3Cmask:
                case ContextRegs::CbColor4Cmask:
                case ContextRegs::CbColor5Cmask:
                case ContextRegs::CbColor6Cmask:
                case ContextRegs::CbColor7Cmask: {
                    const auto col_buf_id =
                        (reg_addr - ContextRegs::CbColor0Cmask) /
                        (ContextRegs::CbColor1Cmask - ContextRegs::CbColor0Cmask);
                    ASSERT(col_buf_id < NUM_COLOR_BUFFERS);

                    const auto nop_offset = header->type3.count;
                    if (nop_offset == 0x04) {
                        ASSERT_MSG(payload[nop_offset] == 0xc0001000,
                                   "NOP hint is missing in CB setup sequence");
                        last_cb_extent[col_buf_id].raw = payload[nop_offset + 1];
                    }
                    break;
                }
                case ContextRegs::DbZInfo: {
                    if (header->type3.count == 8) {
                        ASSERT_MSG(payload[20] == 0xc0001000,
                                   "NOP hint is missing in DB setup sequence");
                        last_db_extent.raw = payload[21];
                    } else {
                        last_db_extent.raw = 0;
                    }
                    break;
                }
                default:
                    break;
                }
                break;
            }
            case PM4ItOpcode::SetShReg: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
                const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
                const auto set_size = (count - 1) * sizeof(u32);

                if (set_data->reg_offset >= 0x200 &&
                    set_data->reg_offset <= (0x200 + sizeof(ComputeProgram) / 4)) {
                    ASSERT(set_size <= sizeof(ComputeProgram));
                    auto* addr = reinterpret_cast<u32*>(&mapped_queues[GfxQueueId].cs_state) +
                                 (set_data->reg_offset - 0x200);
                    std::memcpy(addr, header + 2, set_size);
                } else {
#ifdef LIFT_PC_SAMPLER
                    if (set_size != 0) {
                        sh_writes.fetch_add(1, std::memory_order_relaxed);
                        if (std::memcmp(&regs.reg_array[Regs::ShRegWordOffset + set_data->reg_offset],
                                        header + 2, set_size) == 0) {
                            sh_same_bytes.fetch_add(1, std::memory_order_relaxed);
                        }
                    }
#endif
#ifdef ME1_F1_SH_GEN
                    if (std::memcmp(&regs.reg_array[Regs::ShRegWordOffset + set_data->reg_offset],
                                    header + 2, set_size) == 0) {
                        break;
                    }
#endif
                    std::memcpy(&regs.reg_array[Regs::ShRegWordOffset + set_data->reg_offset],
                                header + 2, set_size);
#ifdef ME1_F1_SH_GEN
                    if (!IsGraphicsShaderUserDataOnly(set_data->reg_offset, count - 1)) {
                        OnPm4SetShReg(set_data->reg_offset, count - 1);
                    }
#else
#ifdef ME1_F1_SH_GEN_VERIFY
                    if (IsGraphicsShaderUserDataOnly(set_data->reg_offset, count - 1)) {
                        g_f1_sh_gen_verify_skipped_bumps.fetch_add(1, std::memory_order_relaxed);
                    }
#endif
                    OnPm4SetShReg(set_data->reg_offset, count - 1);
#endif
                    pipe_dirty.Mark(Regs::ShRegWordOffset + set_data->reg_offset, count - 1);
                }
                break;
            }
            case PM4ItOpcode::SetUconfigReg: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
                const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
#ifdef ME1_F1_DYN_DIRTY
                {
                    const u32 ureg_addr = Regs::UconfigRegWordOffset + set_data->reg_offset;
                    if (std::memcmp(&regs.reg_array[ureg_addr], header + 2,
                                    (count - 1) * sizeof(u32)) != 0) {
                        MarkDynDirtyUconfigRange(ureg_addr, count - 1);
                    }
                }
#endif
                std::memcpy(&regs.reg_array[Regs::UconfigRegWordOffset + set_data->reg_offset],
                            header + 2, (count - 1) * sizeof(u32));
                OnPm4SetUconfigReg(set_data->reg_offset, count - 1);
                pipe_dirty.Mark(Regs::UconfigRegWordOffset + set_data->reg_offset, count - 1);
                break;
            }
            case PM4ItOpcode::SetPredication: {
#if ME1_ORBIS_RHI_B1_SHADOW
                g_b1_pred_active = 1;
#endif
                LOG_WARNING(Render, "Unimplemented IT_SET_PREDICATION");
                break;
            }
            case PM4ItOpcode::IndexType: {
                const auto* index_type = reinterpret_cast<const PM4CmdDrawIndexType*>(header);
                regs.index_buffer_type.raw = index_type->raw;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.index_buffer_type);
#endif
                break;
            }
            case PM4ItOpcode::DrawIndex2: {
                const auto* draw_index = reinterpret_cast<const PM4CmdDrawIndex2*>(header);
                regs.max_index_size = draw_index->max_size;
                regs.index_base_address.base_addr_lo = draw_index->index_base_lo;
                regs.index_base_address.base_addr_hi = draw_index->index_base_hi;
                regs.num_indices = draw_index->index_count;
                regs.draw_initiator = draw_index->draw_initiator;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.max_index_size);
                pipe_dirty.MarkField(regs, regs.index_base_address);
                pipe_dirty.MarkField(regs, regs.num_indices);
                pipe_dirty.MarkField(regs, regs.draw_initiator);
#endif
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
#if ME1_ORBIS_RHI_B1_SHADOW
                    if (g_b1_active_ticket && me1_orbis_b1_cp_pm4_draw) {
                        const u32 packet_dw = static_cast<u32>((reinterpret_cast<uintptr_t>(header) - base_addr) >> 2);
                        const u32 pred = (g_b1_pred_active || (b1_cond_exec_end && reinterpret_cast<uintptr_t>(header) < b1_cond_exec_end)) ? 1u : 0u;
                        me1_orbis_b1_cp_pm4_draw(packet_dw, g_b1_ib_depth, pred, g_b1_query_state);
                    }
#endif
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(fmt::format("gfx:{}:DrawIndex2", cmd_address));
                        rasterizer->Draw(true);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->Draw(true);
                    }
#if ME1_ORBIS_RHI_B1_SHADOW
                    if (g_b1_active_ticket) {
                        g_b1_last_gpu_use = std::max(g_b1_last_gpu_use, rasterizer->GetScheduler().CurrentTick());
                    }
#endif
                }
                break;
            }
            case PM4ItOpcode::DrawIndexOffset2: {
                const auto* draw_index_off =
                    reinterpret_cast<const PM4CmdDrawIndexOffset2*>(header);
                regs.max_index_size = draw_index_off->max_size;
                regs.num_indices = draw_index_off->index_count;
                regs.draw_initiator = draw_index_off->draw_initiator;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.max_index_size);
                pipe_dirty.MarkField(regs, regs.num_indices);
                pipe_dirty.MarkField(regs, regs.draw_initiator);
#endif
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndexOffset2", cmd_address));
                        rasterizer->Draw(true, draw_index_off->index_offset);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->Draw(true, draw_index_off->index_offset);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndexAuto: {
                const auto* draw_index = reinterpret_cast<const PM4CmdDrawIndexAuto*>(header);
                regs.num_indices = draw_index->index_count;
                regs.draw_initiator = draw_index->draw_initiator;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.num_indices);
                pipe_dirty.MarkField(regs, regs.draw_initiator);
#endif
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndexAuto", cmd_address));
                        rasterizer->Draw(false);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->Draw(false);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndirect: {
                const auto* draw_indirect = reinterpret_cast<const PM4CmdDrawIndirect*>(header);
                const auto offset = draw_indirect->data_offset;
                const auto stride = sizeof(DrawIndirectArgs);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndirect", cmd_address));
                        rasterizer->DrawIndirect(false, indirect_args_addr, offset, stride, 1, 0);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DrawIndirect(false, indirect_args_addr, offset, stride, 1, 0);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndirectMulti: {
                const auto* draw_indirect =
                    reinterpret_cast<const PM4CmdDrawIndirectMulti*>(header);
                const auto offset = draw_indirect->data_offset;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndirectMulti", cmd_address));
                        rasterizer->DrawIndirect(false, indirect_args_addr, offset,
                                                 draw_indirect->stride, draw_indirect->count, 0);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DrawIndirect(false, indirect_args_addr, offset,
                                                 draw_indirect->stride, draw_indirect->count, 0);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndexIndirect: {
                const auto* draw_index_indirect =
                    reinterpret_cast<const PM4CmdDrawIndexIndirect*>(header);
                const auto offset = draw_index_indirect->data_offset;
                const auto stride = sizeof(DrawIndexedIndirectArgs);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndexIndirect", cmd_address));
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset, stride, 1, 0);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset, stride, 1, 0);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndexIndirectMulti: {
                const auto* draw_index_indirect =
                    reinterpret_cast<const PM4CmdDrawIndexIndirectMulti*>(header);
                const auto offset = draw_index_indirect->data_offset;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndexIndirectMulti", cmd_address));
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset,
                                                 draw_index_indirect->stride,
                                                 draw_index_indirect->count, 0);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset,
                                                 draw_index_indirect->stride,
                                                 draw_index_indirect->count, 0);
                    }
                }
                break;
            }
            case PM4ItOpcode::DrawIndexIndirectCountMulti: {
                const auto* draw_index_indirect =
                    reinterpret_cast<const PM4CmdDrawIndexIndirectCountMulti*>(header);
                const auto offset = draw_index_indirect->data_offset;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDump(base_addr, reinterpret_cast<uintptr_t>(header), regs);
                }
                if (rasterizer) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DrawIndexIndirectCountMulti", cmd_address));
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset,
                                                 draw_index_indirect->stride,
                                                 draw_index_indirect->count,
                                                 draw_index_indirect->count_indirect_enable.Value()
                                                     ? draw_index_indirect->count_addr
                                                     : 0);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DrawIndirect(true, indirect_args_addr, offset,
                                                 draw_index_indirect->stride,
                                                 draw_index_indirect->count,
                                                 draw_index_indirect->count_indirect_enable.Value()
                                                     ? draw_index_indirect->count_addr
                                                     : 0);
                    }
                }
                break;
            }
            case PM4ItOpcode::DispatchDirect: {
                const auto* dispatch_direct = reinterpret_cast<const PM4CmdDispatchDirect*>(header);
                auto& cs_program = GetCsRegs();
                cs_program.dim_x = dispatch_direct->dim_x;
                cs_program.dim_y = dispatch_direct->dim_y;
                cs_program.dim_z = dispatch_direct->dim_z;
                cs_program.dispatch_initiator = dispatch_direct->dispatch_initiator;
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                                   cs_program);
                }
                if (rasterizer && (cs_program.dispatch_initiator & 1)) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DispatchDirect", cmd_address));
                        rasterizer->DispatchDirect();
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DispatchDirect();
                    }
                }
                break;
            }
            case PM4ItOpcode::DispatchIndirect: {
                const auto* dispatch_indirect =
                    reinterpret_cast<const PM4CmdDispatchIndirect*>(header);
                auto& cs_program = GetCsRegs();
                const auto offset = dispatch_indirect->data_offset;
                const auto size = sizeof(PM4CmdDispatchIndirect::GroupDimensions);
                if (DebugState.DumpingCurrentReg()) {
                    DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                                   cs_program);
                }
                if (rasterizer && (cs_program.dispatch_initiator & 1)) {
                    const auto cmd_address = reinterpret_cast<const void*>(header);
                    if (host_markers_enabled) {
                        rasterizer->ScopeMarkerBegin(
                            fmt::format("gfx:{}:DispatchIndirect", cmd_address));
                        rasterizer->DispatchIndirect(indirect_args_addr, offset, size);
                        rasterizer->ScopeMarkerEnd();
                    } else {
                        rasterizer->DispatchIndirect(indirect_args_addr, offset, size);
                    }
                }
                break;
            }
            case PM4ItOpcode::NumInstances: {
                const auto* num_instances = reinterpret_cast<const PM4CmdDrawNumInstances*>(header);
                regs.num_instances.num_instances = num_instances->num_instances;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.num_instances);
#endif
                break;
            }
            case PM4ItOpcode::IndexBase: {
                const auto* index_base = reinterpret_cast<const PM4CmdDrawIndexBase*>(header);
                regs.index_base_address.base_addr_lo = index_base->addr_lo;
                regs.index_base_address.base_addr_hi = index_base->addr_hi;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.index_base_address);
#endif
                break;
            }
            case PM4ItOpcode::IndexBufferSize: {
                const auto* index_size = reinterpret_cast<const PM4CmdDrawIndexBufferSize*>(header);
                regs.num_indices = index_size->num_indices;
#ifdef T8_DRAW_PIPE
                pipe_dirty.MarkField(regs, regs.num_indices);
#endif
                break;
            }
            case PM4ItOpcode::SetBase: {
                const auto* set_base = reinterpret_cast<const PM4CmdSetBase*>(header);
                ASSERT(set_base->base_index == PM4CmdSetBase::BaseIndex::DrawIndexIndirPatchTable);
                indirect_args_addr = set_base->Address<u64>();
                break;
            }
            case PM4ItOpcode::EventWrite: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
                const auto* event = reinterpret_cast<const PM4CmdEventWrite*>(header);
#if ME1_ORBIS_RHI_B1_SHADOW
                b1_update_query_state(event);
#endif
                LOG_DEBUG(Render, "Encountered EventWrite: event_type = {}, event_index = {}",
                          magic_enum::enum_name(event->event_type.Value()),
                          magic_enum::enum_name(event->event_index.Value()));
                if (event->event_type.Value() == EventType::SoVgtStreamoutFlush) {
                    // TODO: handle proper synchronization, for now signal that update is done
                    // immediately
                    regs.cp_strmout_cntl.offset_update_done = 1;
#ifdef T8_DRAW_PIPE
                    pipe_dirty.MarkField(regs, regs.cp_strmout_cntl);
#endif
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
                } else if (event->event_type.Value() == EventType::PixelPipeStatControl &&
                           header->type3.count.Value() >= 1) {
                    const auto* dwords = reinterpret_cast<const u32*>(header);
                    const u32 dw2 = dwords[2];
                    const u32 stride_enum = (dw2 >> 9) & 0x3;
                    static constexpr std::array<u32, 4> Strides = {4, 8, 16, 32};
                    s_pipe_stat_control.stride = Strides[stride_enum];
                    s_pipe_stat_control.instance_mask = (dw2 >> 11) & 0x1fffff;
                    s_pipe_stat_control.num_dbs = std::popcount(s_pipe_stat_control.instance_mask);
                    if (s_pipe_stat_control.num_dbs == 0) {
                        s_pipe_stat_control.num_dbs = num_counter_pairs;
                    }
                } else if ((event->event_type.Value() == EventType::PixelPipeStatDump ||
                            event->event_type.Value() == EventType::ZpassDone ||
                            event->event_index.Value() == EventIndex::ZpassDone) &&
                           header->type3.count.Value() >= 2) {
                    const VAddr addr = reinterpret_cast<VAddr>(event->Address<u64*>());
                    const u32 num_dbs =
                        s_pipe_stat_control.num_dbs ? s_pipe_stat_control.num_dbs : num_counter_pairs;
                    const u32 stride = s_pipe_stat_control.stride ? s_pipe_stat_control.stride : 16;
                    bool dumped = false;
                    if (rasterizer) {
                        dumped = rasterizer->OcclusionDump(addr, num_dbs, stride);
                    }
                    if (!dumped && addr != 0) {
                        static constexpr u64 OcclusionCounterValidMask = 0x8000000000000000ULL;
                        u8* ptr = reinterpret_cast<u8*>(addr);
                        for (u32 i = 0; i < num_dbs; ++i) {
                            *reinterpret_cast<u64*>(ptr + i * stride) =
                                pixel_counter | OcclusionCounterValidMask;
                        }
                        if (rasterizer) {
                            rasterizer->InvalidateMemory(addr,
                                                         static_cast<u64>(num_dbs) * stride);
                        }
                        pixel_counter += 0x2FFFFFFULL;
                    }
#endif
                } else if (event->event_index.Value() == EventIndex::ZpassDone) {
                    if (event->event_type.Value() == EventType::PixelPipeStatDump) {
                        static constexpr u64 OcclusionCounterValidMask = 0x8000000000000000ULL;
                        u64* results = event->Address<u64*>();
#ifdef T8_OCCLUSION_QUERY
                        static bool occlusion_query_open = false;
                        u64* const base_results = results;
                        if (!occlusion_query_open) {
                            occlusion_query_open = true;
                            for (s32 i = 0; i < num_counter_pairs; ++i, results += 2) {
                                *results = OcclusionCounterValidMask;
                            }
                            if (rasterizer) {
#ifdef T8_DRAW_PIPE
                                auto* sched_ptr = &rasterizer->GetScheduler();
                                rasterizer->RunInOrder(
                                    [](void* raw) {
                                        auto* sched = *static_cast<Vulkan::Scheduler**>(raw);
                                        T8::OcclusionQuery::BeginQuery(*sched);
                                    },
                                    &sched_ptr, sizeof(sched_ptr));
#else
                                T8::OcclusionQuery::BeginQuery(rasterizer->GetScheduler());
#endif
                            }
                        } else {
                            occlusion_query_open = false;
                            if (num_counter_pairs > 0) {
                                *base_results = 0;
                                for (s32 i = 1; i < num_counter_pairs; ++i) {
                                    base_results[i * 2] = OcclusionCounterValidMask;
                                }
                            }
                            if (rasterizer) {
#ifdef T8_DRAW_PIPE
                                struct OcclEndArgs {
                                    Vulkan::Scheduler* sched;
                                    u64* base_results;
                                };
                                static_assert(std::is_trivially_copyable_v<OcclEndArgs>);
                                const OcclEndArgs args{&rasterizer->GetScheduler(), base_results};
                                rasterizer->RunInOrder(
                                    [](void* raw) {
                                        const auto* a = static_cast<const OcclEndArgs*>(raw);
                                        T8::OcclusionQuery::EndQuery(*a->sched, a->base_results);
                                    },
                                    &args, sizeof(args));
#else
                                T8::OcclusionQuery::EndQuery(rasterizer->GetScheduler(),
                                                             base_results);
#endif
                            }
                        }
#elif defined(T8_OCCL_HIDDEN)
                        for (s32 i = 0; i < num_counter_pairs; ++i, results += 2) {
                            *results = OcclusionCounterValidMask;
                        }
#else
                        static constexpr u64 OcclusionCounterStep = 0x2FFFFFFULL;
                        for (s32 i = 0; i < num_counter_pairs; ++i, results += 2) {
                            *results = pixel_counter | OcclusionCounterValidMask;
                        }
                        pixel_counter += OcclusionCounterStep;
#endif
                    }
                }
                break;
            }
            case PM4ItOpcode::EventWriteEos: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
                const auto* event_eos = reinterpret_cast<const PM4CmdEventWriteEos*>(header);
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
                if (rasterizer) {
                    rasterizer->OnFence();
                }
#endif
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
                if (rasterizer && event_eos->command == PM4CmdEventWriteEos::Command::SignalFence) {
                    struct EosPipeArgs {
                        Liverpool* liverpool;
                        Vulkan::Rasterizer* rasterizer;
                        PM4CmdEventWriteEos eos;
                    };
                    static_assert(std::is_trivially_copyable_v<EosPipeArgs>);
                    const EosPipeArgs args{this, rasterizer, *event_eos};
                    const u64 pkt = rasterizer->RunInOrder(
                        [](void* raw) {
                            const auto* a = static_cast<const EosPipeArgs*>(raw);
                            a->rasterizer->ProcessDownloadImages();
                            a->eos.SignalFence([](void* address, u64 data, u32 num_bytes) {
                                auto* memory = Core::Memory::Instance();
                                if (!memory->TryWriteBacking(address, &data, num_bytes)) {
                                    memcpy(address, &data, num_bytes);
                                }
#ifdef ME1_OVERLAP_TRACE
                                lift_overlap_trace_guest_write(0);
#endif
                            });
                        },
                        &args, sizeof(args));
                    NotePendingFence(event_eos->address_lo | (u64(event_eos->address_hi) << 32),
                                     pkt);
                    break;
                }
#endif
                if (rasterizer) {
#ifdef T8_DRAW_PIPE
                    rasterizer->DrainDrawPipe(u32(opcode));
#endif
                    rasterizer->ProcessDownloadImages();
                }
#if OVERLAP_TRACE
                const OverlapCpWait overlap_wait{OverlapCpWait::Clock::now(), false, true};
#endif
                event_eos->SignalFence([](void* address, u64 data, u32 num_bytes) {
                    auto* memory = Core::Memory::Instance();
                    if (!memory->TryWriteBacking(address, &data, num_bytes)) {
                        memcpy(address, &data, num_bytes);
                    }
#ifdef ME1_OVERLAP_TRACE
                    lift_overlap_trace_guest_write(0);
#endif
                });
                if (event_eos->command == PM4CmdEventWriteEos::Command::GdsStore) {
                    ASSERT(event_eos->size == 1);
                    if (rasterizer) {
                        rasterizer->Finish();
                        const u32 value = rasterizer->ReadDataFromGds(event_eos->gds_index);
                        *event_eos->Address() = value;
#ifdef ME1_OVERLAP_TRACE
                        lift_overlap_trace_guest_write(0);
#endif
                    }
                }
                break;
            }
            case PM4ItOpcode::EventWriteEop: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
                const auto* event_eop = reinterpret_cast<const PM4CmdEventWriteEop*>(header);
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
                if (rasterizer) {
                    rasterizer->OnFence();
                }
#endif
                Candidate115::CheckDestination("EOP",(uint64_t(event_eop->address_lo)|(uint64_t(event_eop->address_hi)<<32)),
                    event_eop->data_sel.Value()==DataSelect::None ? 0 : event_eop->data_sel.Value()==DataSelect::Data32Low ? 4 : 8);
                if (rasterizer) {
#ifdef T8_DRAW_PIPE
                    rasterizer->DrainDrawPipe(u32(opcode));
#endif
                    rasterizer->ProcessDownloadImages();
                }
#if defined(ME1_HOST_IMPORT_BUFFERS) && ME1_HOST_IMPORT_BUFFERS
                if (rasterizer) rasterizer->Finish();
#endif
                event_eop->SignalFence(
                    [](void* address, u64 data, u32 num_bytes) {
                        auto* memory = Core::Memory::Instance();
                        if (!memory->TryWriteBacking(address, &data, num_bytes)) {
                            memcpy(address, &data, num_bytes);
                        }
#ifdef ME1_OVERLAP_TRACE
                        lift_overlap_trace_guest_write(1);
#endif
                    },
                    [] { Platform::IrqC::Instance()->Signal(Platform::InterruptId::GfxEop); });
                break;
            }
            case PM4ItOpcode::DmaData: {
                const auto* dma_data = reinterpret_cast<const PM4DmaData*>(header);
                if (dma_data->dst_addr_lo == 0x3022C || !rasterizer) {
                    break;
                }
#ifdef T8_DRAW_PIPE
                rasterizer->DrainDrawPipe(u32(opcode));
#endif
                if (dma_data->src_sel == DmaDataSrc::Data && dma_data->dst_sel == DmaDataDst::Gds) {
                    rasterizer->FillBuffer(dma_data->dst_addr_lo, dma_data->NumBytes(),
                                           dma_data->data, true);
                } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                            dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
                           dma_data->dst_sel == DmaDataDst::Gds) {
                    rasterizer->CopyBuffer(dma_data->dst_addr_lo, dma_data->SrcAddress<VAddr>(),
                                           dma_data->NumBytes(), true, false);
                } else if (dma_data->src_sel == DmaDataSrc::Data &&
                           (dma_data->dst_sel == DmaDataDst::Memory ||
                            dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                    rasterizer->FillBuffer(dma_data->DstAddress<VAddr>(), dma_data->NumBytes(),
                                           dma_data->data, false);
#ifdef ME1_OVERLAP_TRACE
                    if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
                } else if (dma_data->src_sel == DmaDataSrc::Gds &&
                           (dma_data->dst_sel == DmaDataDst::Memory ||
                            dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                    rasterizer->CopyBuffer(dma_data->DstAddress<VAddr>(), dma_data->src_addr_lo,
                                           dma_data->NumBytes(), false, true);
#ifdef ME1_OVERLAP_TRACE
                    if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
                } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                            dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
                           (dma_data->dst_sel == DmaDataDst::Memory ||
                            dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                    rasterizer->CopyBuffer(dma_data->DstAddress<VAddr>(),
                                           dma_data->SrcAddress<VAddr>(), dma_data->NumBytes(),
                                           false, false);
#ifdef ME1_OVERLAP_TRACE
                    if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
                } else {
                    UNREACHABLE_MSG("WriteData src_sel = {}, dst_sel = {}",
                                    u32(dma_data->src_sel.Value()), u32(dma_data->dst_sel.Value()));
                }
                break;
            }
            case PM4ItOpcode::WriteData: {
#ifdef T8_DRAW_PIPE
                if (rasterizer) {
                    rasterizer->DrainDrawPipe(u32(opcode));
                }
#endif
                const auto* write_data = reinterpret_cast<const PM4CmdWriteData*>(header);
                ASSERT(write_data->dst_sel.Value() == 2 || write_data->dst_sel.Value() == 5);
                const u32 data_size = (header->type3.count.Value() - 2) * 4;
                Candidate115::CheckDestination("WRITE_DATA",write_data->Address<VAddr>(),
                    write_data->wr_one_addr.Value() && data_size ? 4 : data_size);
                u64* address = write_data->Address<u64*>();
                if (!write_data->wr_one_addr.Value()) {
                    std::memcpy(address, write_data->data, data_size);
#ifdef ME1_OVERLAP_TRACE
                    if (data_size > 0) lift_overlap_trace_guest_write(2);
#endif
                } else {
                    UNREACHABLE();
                }
                break;
            }
            case PM4ItOpcode::CopyData: {
                const auto* copy_data = reinterpret_cast<const PM4CmdCopyData*>(header);
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
                if (copy_data->src_sel.Value() == CopyDataSrc::Memory ||
                    copy_data->src_sel.Value() == CopyDataSrc::TCL2) {
                    const VAddr src_addr = copy_data->SrcAddress<VAddr>();
                    WaitPendingFenceFor(src_addr, u32(opcode));
                    if (copy_data->count_sel.Value() != 0) {
                        WaitPendingFenceFor(src_addr + 4, u32(opcode));
                    }
                }
#endif
                LOG_WARNING(Render,
                            "unhandled IT_COPY_DATA src_sel = {}, dst_sel = {}, "
                            "count_sel = {}, wr_confirm = {}, engine_sel = {}",
                            u32(copy_data->src_sel.Value()), u32(copy_data->dst_sel.Value()),
                            copy_data->count_sel.Value(), copy_data->wr_confirm.Value(),
                            u32(copy_data->engine_sel.Value()));
                break;
            }
            case PM4ItOpcode::MemSemaphore: {
                const auto* mem_semaphore = reinterpret_cast<const PM4CmdMemSemaphore*>(header);
                if (mem_semaphore->IsSignaling()) {
                    mem_semaphore->Signal();
#ifdef ME1_OVERLAP_TRACE
                    lift_overlap_trace_guest_write(4);
#endif
                } else {
                    LIFT_PC_WAIT_SCOPE(4);
                    while (!mem_semaphore->Signaled()) {
                        YIELD_GFX();
                    }
                    mem_semaphore->Decrement();
                }
                break;
            }
            case PM4ItOpcode::AcquireMem: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
                // const auto* acquire_mem = reinterpret_cast<PM4CmdAcquireMem*>(header);
                break;
            }
            case PM4ItOpcode::Rewind: {
                if (!rasterizer) {
                    break;
                }
                const PM4CmdRewind* rewind = reinterpret_cast<const PM4CmdRewind*>(header);
                while (!rewind->Valid()) {
                    YIELD_GFX();
                }
                break;
            }
            case PM4ItOpcode::WaitRegMem: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
                me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
                me1_ue3_bp_active_on_barrier();
#endif
                T3157::Scope wait_scope(T3157::WaitRegMem);
                LIFT_PC_WAIT_SCOPE(4);
                const auto* wait_reg_mem = reinterpret_cast<const PM4CmdWaitRegMem*>(header);
                // ASSERT(wait_reg_mem->engine.Value() == PM4CmdWaitRegMem::Engine::Me);
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
                if (wait_reg_mem->mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Memory &&
                    !wait_reg_mem->Test(regs.reg_array)) {
                    WaitPendingFenceFor(wait_reg_mem->Address<VAddr>(), u32(opcode));
                }
#endif
                // Optimization: VO label waits are special because the emulator
                // will write to the label when presentation is finished. So if
                // there are no other submits to yield to we can sleep the thread
                // instead and allow other tasks to run.
                const u64* wait_addr = wait_reg_mem->Address<u64*>();
#if OVERLAP_TRACE
                const OverlapCpWait overlap_wait{
                    wait_reg_mem->Test(regs.reg_array) ? OverlapCpWait::Clock::time_point{}
                                                      : OverlapCpWait::Clock::now(),
                    vo_port->IsVoLabel(wait_addr), false, true};
#endif
                if (vo_port->IsVoLabel(wait_addr) &&
                    num_submits == mapped_queues[GfxQueueId].submits.size()) {
                    vo_port->WaitVoLabel([&] { return wait_reg_mem->Test(regs.reg_array); });
                    break;
                }
                while (!wait_reg_mem->Test(regs.reg_array)) {
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
                    const bool is_mem = wait_reg_mem->mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Memory;
                    g_c2_cp_wrm_addr.store(is_mem ? T8::GuestOffset(wait_addr) : 0ull, std::memory_order_relaxed);
                    g_c2_cp_wrm_cur.store(is_mem ? *reinterpret_cast<const uint32_t*>(wait_addr) : 0u, std::memory_order_relaxed);
                    g_c2_cp_wrm_ref.store(wait_reg_mem->ref, std::memory_order_relaxed);
#endif
                    YIELD_GFX();
                }
                break;
            }
            case PM4ItOpcode::IndirectBuffer: {
                const auto* indirect_buffer = reinterpret_cast<const PM4CmdIndirectBuffer*>(header);
#ifdef ME1_CP_DIFF_BENCH
                if (g_cp_ab_capture_a.load(std::memory_order_relaxed)) {
                    me1_cp_ab_record_guest_range(
                        reinterpret_cast<uint64_t>(indirect_buffer->Address<const u32>()),
                        uint64_t(indirect_buffer->ib_size) * sizeof(u32));
                }
#endif
                auto task = ProcessGraphics(
                    {indirect_buffer->Address<const u32>(), indirect_buffer->ib_size}, {});
                RESUME_GFX(task);

                while (!task.handle.done()) {
                    YIELD_GFX();
                    RESUME_GFX(task);
                }
                break;
            }
            case PM4ItOpcode::IncrementDeCounter: {
                ++cblock.de_count;
                break;
            }
            case PM4ItOpcode::WaitOnCeCounter: {
                LIFT_PC_WAIT_SCOPE(4);
                while (cblock.ce_count <= cblock.de_count && !ce_task.handle.done()) {
                    RESUME_GFX(ce_task);
                }
                break;
            }
            case PM4ItOpcode::PfpSyncMe: {
                if (rasterizer) {
                    rasterizer->CpSync();
                }
                break;
            }
            case PM4ItOpcode::StrmoutBufferUpdate: {
                const auto* strmout = reinterpret_cast<const PM4CmdStrmoutBufferUpdate*>(header);
                LOG_WARNING(Render_Vulkan,
                            "Unimplemented IT_STRMOUT_BUFFER_UPDATE, update_memory = {}, "
                            "source_select = {}, buffer_select = {}",
                            strmout->update_memory.Value(),
                            magic_enum::enum_name(strmout->source_select.Value()),
                            strmout->buffer_select.Value());
                break;
            }
            case PM4ItOpcode::GetLodStats: {
                LOG_WARNING(Render_Vulkan, "Unimplemented IT_GET_LOD_STATS");
                break;
            }
            case PM4ItOpcode::CondExec: {
                const auto* cond_exec = reinterpret_cast<const PM4CmdCondExec*>(header);
                if (cond_exec->command.Value() != 0) {
                    LOG_WARNING(Render, "IT_COND_EXEC used a reserved command");
                }
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
                WaitPendingFenceFor(reinterpret_cast<VAddr>(cond_exec->Address()), u32(opcode));
#endif
                const auto skip = *cond_exec->Address() == false;
                if (skip) {
                    dcb = NextPacket(dcb,
                                     header->type3.NumWords() + 1 + cond_exec->exec_count.Value());
                    continue;
                }
#if ME1_ORBIS_RHI_B1_SHADOW
                b1_cond_exec_end = reinterpret_cast<uintptr_t>(header) +
                                   (uintptr_t(header->type3.NumWords()) + 1 + cond_exec->exec_count.Value()) * sizeof(u32);
#endif
                break;
            }
            default:
                UNREACHABLE_MSG("Unknown PM4 type 3 opcode {:#x} with count {}",
                                static_cast<u32>(opcode), count);
            }
            dcb = NextPacket(dcb, header->type3.NumWords() + 1);
            break;
        }
    }

    if (ce_task.handle) {
        while (!ce_task.handle.done()) {
            RESUME_GFX(ce_task);
        }
        ce_task.Reset();
    }

    FIBER_EXIT;
}

template <bool is_indirect>
Liverpool::Task Liverpool::ProcessCompute(std::span<const u32> acb, u32 vqid) {
    FIBER_ENTER(acb_task_name[vqid]);
    auto& queue = asc_queues[{vqid}];
    const bool host_markers_enabled = rasterizer && EmulatorSettings.IsVkHostMarkersEnabled();

    struct IndirectPatch {
        const PM4Header* header;
        VAddr indirect_addr;
    };
    boost::container::small_vector<IndirectPatch, 4> indirect_patches;

    auto base_addr = reinterpret_cast<VAddr>(acb.data());
    size_t acb_size = acb.size_bytes();
    while (!acb.empty()) {
        if (num_commands.load(std::memory_order_relaxed) != 0) [[unlikely]] {
            ProcessCommands();
        }

        auto* header = reinterpret_cast<const PM4Header*>(acb.data());
        u32 next_dw_off = header->type3.NumWords() + 1;

        // If we have a buffered packet, use it.
        if (queue.tmp_dwords > 0) [[unlikely]] {
            header = reinterpret_cast<const PM4Header*>(queue.tmp_packet.data());
            next_dw_off = header->type3.NumWords() + 1 - queue.tmp_dwords;
            std::memcpy(queue.tmp_packet.data() + queue.tmp_dwords, acb.data(),
                        next_dw_off * sizeof(u32));
            queue.tmp_dwords = 0;
        }

        // If the packet is split across ring boundary, buffer until next submission
        if (next_dw_off > acb.size()) [[unlikely]] {
            std::memcpy(queue.tmp_packet.data(), acb.data(), acb.size_bytes());
            queue.tmp_dwords = acb.size();
            if constexpr (!is_indirect) {
                *queue.read_addr += acb.size();
                *queue.read_addr %= queue.ring_size_dw;
            }
            break;
        }

        // Attribute only the completed effective header, including buffered ring packets.
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
        T3018::Packet r0p_packet(2,*reinterpret_cast<const u32*>(header));
#endif
        if (header->type == 2) {
            // Type-2 packet are used for padding purposes
            next_dw_off = 1;
            acb = NextPacket(acb, next_dw_off);
            if constexpr (!is_indirect) {
                *queue.read_addr += next_dw_off;
                *queue.read_addr %= queue.ring_size_dw;
            }
            continue;
        }

        if (header->type != 3) {
            // No other types of packets were spotted so far
            UNREACHABLE_MSG("Invalid PM4 type {}", header->type.Value());
        }

        const PM4ItOpcode opcode = header->type3.opcode;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
        g_c2_cp_last_op.store(static_cast<uint32_t>(opcode), std::memory_order_relaxed);
#endif

        const auto* it_body = reinterpret_cast<const u32*>(header) + 1;
        switch (opcode) {
        case PM4ItOpcode::Nop: {
            const auto* nop = reinterpret_cast<const PM4CmdNop*>(header);
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
            if (nop->header.count.Value() >= 2 && nop->data_block[0] == 0x55453342u) {
                const uint32_t packed = nop->data_block[2];
                const uint32_t slot_idx =
                    (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                me1_ue3_bp_shadow_on_token(nop->data_block[1], (packed >> 16) & 0xFFFFu,
                                           packed & 0xFFFFu, slot_idx);
            }
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
            if (nop->header.count.Value() >= 2 && nop->data_block[0] == 0x55453342u) {
                const uint32_t w1 = nop->data_block[1];
                const uint32_t packed = nop->data_block[2];
                const uint32_t slot_idx =
                    (nop->header.count.Value() >= 3) ? nop->data_block[3] : 0xFFFFFFFFu;
                me1_ue3_bp_active_on_token((w1 >> 28) & 0xFu, w1 & 0x0FFFFFFFu,
                                           (packed >> 16) & 0xFFFFu, packed & 0xFFFFu, slot_idx,
                                           0ULL);
            }
#endif
            break;
        }
        case PM4ItOpcode::IndirectBuffer: {
            const auto* indirect_buffer = reinterpret_cast<const PM4CmdIndirectBuffer*>(header);
            auto task = ProcessCompute<true>(
                {indirect_buffer->Address<const u32>(), indirect_buffer->ib_size}, vqid);
            RESUME_ASC(task, vqid);

            while (!task.handle.done()) {
                YIELD_ASC(vqid);
                RESUME_ASC(task, vqid);
            }
            break;
        }
        case PM4ItOpcode::DmaData: {
            const auto* dma_data = reinterpret_cast<const PM4DmaData*>(header);
            if (dma_data->dst_addr_lo == 0x3022C || !rasterizer) {
                break;
            }
#ifdef T8_DRAW_PIPE
            rasterizer->DrainDrawPipe(u32(opcode));
#endif
            if (dma_data->src_sel == DmaDataSrc::Data && dma_data->dst_sel == DmaDataDst::Gds) {
                rasterizer->FillBuffer(dma_data->dst_addr_lo, dma_data->NumBytes(), dma_data->data,
                                       true);
            } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                        dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
                       dma_data->dst_sel == DmaDataDst::Gds) {
                rasterizer->CopyBuffer(dma_data->dst_addr_lo, dma_data->SrcAddress<VAddr>(),
                                       dma_data->NumBytes(), true, false);
            } else if (dma_data->src_sel == DmaDataSrc::Data &&
                       (dma_data->dst_sel == DmaDataDst::Memory ||
                        dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                rasterizer->FillBuffer(dma_data->DstAddress<VAddr>(), dma_data->NumBytes(),
                                       dma_data->data, false);
#ifdef ME1_OVERLAP_TRACE
                if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
            } else if (dma_data->src_sel == DmaDataSrc::Gds &&
                       (dma_data->dst_sel == DmaDataDst::Memory ||
                        dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                rasterizer->CopyBuffer(dma_data->DstAddress<VAddr>(), dma_data->src_addr_lo,
                                       dma_data->NumBytes(), false, true);
#ifdef ME1_OVERLAP_TRACE
                if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
            } else if ((dma_data->src_sel == DmaDataSrc::Memory ||
                        dma_data->src_sel == DmaDataSrc::MemoryUsingL2) &&
                       (dma_data->dst_sel == DmaDataDst::Memory ||
                        dma_data->dst_sel == DmaDataDst::MemoryUsingL2)) {
                const u32 num_bytes = dma_data->NumBytes();
                const VAddr src_addr = dma_data->SrcAddress<VAddr>();
                const VAddr dst_addr = dma_data->DstAddress<VAddr>();
                const PM4Header* header =
                    reinterpret_cast<const PM4Header*>(dst_addr - sizeof(PM4Header));
                if (dst_addr >= base_addr && dst_addr < base_addr + acb_size &&
                    num_bytes == sizeof(PM4CmdDispatchIndirect::GroupDimensions) &&
                    header->type == 3 && header->type3.opcode == PM4ItOpcode::DispatchDirect) {
                    indirect_patches.emplace_back(header, src_addr);
                } else {
                    rasterizer->CopyBuffer(dst_addr, src_addr, num_bytes, false, false);
#ifdef ME1_OVERLAP_TRACE
                    if (dma_data->NumBytes() > 0) lift_overlap_trace_guest_write(3);
#endif
                }
            } else {
                UNREACHABLE_MSG("WriteData src_sel = {}, dst_sel = {}",
                                u32(dma_data->src_sel.Value()), u32(dma_data->dst_sel.Value()));
            }
            break;
        }
        case PM4ItOpcode::AcquireMem: {
            break;
        }
        case PM4ItOpcode::Rewind: {
            if (!rasterizer) {
                break;
            }
            const PM4CmdRewind* rewind = reinterpret_cast<const PM4CmdRewind*>(header);
            while (!rewind->Valid()) {
                YIELD_ASC(vqid);
            }
            break;
        }
        case PM4ItOpcode::SetShReg: {
#if !defined(T8_PM4_NO_T3018_PKT) || !T8_PM4_NO_T3018_PKT
                r0p_count(2,1);
#endif
            const auto* set_data = reinterpret_cast<const PM4CmdSetData*>(header);
            const auto set_size = (header->type3.NumWords() - 1) * sizeof(u32);

            if (set_data->reg_offset >= 0x200 &&
                set_data->reg_offset <= (0x200 + sizeof(ComputeProgram) / 4)) {
                ASSERT(set_size <= sizeof(ComputeProgram));
                auto* addr = reinterpret_cast<u32*>(&mapped_queues[vqid + 1].cs_state) +
                             (set_data->reg_offset - 0x200);
                std::memcpy(addr, header + 2, set_size);
            } else {
                std::memcpy(&regs.reg_array[Regs::ShRegWordOffset + set_data->reg_offset],
                            header + 2, set_size);
#ifdef T8_DRAW_PIPE
                pipe_dirty.Mark(Regs::ShRegWordOffset + set_data->reg_offset,
                                header->type3.NumWords() - 1);
#endif
            }
            break;
        }
        case PM4ItOpcode::SetQueueReg: {
            const auto* set_data = reinterpret_cast<const PM4CmdSetQueueReg*>(header);
            LOG_WARNING(Render, "Encountered compute SetQueueReg: vqid = {}, reg_offset = {:#x}",
                        set_data->vqid.Value(), set_data->reg_offset.Value());
            break;
        }
        case PM4ItOpcode::DispatchDirect: {
            const auto* dispatch_direct = reinterpret_cast<const PM4CmdDispatchDirect*>(header);
            if (auto it = std::ranges::find(indirect_patches, header, &IndirectPatch::header);
                it != indirect_patches.end()) {
                const auto size = sizeof(PM4CmdDispatchIndirect::GroupDimensions);
                rasterizer->DispatchIndirect(it->indirect_addr, 0, size);
                break;
            }
            auto& cs_program = GetCsRegs();
            cs_program.dim_x = dispatch_direct->dim_x;
            cs_program.dim_y = dispatch_direct->dim_y;
            cs_program.dim_z = dispatch_direct->dim_z;
            cs_program.dispatch_initiator = dispatch_direct->dispatch_initiator;
            if (DebugState.DumpingCurrentReg()) {
                DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                               cs_program);
            }
            if (rasterizer && (cs_program.dispatch_initiator & 1)) {
                const auto cmd_address = reinterpret_cast<const void*>(header);
                if (host_markers_enabled) {
                    rasterizer->ScopeMarkerBegin(
                        fmt::format("asc[{}]:{}:DispatchDirect", vqid, cmd_address));
                    rasterizer->DispatchDirect();
                    rasterizer->ScopeMarkerEnd();
                } else {
                    rasterizer->DispatchDirect();
                }
            }
            break;
        }
        case PM4ItOpcode::DispatchIndirect: {
            const auto* dispatch_indirect =
                reinterpret_cast<const PM4CmdDispatchIndirectMec*>(header);
            auto& cs_program = GetCsRegs();
            const auto ib_address = dispatch_indirect->Address<VAddr>();
            const auto size = sizeof(PM4CmdDispatchIndirect::GroupDimensions);
            if (DebugState.DumpingCurrentReg()) {
                DebugState.PushRegsDumpCompute(base_addr, reinterpret_cast<uintptr_t>(header),
                                               cs_program);
            }
            if (rasterizer && (cs_program.dispatch_initiator & 1)) {
                const auto cmd_address = reinterpret_cast<const void*>(header);
                if (host_markers_enabled) {
                    rasterizer->ScopeMarkerBegin(
                        fmt::format("asc[{}]:{}:DispatchIndirect", vqid, cmd_address));
                    rasterizer->DispatchIndirect(ib_address, 0, size);
                    rasterizer->ScopeMarkerEnd();
                } else {
                    rasterizer->DispatchIndirect(ib_address, 0, size);
                }
            }
            break;
        }
        case PM4ItOpcode::WriteData: {
#ifdef T8_DRAW_PIPE
            if (rasterizer) {
                rasterizer->DrainDrawPipe(u32(opcode));
            }
#endif
            const auto* write_data = reinterpret_cast<const PM4CmdWriteData*>(header);
            ASSERT(write_data->dst_sel.Value() == 2 || write_data->dst_sel.Value() == 5);
            const u32 data_size = (header->type3.count.Value() - 2) * 4;
                Candidate115::CheckDestination("WRITE_DATA",write_data->Address<VAddr>(),
                    write_data->wr_one_addr.Value() && data_size ? 4 : data_size);
            if (!write_data->wr_one_addr.Value()) {
                std::memcpy(write_data->Address<void*>(), write_data->data, data_size);
#ifdef ME1_OVERLAP_TRACE
                if (data_size > 0) lift_overlap_trace_guest_write(2);
#endif
            } else {
                UNREACHABLE();
            }
            break;
        }
        case PM4ItOpcode::MemSemaphore: {
            const auto* mem_semaphore = reinterpret_cast<const PM4CmdMemSemaphore*>(header);
            if (mem_semaphore->IsSignaling()) {
                mem_semaphore->Signal();
#ifdef ME1_OVERLAP_TRACE
                lift_overlap_trace_guest_write(4);
#endif
            } else {
                LIFT_PC_WAIT_SCOPE(4);
                while (!mem_semaphore->Signaled()) {
                    YIELD_ASC(vqid);
                }
                mem_semaphore->Decrement();
            }
            break;
        }
        case PM4ItOpcode::WaitRegMem: {
            T3157::Scope wait_scope(T3157::WaitRegMem);
            LIFT_PC_WAIT_SCOPE(4);
                const auto* wait_reg_mem = reinterpret_cast<const PM4CmdWaitRegMem*>(header);
            ASSERT(wait_reg_mem->engine.Value() == PM4CmdWaitRegMem::Engine::Me);
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
            if (wait_reg_mem->mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Memory &&
                !wait_reg_mem->Test(regs.reg_array)) {
                WaitPendingFenceFor(wait_reg_mem->Address<VAddr>(), u32(opcode));
            }
#endif
#if OVERLAP_TRACE
            const OverlapCpWait overlap_wait{
                wait_reg_mem->Test(regs.reg_array) ? OverlapCpWait::Clock::time_point{}
                                                  : OverlapCpWait::Clock::now(),
                false, false, true};
#endif
            while (!wait_reg_mem->Test(regs.reg_array)) {
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
                const bool is_mem = wait_reg_mem->mem_space.Value() == PM4CmdWaitRegMem::MemSpace::Memory;
                g_c2_cp_wrm_addr.store(is_mem ? T8::GuestOffset(wait_reg_mem->Address<const void*>()) : 0ull, std::memory_order_relaxed);
                g_c2_cp_wrm_cur.store(is_mem ? *wait_reg_mem->Address<const uint32_t*>() : 0u, std::memory_order_relaxed);
                g_c2_cp_wrm_ref.store(wait_reg_mem->ref, std::memory_order_relaxed);
#endif
                YIELD_ASC(vqid);
            }
            break;
        }
        case PM4ItOpcode::ReleaseMem: {
            const auto* release_mem = reinterpret_cast<const PM4CmdReleaseMem*>(header);
            Candidate115::CheckDestination("RELEASE_MEM",release_mem->Address<VAddr>(),
                release_mem->data_sel.Value()==DataSelect::None ? 0 :
                release_mem->data_sel.Value()==DataSelect::GdsMemStore ? uint64_t(release_mem->num_dw)*4 :
                release_mem->data_sel.Value()==DataSelect::Data32Low ? 4 : 8);
            if (rasterizer) {
#ifdef T8_DRAW_PIPE
                rasterizer->DrainDrawPipe(u32(opcode));
#endif
                rasterizer->ProcessDownloadImages();
            }
            release_mem->SignalFence(
                [pipe_id = queue.pipe_id] {
                    Platform::IrqC::Instance()->Signal(static_cast<Platform::InterruptId>(pipe_id));
                },
                [this](VAddr dst, u16 gds_index, u16 num_dwords) {
                    rasterizer->CopyBuffer(dst, gds_index, num_dwords * sizeof(u32), false, true);
#ifdef ME1_OVERLAP_TRACE
                    if (num_dwords > 0) lift_overlap_trace_guest_write(1);
#endif
                });
#ifdef ME1_OVERLAP_TRACE
                if (release_mem->data_sel.Value() != DataSelect::GdsMemStore) lift_overlap_trace_guest_write(1);
#endif
            break;
        }
        case PM4ItOpcode::EventWrite: {
#if defined(ME1_UE3_BASEPASS_SHADOW) && ME1_UE3_BASEPASS_SHADOW
            me1_ue3_bp_shadow_on_barrier();
#endif
#if defined(ME1_UE3_BASEPASS_ACTIVE) && ME1_UE3_BASEPASS_ACTIVE
            me1_ue3_bp_active_on_barrier();
#endif
            // const auto* event = reinterpret_cast<const PM4CmdEventWrite*>(header);
            break;
        }
        default:
            UNREACHABLE_MSG("Unknown PM4 type 3 opcode {:#x} with count {}",
                            static_cast<u32>(opcode), header->type3.NumWords());
        }

        acb = NextPacket(acb, next_dw_off);

        if constexpr (!is_indirect) {
            *queue.read_addr += next_dw_off;
            *queue.read_addr %= queue.ring_size_dw;
        }
    }

    FIBER_EXIT;
}

Liverpool::CmdBuffer Liverpool::CopyCmdBuffers(std::span<const u32> dcb, std::span<const u32> ccb) {
    auto& queue = mapped_queues[GfxQueueId];
    ASSERT_MSG(queue.dcb_buffer.capacity() >= queue.dcb_buffer_offset + dcb.size(),
               "dcb copy buffer out of reserved space");
    ASSERT_MSG(queue.ccb_buffer.capacity() >= queue.ccb_buffer_offset + ccb.size(),
               "ccb copy buffer out of reserved space");

    queue.dcb_buffer.resize(
        std::max(queue.dcb_buffer.size(), queue.dcb_buffer_offset + dcb.size()));
    queue.ccb_buffer.resize(
        std::max(queue.ccb_buffer.size(), queue.ccb_buffer_offset + ccb.size()));

    const u32 prev_dcb_buffer_offset = queue.dcb_buffer_offset;
    const u32 prev_ccb_buffer_offset = queue.ccb_buffer_offset;
    if (!dcb.empty()) {
        std::memcpy(queue.dcb_buffer.data() + queue.dcb_buffer_offset, dcb.data(),
                    dcb.size_bytes());
        queue.dcb_buffer_offset += dcb.size();
        dcb = std::span<const u32>{queue.dcb_buffer.begin() + prev_dcb_buffer_offset,
                                   queue.dcb_buffer.begin() + queue.dcb_buffer_offset};
    }

    if (!ccb.empty()) {
        std::memcpy(queue.ccb_buffer.data() + queue.ccb_buffer_offset, ccb.data(),
                    ccb.size_bytes());
        queue.ccb_buffer_offset += ccb.size();
        ccb = std::span<const u32>{queue.ccb_buffer.begin() + prev_ccb_buffer_offset,
                                   queue.ccb_buffer.begin() + queue.ccb_buffer_offset};
    }

    return std::make_pair(dcb, ccb);
}

Liverpool::Task Liverpool::ProcessSubmitDone() { co_return; }

Liverpool::Task Liverpool::ProcessFifoTask(std::function<void()> fn) {
    if (fn) {
        fn();
    }
    co_return;
}

u64 Liverpool::SubmitFifoTask(std::function<void()> fn) {
    Task::Handle handle = ProcessFifoTask(std::move(fn)).Detach();
    auto& queue = mapped_queues[GfxQueueId];
    std::scoped_lock qlock{queue.m_access};
    std::scoped_lock slock{submit_mutex};
    queue.submits.emplace(handle);
    ++num_submits;
    const u64 ticket = ++cp_submit_requested;
    handle.promise().completion_ticket = ticket;
#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
    g_c2_cp_req.store(cp_submit_requested, std::memory_order_relaxed);
    g_c2_cp_nsub.store(num_submits.load(std::memory_order_relaxed), std::memory_order_relaxed);
#endif
    submit_cv.notify_all();
    return ticket;
}

#if defined(LIFT_EARLYFLIP_C2) && LIFT_EARLYFLIP_C2
void Liverpool::SubmitFifoPrologue(std::function<void()> fn) {
    Task::Handle handle = ProcessFifoTask(std::move(fn)).Detach();
    auto& queue = mapped_queues[GfxQueueId];
    std::scoped_lock qlock{queue.m_access};
    std::scoped_lock slock{submit_mutex};
    queue.submits.emplace(handle);
    ++num_submits;
    submit_cv.notify_all();
}
#endif

u64 Liverpool::SubmitDone() {
    bool published = false;
    return SubmitOwnedGfx({}, published);
}

u64 Liverpool::SubmitOwnedGfx(std::span<const CmdBuffer> buffers, bool& published) {
#ifdef ME1_CP_DIFF_BENCH
    g_cp_ab_liverpool = this;
    if (g_cp_ab_capture_a.load(std::memory_order_acquire)) {
        CpAbSubmitBatch batch;
        batch.cmds.reserve(buffers.size());
        for (const auto& [dcb, ccb] : buffers) {
            CpAbCmdPair pair;
            pair.dcb.assign(dcb.begin(), dcb.end());
            pair.ccb.assign(ccb.begin(), ccb.end());
            batch.cmds.push_back(std::move(pair));
        }
        std::scoped_lock lk{g_cp_ab_mutex};
        if (g_cp_ab_capture_a.load(std::memory_order_relaxed)) {
            g_cp_ab_submits.push_back(std::move(batch));
        }
    }
#endif
    published = false;
    std::vector<Task::Handle> prepared;
    prepared.reserve(buffers.size()+1);
    size_t transferred = 0;
    try {
        for (const auto& [dcb, ccb] : buffers) prepared.push_back(ProcessGraphics(dcb, ccb).Detach());
        prepared.push_back(ProcessSubmitDone().Detach());
        auto& queue = mapped_queues[GfxQueueId];
        std::scoped_lock qlock{queue.m_access};
        std::scoped_lock slock{submit_mutex};
        try {
            for (auto handle : prepared) {
                queue.submits.emplace(handle); // Can fail after earlier handles were published.
                ++transferred; ++num_submits; published = true;
            }
        } catch (...) { submit_cv.notify_all(); throw; }
        const u64 ticket = ++cp_submit_requested;
#if ME1_ORBIS_RHI_B1_SHADOW
        {
            std::scoped_lock b1_lock{g_b1_map_mutex};
            for (const auto& [dcb, ccb] : buffers) {
                u64 dcb_guest = 0;
                if (auto it = g_b1_pending_guest_map.find(dcb.data()); it != g_b1_pending_guest_map.end()) {
                    dcb_guest = it->second;
                    g_b1_pending_guest_map.erase(it);
                }
                g_b1_dcb_map.insert_or_assign(dcb.data(), B1DcbInfo{dcb_guest, ticket});
                if (me1_orbis_b1_on_submit_ticket) {
                    me1_orbis_b1_on_submit_ticket(dcb_guest, ticket);
                }
            }
        }
#endif
        prepared.back().promise().completion_ticket = ticket;
        lift_r0v3_admit(ticket,prepared.size()); // Both admission locks still held; generation precedes RV_BIND.
        submit_cv.notify_all();
        return ticket;
    } catch (...) {
        for (size_t i=transferred;i<prepared.size();++i) prepared[i].destroy();
        throw;
    }
}

void Liverpool::SubmitGfx(std::span<const u32> dcb, std::span<const u32> ccb) {
#ifdef ME1_CP_DIFF_BENCH
    if (g_cp_ab_replay_sync) {
        const u32 prev_qid = curr_qid;
        curr_qid = GfxQueueId;
        auto task = ProcessGraphics(dcb, ccb);
        while (!task.handle.done()) {
            CP_RESUME(task.handle);
        }
        curr_qid = prev_qid;
        return;
    }
    g_cp_ab_liverpool = this;
    if (g_cp_ab_capture_a.load(std::memory_order_acquire)) {
        CpAbSubmitBatch batch;
        CpAbCmdPair pair;
        pair.dcb.assign(dcb.begin(), dcb.end());
        pair.ccb.assign(ccb.begin(), ccb.end());
        batch.cmds.push_back(std::move(pair));
        std::scoped_lock lk{g_cp_ab_mutex};
        if (g_cp_ab_capture_a.load(std::memory_order_relaxed)) {
            g_cp_ab_submits.push_back(std::move(batch));
        }
    }
#endif
    T3077::External(false);
    auto& queue = mapped_queues[GfxQueueId];

    if (EmulatorSettings.IsCopyGpuBuffers()) {
        std::tie(dcb, ccb) = CopyCmdBuffers(dcb, ccb);
    }

    auto task = ProcessGraphics(dcb, ccb);
    {
        std::scoped_lock lock{queue.m_access};
        std::scoped_lock lk{submit_mutex};
        queue.submits.emplace(task.handle);
        (void)task.Detach();
        ++num_submits;
        submit_cv.notify_all();
    }
}

void Liverpool::SubmitAsc(u32 gnm_vqid, std::span<const u32> acb) {
    T3077::External(true);
    ASSERT_MSG(gnm_vqid > 0 && gnm_vqid < NumTotalQueues, "Invalid virtual ASC queue index");
    auto& queue = mapped_queues[gnm_vqid];

    const auto vqid = gnm_vqid - 1;
    auto task = ProcessCompute(acb, vqid);
    {
        std::scoped_lock lock{queue.m_access};
        std::scoped_lock lk{submit_mutex};
        queue.submits.emplace(task.handle);
        (void)task.Detach();
        num_mapped_queues.store(std::max(num_mapped_queues.load(), gnm_vqid + 1),std::memory_order_release);
        ++num_submits;
        submit_cv.notify_all();
    }
}

} // namespace AmdGpu

#endif
