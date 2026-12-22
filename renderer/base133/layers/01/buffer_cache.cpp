#ifdef ME1_CP_UPSTREAM_DIAG
#include <cstdint>

extern "C" bool lift_cp_upstream_diag_active(void);
extern "C" void lift_cp_upstream_diag_add(unsigned id, uint64_t ticks);

namespace {
// IDs match the metric table in lift_session.c.
enum CpUpstreamMetric : unsigned { SyncClean = 12, SyncUpload = 13, SyncHtile = 14,
                                   SyncNoImage = 15, SyncCopy = 16 };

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

#ifdef ME1_CP_UPSTREAM_DIAG
#define CP_UPSTREAM_COUNT(id) do { \
    if (lift_cp_upstream_diag_active()) { \
        lift_cp_upstream_diag_add(id, 0); \
    } \
} while (false)
#else
#define CP_UPSTREAM_COUNT(id) ((void)0)
#endif

#if (ME1_NATIVE_PASS_SHADOW || ME1_NATIVE_PASS_P1_ACTIVE) && NATIVE_PASS_CORE_ENABLED
#include <cstdint>
extern "C" __attribute__((weak)) void me1_native_pass_on_vb_bound(
    const uint64_t* guest_addrs,
    const uint64_t* vk_handles,
    const uint64_t* offsets,
    const uint64_t* sizes,
    uint32_t count) noexcept;
extern "C" __attribute__((weak)) void me1_native_pass_on_ib_bound(
    uint64_t guest_addr,
    uint64_t vk_handle,
    uint64_t offset,
    uint64_t size) noexcept;
#endif

#ifdef ME1_OVERLAP_TRACE
extern "C" void lift_overlap_trace_guest_write(unsigned kind);
#endif

#ifdef ME1_CP_B2_BINDRES_SHADOW
#include <atomic>
#include <cstdint>

namespace {
std::atomic<uint64_t> g_me1_bc_handle_epoch{1};

inline void Me1BcBumpHandleEpoch() noexcept {
    g_me1_bc_handle_epoch.fetch_add(1, std::memory_order_acq_rel);
}
} // namespace

extern "C" uint64_t me1_bc_handle_epoch(void) {
    return g_me1_bc_handle_epoch.load(std::memory_order_acquire);
}
#endif

#include "blackbox116.h"
#include "candidate115.h"
#include "t1285_snapshot.h"
#include "t8_diag_switches.h"
#include "t8_cp_scope_prof.h"
#if ME1_FASE0_DIAG
#include <xxhash.h>
#endif
#ifdef LIFT_PC_SAMPLER
#include <atomic>
#include <cstdint>

namespace VideoCore {
static std::atomic<std::uint64_t> vb_calls{}, vb_same{};
static std::atomic<std::uint64_t> sync_calls{}, sync_hits{}, sync_last{}, sync_iters{};

void ReadRepeatCounters(std::uint64_t (&values)[6]) {
    values[0] = vb_calls.load(std::memory_order_relaxed);
    values[1] = vb_same.load(std::memory_order_relaxed);
    values[2] = sync_calls.load(std::memory_order_relaxed);
    values[3] = sync_hits.load(std::memory_order_relaxed);
    values[4] = sync_last.load(std::memory_order_relaxed);
    values[5] = sync_iters.load(std::memory_order_relaxed);
}
} // namespace VideoCore
#endif
#ifdef __SWITCH__
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <bit>
#if defined(T8_SYNC_FILTER_HASH) && !defined(T8_DRAW_PIPE)
#include <cstring>
#endif
#include <magic_enum/magic_enum.hpp>
#include "common/alignment.h"
#include "common/debug.h"
#include "common/scope_exit.h"
#include "core/memory.h"
#include "video_core/amdgpu/liverpool.h"
#include "t8_dirty_scanner.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/buffer_cache/memory_tracker.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"
#ifdef T8_DRAW_PIPE
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#endif
#include "t196_buffer_diag.h"
#include "t400_metrics.h"
#include "t209_growth.h"
#include "t249_oom_retry.h"

#include "t292_budget.h"
#include "t31_metrics.h"
#include "t32_drain.h"
#ifdef ME1_CP_DIFF_BENCH
static bool g_cp_ab_force_vb_rebind = false;
extern "C" void me1_cp_ab_on_vb_bind(const VkBuffer* bufs, const VkDeviceSize* offsets,
                                       const VkDeviceSize* sizes, const VkDeviceSize* strides,
                                       size_t count, int is_dyn_vtx_input);
extern "C" void me1_cp_ab_on_ib_bind(VkBuffer buf, VkDeviceSize offset, int index_type);
extern "C" void me1_cp_ab_record_guest_range(uint64_t addr, uint64_t size);
extern "C" void me1_cp_ab_reset_vb_cache(void) {
    g_cp_ab_force_vb_rebind = true;
}
#endif
#if ME1_HOST_IMPORT_BUFFERS
#include "t351_host_import.h"
#include "t8_guest_memory.h"
#include <unordered_map>
#endif
#include "commands116.h"
namespace VideoCore {
#if ME1_HOST_IMPORT_BUFFERS
static std::unordered_map<const BufferCache*,std::unique_ptr<StreamBuffer>> snapshot_pools;
static uint64_t imported_bias{},imported_size{};
#if defined(T8_SYNC_FILTER_HASH) && !defined(T8_DRAW_PIPE)
static const BufferCache* owner{};
#endif
static inline bool imported_range(const BufferCache* c,uint64_t a,uint64_t n) noexcept {return c->HasImportedBuffer() && a>=imported_bias && a-imported_bias<=imported_size && n<=imported_size-(a-imported_bias);}
#endif

static constexpr size_t DataShareBufferSize = 64_KB;
static constexpr size_t StagingBufferSize = 128_MB;
static constexpr size_t DownloadBufferSize = 32_MB;
static constexpr size_t UboStreamBufferSize = 64_MB;
static constexpr size_t DeviceBufferSize = 64_MB;

BufferCache::BufferCache(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                         AmdGpu::Liverpool* liverpool_, TextureCache& texture_cache_,
                         PageManager& tracker)
    : instance{instance_}, scheduler{scheduler_}, liverpool{liverpool_},
      memory{Core::Memory::Instance()}, texture_cache{texture_cache_},
      fault_manager{instance, scheduler, *this, CACHING_PAGEBITS, CACHING_NUMPAGES},
      staging_buffer{instance, scheduler, MemoryUsage::Upload, StagingBufferSize},
      stream_buffer{instance, scheduler, MemoryUsage::Stream, UboStreamBufferSize},
      download_buffer{instance, scheduler, MemoryUsage::Download, DownloadBufferSize},
      device_buffer{instance, scheduler, MemoryUsage::DeviceLocal, DeviceBufferSize},
      gds_buffer{instance, scheduler, MemoryUsage::DeviceLocal, 0, AllFlags, DataShareBufferSize},
      bda_pagetable_buffer{instance, scheduler, MemoryUsage::DeviceLocal,
                           0,        AllFlags,  BDA_PAGETABLE_SIZE} {
    Vulkan::SetObjectName(instance.GetDevice(), gds_buffer.Handle(), "GDS Buffer");
    Vulkan::SetObjectName(instance.GetDevice(), bda_pagetable_buffer.Handle(),
                          "BDA Page Table Buffer");

    memory_tracker = std::make_unique<MemoryTracker>(tracker);
#include "t32_pc_bank.inc"

    // Initialization is ordered on the GPU; DeviceLocal has no CPU mapping.
    gds_buffer.Fill(0, DataShareBufferSize, 0);

#if ME1_HOST_IMPORT_BUFFERS
#ifdef __SWITCH__
    void* host=T8::guest_base; imported_bias=0; imported_size=T8::guest_size;
#else
    void* host=T351::test_host; imported_bias=T351::test_bias; imported_size=T351::test_size;
#endif
    if(T351::Create(static_cast<VkPhysicalDevice>(instance.GetPhysicalDevice()),static_cast<VkDevice>(instance.GetDevice()),host,imported_size,static_cast<VkBufferUsageFlags>(AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress),T351::enabled)) {
        ASSERT_MSG(!has_imported_buffer,"BufferCache already owns a singleton imported buffer");
        auto id=slot_buffers.insert(instance,scheduler,MemoryUsage::DeviceLocal,imported_bias,AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress,imported_size,true);
        imported_buffer_id=id; has_imported_buffer=true; Register(id);
        std::fprintf(stderr,"T351_HOST_IMPORT size=%llu bda=%llx\n",(unsigned long long)imported_size,(unsigned long long)slot_buffers[id].BufferDeviceAddress());
    }
#ifdef __SWITCH__
    ASSERT_MSG(has_imported_buffer,"T351 host arena import failed");
#endif
#endif
    trigger_gc_memory = critical_gc_memory = T292::Budget();
}

BufferCache::~BufferCache() {
#if ME1_HOST_IMPORT_BUFFERS
#if defined(T8_SYNC_FILTER_HASH) && !defined(T8_DRAW_PIPE)
    if (owner == this) {
        owner = nullptr;
    }
#endif
 if(has_imported_buffer){has_imported_buffer=false; imported_buffer_id={}; { T8::Profile::FinishScope site{T8::Profile::FinishSite::Buffer}; scheduler.Finish(); }T351::Destroy();} snapshot_pools.erase(this);
#endif
}

void BufferCache::InvalidateMemory(VAddr device_addr, u64 size) {
    T8_CP_PROF_SCOPE(BufferCache_InvalidateMemory);
    if (!IsRegionRegistered(device_addr, size)) {
        return;
    }
    memory_tracker->InvalidateRegion(
        device_addr, size, [this, device_addr, size] { ReadMemory(device_addr, size, true); });
    cpu_write_epoch.fetch_add(1, std::memory_order_release);
}

void BufferCache::ReadMemory(VAddr device_addr, u64 size, bool is_write) {
    T8_CP_PROF_SCOPE(BufferCache_ReadMemory);
#if ME1_HOST_IMPORT_BUFFERS
    if(imported_range(this,device_addr,size)) {
        ++T376::read_memory_calls;
        auto run_read = [this,device_addr,size,is_write] {
            if (!gpu_modified_ranges.Intersects(device_addr,size)) {
                if(is_write) {
                    memory_tracker->MarkRegionAsCpuModified(device_addr,size);
                    cpu_write_epoch.fetch_add(1, std::memory_order_release);
                }
                return;
            }
            scheduler.EndRendering();
            vk::BufferMemoryBarrier2 barrier{.srcStageMask=vk::PipelineStageFlagBits2::eAllCommands,.srcAccessMask=vk::AccessFlagBits2::eMemoryWrite,.dstStageMask=vk::PipelineStageFlagBits2::eHost,.dstAccessMask=vk::AccessFlagBits2::eHostRead,.buffer=vk::Buffer{T351::imported.buffer},.offset=device_addr-imported_bias,.size=size};
            Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,.pBufferMemoryBarriers=&barrier});
            { T8::Profile::FinishScope site{T8::Profile::FinishSite::Buffer}; scheduler.Finish(); } ASSERT_MSG(T351::Sync(device_addr-imported_bias,size,false),"host arena invalidate failed");
            gpu_modified_ranges.Subtract(device_addr,size); memory_tracker->UnmarkRegionAsGpuModified(device_addr,size);
            if(is_write) {
                memory_tracker->MarkRegionAsCpuModified(device_addr,size);
                cpu_write_epoch.fetch_add(1, std::memory_order_release);
            }
        };
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_COHERENCE)
        if (Vulkan::DrawPipe::OnStageB()) {
            run_read();
            return;
        }
#endif
        liverpool->SendCommand<true>(std::move(run_read)); return;
    }
#endif
    auto run_read = [this, device_addr, size, is_write] {
        Buffer& buffer = slot_buffers[FindBuffer(device_addr, size)];
        // GPU-modified ranges come as many small scattered islands, so the download
        // is widened to a window around the request
        constexpr u64 WindowSize = 512_KB;
        const VAddr buf_start = buffer.CpuAddr();
        const VAddr buf_end = buf_start + buffer.SizeBytes();
        const VAddr window_start =
            std::max<VAddr>(Common::AlignDown(device_addr, WindowSize), buf_start);
        const VAddr window_end = std::min<VAddr>(
            std::max<VAddr>(window_start + WindowSize, device_addr + size), buf_end);
        DownloadBufferMemory<false>(buffer, window_start, window_end - window_start);
        if (is_write) {
            memory_tracker->MarkRegionAsCpuModified(device_addr, size);
            cpu_write_epoch.fetch_add(1, std::memory_order_release);
        }
    };
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_COHERENCE)
    if (Vulkan::DrawPipe::OnStageB()) {
        run_read();
        return;
    }
#endif
    liverpool->SendCommand<true>(std::move(run_read));
}

template <bool async>
void BufferCache::DownloadBufferMemory(Buffer& buffer, VAddr device_addr, u64 size) {
    T8_CP_PROF_SCOPE(BufferCache_DownloadBufferMemory);
    boost::container::small_vector<vk::BufferCopy, 1> copies;
    u64 total_size_bytes = 0;
    memory_tracker->ForEachDownloadRange<false>(
        device_addr, size, [&](u64 device_addr_out, u64 range_size) {
            const VAddr buffer_addr = buffer.CpuAddr();
            const auto add_download = [&](VAddr start, VAddr end) {
                const u64 new_offset = start - buffer_addr;
                const u64 new_size = end - start;
                copies.push_back(vk::BufferCopy{
                    .srcOffset = new_offset,
                    .dstOffset = total_size_bytes,
                    .size = new_size,
                });
                // Align up to avoid cache conflicts
                constexpr u64 align = 64ULL;
                constexpr u64 mask = ~(align - 1ULL);
                total_size_bytes += (new_size + align - 1) & mask;
            };
            gpu_modified_ranges.ForEachInRange(device_addr_out, range_size, add_download);
            gpu_modified_ranges.Subtract(device_addr_out, range_size);
        });
    if (total_size_bytes == 0) {
        return;
    }
    const auto [download, offset] = download_buffer.Map(total_size_bytes);
    for (auto& copy : copies) {
        // Modify copies to have the staging offset in mind
        copy.dstOffset += offset;
    }
    download_buffer.Commit();
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();
    // Synchronize prior GPU writes to this buffer before the transfer read
    const vk::BufferMemoryBarrier2 pre_barrier = {
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
        .buffer = buffer.buffer,
        .offset = 0,
        .size = buffer.SizeBytes(),
    };
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &pre_barrier,
    });
    Blackbox116::Command(cmdbuf).copyBuffer(buffer.buffer, download_buffer.Handle(), copies);
    const auto write_data = [&]() {
        auto* memory = Core::Memory::Instance();
        for (const auto& copy : copies) {
            const VAddr copy_device_addr = buffer.CpuAddr() + copy.srcOffset;
            const u64 dst_offset = copy.dstOffset - offset;
#ifdef ME1_OVERLAP_TRACE
            const bool wrote_guest =
#endif
            memory->TryWriteBacking(std::bit_cast<u8*>(copy_device_addr), download + dst_offset,
                                    copy.size);
#ifdef ME1_OVERLAP_TRACE
            if (wrote_guest && copy.size > 0) lift_overlap_trace_guest_write(5);
#endif
        }
        memory_tracker->UnmarkRegionAsGpuModified(device_addr, size);
    };
    if constexpr (async) {
        scheduler.DeferOperation(write_data);
    } else {
        { T8::Profile::FinishScope site{T8::Profile::FinishSite::Buffer}; scheduler.Finish(); }
        write_data();
    }
}

#ifdef LIFT_PC_SAMPLER
using VertexRange = std::pair<VAddr, u64>;
static Vulkan::VertexInputs<VertexRange> previous_ranges;
#endif

void BufferCache::BindVertexBuffers(
    const Vulkan::GraphicsPipeline& pipeline,
    boost::container::small_vector<vk::BufferMemoryBarrier2, 16>& barriers) {
    T8_CP_PROF_SCOPE(BufferCache_BindVertexBuffers);
#ifdef T8_DRAW_PIPE
    const auto* t8_rast = liverpool->GetRasterizer();
    const auto& regs = t8_rast ? t8_rast->Regs() : liverpool->regs;
#else
    const auto& regs = liverpool->regs;
#endif
    // T249: from here to the draw, vertex input/binding state lives in the current
    // command buffer; M1 must not switch command buffers.
    T249::OnVertexStateRecorded();
    const auto cmdbuf = scheduler.CommandBuffer();
    const u64 current_tick = scheduler.CurrentTick();
#ifdef ME1_CP_DIFF_BENCH
    if (g_cp_ab_force_vb_rebind) {
        last_vb_cmdbuf = nullptr;
        g_cp_ab_force_vb_rebind = false;
    }
#endif
    if (cmdbuf != last_vb_cmdbuf || current_tick != last_vb_tick) {
        last_vb_cmdbuf = cmdbuf;
        last_vb_tick = current_tick;
        last_vb_pipeline = nullptr;
        last_vb_vsharps.clear();
        last_vb_host_buffers.clear();
        last_vb_host_offsets.clear();
        last_vb_host_sizes.clear();
        last_vb_host_strides.clear();
    }
    bool input_matches = false;
    if (last_vb_pipeline == &pipeline && last_vb_step_rate_0 == regs.vgt_instance_step_rate_0 &&
        last_vb_step_rate_1 == regs.vgt_instance_step_rate_1) {
        const auto& fetch_shader = pipeline.GetFetchShader();
        if (!fetch_shader || fetch_shader->attributes.empty()) {
            input_matches = last_vb_vsharps.empty();
        } else if (fetch_shader->attributes.size() == last_vb_vsharps.size()) {
            const auto& vs_info = pipeline.GetStage(Shader::LogicalStage::Vertex);
            input_matches = true;
            for (size_t i = 0; i < fetch_shader->attributes.size(); ++i) {
                const auto vsharp =
                    std::bit_cast<std::array<u32, 4>>(fetch_shader->attributes[i].GetSharp(vs_info));
                if (vsharp != last_vb_vsharps[i]) {
                    input_matches = false;
                    break;
                }
            }
        }
    }

    Vulkan::VertexInputs<AmdGpu::Buffer> guest_buffers;
    if (!input_matches) {
        Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> attributes;
        Vulkan::VertexInputs<vk::VertexInputBindingDescription2EXT> bindings;
        Vulkan::VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors;
        pipeline.GetVertexInputs(attributes, bindings, divisors, guest_buffers,
                                 regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1);

        if (instance.IsVertexInputDynamicState()) {
            // Update current vertex inputs.
            cmdbuf.setVertexInputEXT(bindings, attributes);
        }

        last_vb_pipeline = &pipeline;
        last_vb_step_rate_0 = regs.vgt_instance_step_rate_0;
        last_vb_step_rate_1 = regs.vgt_instance_step_rate_1;
        last_vb_vsharps.clear();
        for (const auto& gb : guest_buffers) {
            last_vb_vsharps.push_back(std::bit_cast<std::array<u32, 4>>(gb));
        }
    } else {
        for (const auto& vsharp : last_vb_vsharps) {
            guest_buffers.push_back(std::bit_cast<AmdGpu::Buffer>(vsharp));
        }
    }

#ifdef LIFT_PC_SAMPLER
    // DrawPipe serializes renderer calls, including the fallback after a drain.
    Vulkan::VertexInputs<VertexRange> current_ranges;
    for (const auto& guest : guest_buffers) {
        current_ranges.emplace_back(guest.base_address, guest.GetSize());
    }
    const auto calls = vb_calls.fetch_add(1, std::memory_order_relaxed);
    if (calls && current_ranges == previous_ranges) {
        vb_same.fetch_add(1, std::memory_order_relaxed);
    }
    previous_ranges = current_ranges;
#endif
    if (guest_buffers.empty()) {
        // If there are no bindings, there is nothing further to do.
        return;
    }

    struct BufferRange {
        VAddr base_address;
        VAddr end_address;
        vk::Buffer vk_buffer;
        u64 offset;

        [[nodiscard]] size_t GetSize() const {
            return end_address - base_address;
        }
    };

    // Build list of ranges covering the requested buffers
    Vulkan::VertexInputs<BufferRange> ranges{};
    for (const auto& buffer : guest_buffers) {
        if (buffer.base_address != 0 && buffer.GetSize() > 0) {
#ifdef ME1_CP_DIFF_BENCH
            me1_cp_ab_record_guest_range(buffer.base_address, buffer.GetSize());
#endif
            ranges.emplace_back(buffer.base_address, buffer.base_address + buffer.GetSize());
        }
    }

    // Merge connecting ranges together
    Vulkan::VertexInputs<BufferRange> ranges_merged{};
    if (!ranges.empty()) {
        std::ranges::sort(ranges, [](const BufferRange& lhv, const BufferRange& rhv) {
            return lhv.base_address < rhv.base_address;
        });
        ranges_merged.emplace_back(ranges[0]);
        for (auto range : ranges) {
            auto& prev_range = ranges_merged.back();
            if (prev_range.end_address < range.base_address) {
                ranges_merged.emplace_back(range);
            } else {
                prev_range.end_address = std::max(prev_range.end_address, range.end_address);
            }
        }
    }

    // Map buffers for merged ranges
    for (auto& range : ranges_merged) {
        const u64 size = memory->ClampRangeSize(range.base_address, range.GetSize());
        const auto [buffer, offset] = ObtainBuffer(range.base_address, size, false);
        range.vk_buffer = buffer->buffer;
        range.offset = offset;
        if (IsRegionGpuModified(range.base_address, size)) {
            if (auto barrier =
                    buffer->GetBarrier(vk::AccessFlagBits2::eVertexAttributeRead,
                                       vk::PipelineStageFlagBits2::eVertexAttributeInput)) {
                barriers.emplace_back(*barrier);
            }
        }
    }

    // Bind vertex buffers
    Vulkan::VertexInputs<vk::Buffer> host_buffers;
    Vulkan::VertexInputs<vk::DeviceSize> host_offsets;
    Vulkan::VertexInputs<vk::DeviceSize> host_sizes;
    Vulkan::VertexInputs<vk::DeviceSize> host_strides;
    for (const auto& buffer : guest_buffers) {
        if (buffer.base_address != 0 && buffer.GetSize() > 0) {
#ifdef ME1_CP_DIFF_BENCH
            me1_cp_ab_record_guest_range(buffer.base_address, buffer.GetSize());
#endif
            const auto host_buffer_info =
                std::ranges::find_if(ranges_merged, [&](const BufferRange& range) {
                    return buffer.base_address >= range.base_address &&
                           buffer.base_address < range.end_address;
                });
            ASSERT(host_buffer_info != ranges_merged.cend());
            host_buffers.emplace_back(host_buffer_info->vk_buffer);
            host_offsets.push_back(host_buffer_info->offset + buffer.base_address -
                                   host_buffer_info->base_address);
        } else {
            host_buffers.emplace_back(VK_NULL_HANDLE);
            host_offsets.push_back(0);
        }
        host_sizes.push_back(buffer.GetSize());
        host_strides.push_back(buffer.GetStride());
    }

    const bool vb_bindings_match =
        host_buffers.size() == last_vb_host_buffers.size() &&
        std::equal(host_buffers.begin(), host_buffers.end(), last_vb_host_buffers.begin()) &&
        std::equal(host_offsets.begin(), host_offsets.end(), last_vb_host_offsets.begin()) &&
        std::equal(host_sizes.begin(), host_sizes.end(), last_vb_host_sizes.begin()) &&
        std::equal(host_strides.begin(), host_strides.end(), last_vb_host_strides.begin());
#if (ME1_NATIVE_PASS_SHADOW || ME1_NATIVE_PASS_P1_ACTIVE) && NATIVE_PASS_CORE_ENABLED
    if (me1_native_pass_on_vb_bound) {
        constexpr uint32_t kMaxCapturedVbs = 16u;
        uint64_t cap_addrs[kMaxCapturedVbs];
        uint64_t cap_handles[kMaxCapturedVbs];
        uint64_t cap_offsets[kMaxCapturedVbs];
        uint64_t cap_sizes[kMaxCapturedVbs];
        const uint32_t cap_count = std::min<uint32_t>(
            static_cast<uint32_t>(guest_buffers.size()), kMaxCapturedVbs);
        for (uint32_t i = 0; i < cap_count; ++i) {
            cap_addrs[i] = static_cast<uint64_t>(guest_buffers[i].base_address);
            cap_handles[i] = static_cast<uint64_t>(
                reinterpret_cast<uintptr_t>(static_cast<VkBuffer>(host_buffers[i])));
            cap_offsets[i] = static_cast<uint64_t>(host_offsets[i]);
            cap_sizes[i] = static_cast<uint64_t>(host_sizes[i]);
        }
        me1_native_pass_on_vb_bound(cap_addrs, cap_handles, cap_offsets, cap_sizes, cap_count);
    }
#endif
    if (vb_bindings_match) {
        return;
    }
    last_vb_host_buffers.assign(host_buffers.begin(), host_buffers.end());
    last_vb_host_offsets.assign(host_offsets.begin(), host_offsets.end());
    last_vb_host_sizes.assign(host_sizes.begin(), host_sizes.end());
    last_vb_host_strides.assign(host_strides.begin(), host_strides.end());

    const auto num_buffers = guest_buffers.size();
    if (instance.IsVertexInputDynamicState()) {
        cmdbuf.bindVertexBuffers(0, num_buffers, host_buffers.data(), host_offsets.data());
    } else {
        cmdbuf.bindVertexBuffers2(0, num_buffers, host_buffers.data(), host_offsets.data(),
                                  host_sizes.data(), host_strides.data());
    }
#ifdef ME1_CP_DIFF_BENCH
    me1_cp_ab_on_vb_bind(reinterpret_cast<const VkBuffer*>(host_buffers.data()),
                         host_offsets.data(), host_sizes.data(), host_strides.data(),
                         num_buffers, instance.IsVertexInputDynamicState() ? 1 : 0);
#endif
}

void BufferCache::BindIndexBuffer(
    u32 index_offset, boost::container::small_vector<vk::BufferMemoryBarrier2, 16>& barriers) {
    T8_CP_PROF_SCOPE(BufferCache_BindIndexBuffer);
#ifdef T8_DRAW_PIPE
    const auto* t8_rast = liverpool->GetRasterizer();
    const auto& regs = t8_rast ? t8_rast->Regs() : liverpool->regs;
#else
    const auto& regs = liverpool->regs;
#endif

    // Figure out index type and size.
    const bool is_index16 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16;
    const vk::IndexType index_type = is_index16 ? vk::IndexType::eUint16 : vk::IndexType::eUint32;
    const u32 index_size = is_index16 ? sizeof(u16) : sizeof(u32);
    const VAddr index_address =
        regs.index_base_address.Address<VAddr>() + index_offset * index_size;

    // Bind index buffer.
    const u32 index_buffer_size = regs.num_indices * index_size;
#ifdef ME1_CP_DIFF_BENCH
    me1_cp_ab_record_guest_range(index_address, index_buffer_size);
#endif
    const auto [vk_buffer, offset] = ObtainBuffer(index_address, index_buffer_size, false);
    if (IsRegionGpuModified(index_address, index_buffer_size)) {
        if (auto barrier = vk_buffer->GetBarrier(vk::AccessFlagBits2::eIndexRead,
                                                 vk::PipelineStageFlagBits2::eIndexInput)) {
            barriers.emplace_back(*barrier);
        }
    }
    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.bindIndexBuffer(vk_buffer->Handle(), offset, index_type);
#if (ME1_NATIVE_PASS_SHADOW || ME1_NATIVE_PASS_P1_ACTIVE) && NATIVE_PASS_CORE_ENABLED
    if (me1_native_pass_on_ib_bound) {
        me1_native_pass_on_ib_bound(
            static_cast<uint64_t>(index_address),
            static_cast<uint64_t>(reinterpret_cast<uintptr_t>(static_cast<VkBuffer>(vk_buffer->Handle()))),
            static_cast<uint64_t>(offset),
            static_cast<uint64_t>(index_buffer_size));
    }
#endif
#ifdef ME1_CP_DIFF_BENCH
    me1_cp_ab_on_ib_bind(static_cast<VkBuffer>(vk_buffer->Handle()), offset,
                         static_cast<int>(index_type));
#endif
}

void BufferCache::FillBuffer(VAddr address, u32 num_bytes, u32 value, bool is_gds) {
    ASSERT_MSG(address % 4 == 0, "GDS offset must be dword aligned");
    const bool uniform_bytes = ((value & 0xffu) * 0x01010101u) == value;
    if (!is_gds) {
        texture_cache.ClearMeta(address);
        if (!IsRegionGpuModified(address, num_bytes)) {
            u32* buffer = T8::GuestCast<u32*>(address);
            std::fill(buffer, buffer + num_bytes / sizeof(u32), value);
            if (uniform_bytes) {
                texture_cache.MarkUniformStencilFill(address, num_bytes, static_cast<u8>(value & 0xffu));
            } else {
                texture_cache.ClearPendingUniformStencil(address, num_bytes);
            }
            return;
        }
    }
    Buffer* buffer = [&] {
        if (is_gds) {
            return &gds_buffer;
        }
        const auto [buffer, offset] = ObtainBuffer(address, num_bytes, true);
        return buffer;
    }();
    if (is_gds) {
        scheduler.EndRendering();
        const vk::MemoryBarrier2 barrier{
            .srcStageMask=vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask=vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask=vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask=vk::AccessFlagBits2::eTransferWrite};
        Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{
            .memoryBarrierCount=1, .pMemoryBarriers=&barrier});
    }
    buffer->Fill(buffer->Offset(address), num_bytes, value);
    if (!is_gds) {
        if (uniform_bytes) {
            texture_cache.MarkUniformStencilFill(address, num_bytes, static_cast<u8>(value & 0xffu));
        } else {
            texture_cache.ClearPendingUniformStencil(address, num_bytes);
        }
    }
}

void BufferCache::CopyBuffer(VAddr dst, VAddr src, u32 num_bytes, bool dst_gds, bool src_gds) {
    if (!dst_gds && !IsRegionGpuModified(dst, num_bytes)) {
        if (!src_gds && !IsRegionGpuModified(src, num_bytes) &&
            !texture_cache.FindImageFromRange(src, num_bytes)) {
            // Both buffers were not transferred to GPU yet. Can safely copy in host memory.
            memcpy(T8::GuestCast<void*>(dst), T8::GuestCast<void*>(src), num_bytes);
            texture_cache.ClearPendingUniformStencil(dst, num_bytes);
            return;
        }
        // Without a readback there's nothing we can do with this
        // Fallback to creating dst buffer on GPU to at least have this data there
    }
    texture_cache.InvalidateMemoryFromGPU(dst, num_bytes);
    auto& src_buffer = [&] -> const Buffer& {
        if (src_gds) {
            return gds_buffer;
        }
        const auto buffer_id = FindBuffer(src, num_bytes);
        auto& buffer = slot_buffers[buffer_id];
        SynchronizeBuffer(buffer, src, num_bytes, false, true);
        return buffer;
    }();
    auto& dst_buffer = [&] -> const Buffer& {
        if (dst_gds) {
            return gds_buffer;
        }
        const auto buffer_id = FindBuffer(dst, num_bytes);
        auto& buffer = slot_buffers[buffer_id];
        SynchronizeBuffer(buffer, dst, num_bytes, true, true);
        { T1285::Written(dst, num_bytes); gpu_modified_ranges.Add(dst, num_bytes); }
        return buffer;
    }();
    const vk::BufferCopy region = {
        .srcOffset = src_buffer.Offset(src),
        .dstOffset = dst_buffer.Offset(dst),
        .size = num_bytes,
    };
    const vk::BufferMemoryBarrier2 buf_barriers_before[2] = {
        {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .buffer = dst_buffer.Handle(),
            .offset = dst_buffer.Offset(dst),
            .size = num_bytes,
        },
        {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
            .buffer = src_buffer.Handle(),
            .offset = src_buffer.Offset(src),
            .size = num_bytes,
        },
    };
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 2,
        .pBufferMemoryBarriers = buf_barriers_before,
    });
    Blackbox116::Command(cmdbuf).copyBuffer(src_buffer.Handle(), dst_buffer.Handle(), region);
    const vk::BufferMemoryBarrier2 buf_barriers_after[2] = {
        {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead,
            .buffer = dst_buffer.Handle(),
            .offset = dst_buffer.Offset(dst),
            .size = num_bytes,
        },
        {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eTransferRead,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .buffer = src_buffer.Handle(),
            .offset = src_buffer.Offset(src),
            .size = num_bytes,
        },
    };
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 2,
        .pBufferMemoryBarriers = buf_barriers_after,
    });
}

std::pair<Buffer*, u32> BufferCache::ObtainBuffer(VAddr device_addr, u32 size, bool is_written,
                                                  bool is_texel_buffer, BufferId buffer_id) {
    T8_CP_PROF_SCOPE(BufferCache_ObtainBuffer);
#if ME1_HOST_IMPORT_BUFFERS
    if(imported_range(this,device_addr,size)) {
        if (T1285::enabled && T1285::consumer && T1285::preparation && !T1285::preparation->recorded) {
            ++T1285::counts.considered;
            if (is_written || is_texel_buffer || !size || !T1285::Untouched(device_addr,size)) {
                ++T1285::counts.excluded;
            } else if (IsRegionGpuModified(device_addr,size) || gpu_modified_ranges.Intersects(device_addr,size)) {
                ++T1285::counts.dirty;
            } else if (texture_cache.FindImageFromRange(device_addr,size)) {
                ++T1285::counts.image;
            } else if (size>4*1024*1024) {
                ++T1285::counts.pressure;
            } else {
                // CPU is authoritative: no historical/pending GPU writer, image,
                // readback, DMA or writable alias. Never invalidate CPU dirty data.
                // Nonblocking Map cannot submit/advance the consumer's tick.
                auto& pool=snapshot_pools[this];
                if (!pool) pool=std::make_unique<StreamBuffer>(instance,scheduler,MemoryUsage::Stream,4*1024*1024);
                const auto [data,offset]=pool->Map(size,instance.StorageMinAlignment(),false);
                if (data) {
                    T1285::preparation->Track(pool.get(),[](void* p,uint64_t tick){
                        static_cast<StreamBuffer*>(p)->SealSnapshots(tick);
                    });
                    memory->CopySparseMemory(device_addr,data,size);
                    pool->CommitSnapshot(); // flush now; completion tick remains unresolved
                    ++T1285::counts.copied; T1285::counts.bytes+=size;
                    T1285::counts.max_copy=std::max<uint64_t>(T1285::counts.max_copy,size);
                    T1285::counts.high_offset=std::max<uint64_t>(T1285::counts.high_offset,offset+size);
                    return {pool.get(),static_cast<u32>(offset)};
                }
                ++T1285::counts.pressure;
            }
        }
        ++T400::imported_hit; T400::imported_bytes += size;
        Buffer& b=slot_buffers[imported_buffer_id]; SynchronizeBuffer(b,device_addr,size,is_written,is_texel_buffer,true);
        if(is_written){ T1285::Written(device_addr,size); gpu_modified_ranges.Add(device_addr,size); } return {&b,static_cast<u32>(device_addr-imported_bias)};
    }
#endif
    // For read-only buffers use device local stream buffer to reduce renderpass breaks.
    if (!is_written && size <= CACHING_PAGESIZE && !IsRegionGpuModified(device_addr, size)) {
        ++T400::stream_hit; T400::stream_bytes += size;
        const u64 offset = stream_buffer.Copy(device_addr, size, instance.UniformMinAlignment());
        return {&stream_buffer, offset};
    }
    if (IsBufferInvalid(buffer_id)) {
        buffer_id = FindBuffer(device_addr, size);
    }
    Buffer& buffer = slot_buffers[buffer_id];
    SynchronizeBuffer(buffer, device_addr, size, is_written, is_texel_buffer);
    if (is_written) {
        { T1285::Written(device_addr, size); gpu_modified_ranges.Add(device_addr, size); }
    }
    return {&buffer, buffer.Offset(device_addr)};
}

std::pair<Buffer*, u32> BufferCache::ObtainBufferForImage(VAddr gpu_addr, u32 size, bool gpu_written) {
    T8_CP_PROF_SCOPE(BufferCache_ObtainBufferForImage);
#if ME1_HOST_IMPORT_BUFFERS
    if(imported_range(this,gpu_addr,size)) {
        const u64 offset = gpu_addr-imported_bias;
        // GPU-only writes need no host cache maintenance. CPU dirty tracking
        // remains authoritative even if an image proxy has not seen that write.
        if (gpu_written && !IsRegionCpuModified(gpu_addr, size) &&
            !T351::NeedsStaging(offset, instance.StorageMinAlignment())) {
            ++T400::imported_hit; T400::imported_bytes += size;
            return {&slot_buffers[imported_buffer_id], static_cast<u32>(offset)};
        }
        ASSERT_MSG(T351::QueueFlush(offset,size),"host image flush queue failed");
        if (!T351::NeedsStaging(offset,instance.StorageMinAlignment())) return ObtainBuffer(gpu_addr,size,false,false);
        ASSERT_MSG(size <= StagingBufferSize,"unaligned image exceeds staging buffer");
        const bool tracker_modified = IsRegionGpuModified(gpu_addr,size);
        const bool ranges_modified = gpu_modified_ranges.Intersects(gpu_addr,size);
        if (tracker_modified || ranges_modified) {
            T400::RecordImageFinish(tracker_modified,ranges_modified);
            scheduler.EndRendering();
            vk::BufferMemoryBarrier2 barrier{.srcStageMask=vk::PipelineStageFlagBits2::eAllCommands,.srcAccessMask=vk::AccessFlagBits2::eMemoryWrite,.dstStageMask=vk::PipelineStageFlagBits2::eHost,.dstAccessMask=vk::AccessFlagBits2::eHostRead,.buffer=vk::Buffer{T351::imported.buffer},.offset=offset,.size=size};
            Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,.pBufferMemoryBarriers=&barrier});
            ++T400::finishes;
            { T8::Profile::FinishScope site{T8::Profile::FinishSite::Buffer}; scheduler.Finish(); }
            ASSERT_MSG(T351::Sync(offset,size,false),"host arena invalidate failed");
            gpu_modified_ranges.Subtract(gpu_addr,size);
            memory_tracker->UnmarkRegionAsGpuModified(gpu_addr,size);
        }
        ++T400::staging; ++T400::staging_hit; T400::staging_bytes += size;
        const auto [data, staged_offset] = staging_buffer.Map(size, instance.StorageMinAlignment());
        ASSERT_MSG(data != nullptr,"unaligned image staging allocation failed");
        memory->CopySparseMemory(gpu_addr,data,size);
        staging_buffer.Commit();
        return {&staging_buffer,static_cast<u32>(staged_offset)};
    }
#endif
    // Check if any buffer contains the full requested range.
    const BufferId buffer_id = page_table[gpu_addr >> CACHING_PAGEBITS].buffer_id;
    if (buffer_id) {
        if (Buffer& buffer = slot_buffers[buffer_id]; buffer.IsInBounds(gpu_addr, size)) {
            SynchronizeBuffer(buffer, gpu_addr, size, false, false);
            return {&buffer, buffer.Offset(gpu_addr)};
        }
    }
    // If some buffer within was GPU modified create a full buffer to avoid losing GPU data.
    if (IsRegionGpuModified(gpu_addr, size)) {
        return ObtainBuffer(gpu_addr, size, false, false);
    }
    // In all other cases, just do a CPU copy to the staging buffer.
    if (size > StagingBufferSize) return ObtainBuffer(gpu_addr, size, false, false);
    ++T400::staging_hit; T400::staging_bytes += size;
    const auto [data, offset] = staging_buffer.Map(size, instance.StorageMinAlignment());
    memory->CopySparseMemory(gpu_addr, data, size);
    staging_buffer.Commit();
    return {&staging_buffer, offset};
}

bool BufferCache::IsRegionRegistered(VAddr addr, size_t size) {
    // Check if we are missing some edge case here
    return buffer_ranges.Intersects(addr, size);
}

bool BufferCache::IsRegionCpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionCpuModified(addr, size);
}

bool BufferCache::IsRegionGpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionGpuModified(addr, size);
}

BufferId BufferCache::FindBuffer(VAddr device_addr, u32 size) {
#if ME1_HOST_IMPORT_BUFFERS
    if(imported_range(this,device_addr,size))return imported_buffer_id;
    if(has_imported_buffer && device_addr<imported_bias+imported_size && (device_addr>=imported_bias || size>imported_bias-device_addr))
        ASSERT_MSG(false,"buffer crosses host-import boundary");
#endif
    ASSERT(device_addr != 0);
    const u64 page = device_addr >> CACHING_PAGEBITS;
    const BufferId buffer_id = page_table[page].buffer_id;
    if (!buffer_id) {
        return CreateBuffer(device_addr, size);
    }
    const Buffer& buffer = slot_buffers[buffer_id];
    if (buffer.IsInBounds(device_addr, size)) {
        return buffer_id;
    }
    return CreateBuffer(device_addr, size);
}

BufferCache::OverlapResult BufferCache::ResolveOverlaps(VAddr device_addr, u32 wanted_size) {
    static constexpr int STREAM_LEAP_THRESHOLD = 16;
    const auto request_begin = device_addr;
    const auto request_end = device_addr + wanted_size;
    boost::container::small_vector<BufferId, 16> overlap_ids;
    VAddr begin = device_addr;
    VAddr end = device_addr + wanted_size;
    int stream_score = 0;
    bool has_stream_leap = false;
    const auto expand_begin = [&](VAddr add_value) {
        static constexpr VAddr min_page = CACHING_PAGESIZE + DEVICE_PAGESIZE;
        if (add_value > begin - min_page) {
            begin = min_page;
            device_addr = DEVICE_PAGESIZE;
            return;
        }
        begin -= add_value;
        device_addr = begin - CACHING_PAGESIZE;
    };
    const auto expand_end = [&](VAddr add_value) {
        static constexpr VAddr max_page = 1ULL << MemoryTracker::MAX_CPU_PAGE_BITS;
        if (add_value > max_page - end) {
            end = max_page;
            return;
        }
        end += add_value;
    };
    if (begin == 0) {
        T209::required = {begin,end};
        return OverlapResult{
            .ids = std::move(overlap_ids),
            .begin = begin,
            .end = end,
            .has_stream_leap = has_stream_leap,
        };
    }
    for (; device_addr >> CACHING_PAGEBITS < Common::DivCeil(end, CACHING_PAGESIZE);
         device_addr += CACHING_PAGESIZE) {
        const BufferId overlap_id = page_table[device_addr >> CACHING_PAGEBITS].buffer_id;
        if (!overlap_id) {
            continue;
        }
        Buffer& overlap = slot_buffers[overlap_id];
        if (overlap.is_picked) {
            continue;
        }
        overlap_ids.push_back(overlap_id);
        overlap.is_picked = true;
        const VAddr overlap_device_addr = overlap.CpuAddr();
        const bool expands_left = overlap_device_addr < begin;
        if (expands_left) {
            begin = overlap_device_addr;
        }
        const VAddr overlap_end = overlap_device_addr + overlap.SizeBytes();
        const bool expands_right = overlap_end > end;
        if (overlap_end > end) {
            end = overlap_end;
        }
        stream_score += overlap.StreamScore();
        if (stream_score > STREAM_LEAP_THRESHOLD && !has_stream_leap) {
            // When this memory region has been joined a bunch of times, we assume it's being used
            // as a stream buffer. Increase the size to skip constantly recreating buffers.
            has_stream_leap = true;
            if (T209::policy.allow && expands_right) {
                expand_end(CACHING_PAGESIZE * 128);
            }
            if (T209::policy.allow && expands_left) {
                expand_begin(CACHING_PAGESIZE * 128);
            }
        }
    }
    T209::required = T209::RequiredUnion(request_begin, request_end, overlap_ids,
        [&](BufferId id) { const auto& old = slot_buffers[id];
            return std::pair<u64,u64>{old.CpuAddr(),old.SizeBytes()}; });
    return OverlapResult{
        .ids = std::move(overlap_ids),
        .begin = begin,
        .end = end,
        .has_stream_leap = has_stream_leap,
    };
}

void BufferCache::JoinOverlap(BufferId new_buffer_id, BufferId overlap_id,
                              bool accumulate_stream_score) {
    Buffer& new_buffer = slot_buffers[new_buffer_id];
    Buffer& overlap = slot_buffers[overlap_id];
    if (accumulate_stream_score) {
        new_buffer.IncreaseStreamScore(overlap.StreamScore() + 1);
    }
    T292::Touch(&new_buffer, scheduler.CurrentTick());
    T292::Touch(&overlap, scheduler.CurrentTick());
    const size_t dst_base_offset = overlap.CpuAddr() - new_buffer.CpuAddr();
    const vk::BufferCopy copy = {
        .srcOffset = 0,
        .dstOffset = dst_base_offset,
        .size = overlap.SizeBytes(),
    };
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();

    boost::container::static_vector<vk::BufferMemoryBarrier2, 2> pre_barriers{};
    if (auto src_barrier = overlap.GetBarrier(vk::AccessFlagBits2::eTransferRead,
                                              vk::PipelineStageFlagBits2::eTransfer)) {
        pre_barriers.push_back(*src_barrier);
    }
    if (auto dst_barrier =
            new_buffer.GetBarrier(vk::AccessFlagBits2::eTransferWrite,
                                  vk::PipelineStageFlagBits2::eTransfer, dst_base_offset)) {
        pre_barriers.push_back(*dst_barrier);
    }
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = static_cast<u32>(pre_barriers.size()),
        .pBufferMemoryBarriers = pre_barriers.data(),
    });

    Blackbox116::Command(cmdbuf).copyBuffer(overlap.Handle(), new_buffer.Handle(), copy);

    boost::container::static_vector<vk::BufferMemoryBarrier2, 2> post_barriers{};
    if (auto src_barrier =
            overlap.GetBarrier(vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
                               vk::PipelineStageFlagBits2::eAllCommands)) {
        post_barriers.push_back(*src_barrier);
    }
    if (auto dst_barrier = new_buffer.GetBarrier(
            vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            vk::PipelineStageFlagBits2::eAllCommands, dst_base_offset)) {
        post_barriers.push_back(*dst_barrier);
    }
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = static_cast<u32>(post_barriers.size()),
        .pBufferMemoryBarriers = post_barriers.data(),
    });
    DeleteBuffer(overlap_id);
#ifdef ME1_CP_B2_BINDRES_SHADOW
    Me1BcBumpHandleEpoch();
#endif
}

BufferId BufferCache::CreateBuffer(VAddr device_addr, u32 wanted_size) {
    T209::PolicyScope growth_policy(instance.GetAllocator(), critical_gc_memory, wanted_size);
    T31::CheckVA(device_addr, wanted_size, CACHING_NUMPAGES * CACHING_PAGESIZE);
    const auto original_addr = device_addr;
    const auto original_size = wanted_size;
    const VAddr device_addr_end = Common::AlignUp(device_addr + wanted_size, CACHING_PAGESIZE);
    device_addr = Common::AlignDown(device_addr, CACHING_PAGESIZE);
    wanted_size = static_cast<u32>(device_addr_end - device_addr);
    const OverlapResult overlap = ResolveOverlaps(device_addr, wanted_size);
    const u32 size = static_cast<u32>(overlap.end - overlap.begin);
    auto union_begin = device_addr;
    auto union_end = device_addr_end;
    u64 overlap_bytes = 0;
    for (const auto id : overlap.ids) {
        const auto& old = slot_buffers[id];
        union_begin = std::min(union_begin, old.CpuAddr());
        union_end = std::max(union_end, old.CpuAddr() + old.SizeBytes());
        overlap_bytes += old.SizeBytes();
    }
    t196_range(original_addr, original_size, device_addr, device_addr_end,
               union_begin, union_end, overlap.begin, overlap.end,
               overlap.ids.size(), overlap_bytes, overlap.has_stream_leap,
               scheduler.CurrentTick(), scheduler.GetMasterSemaphore()->KnownGpuTick());
    const BufferId new_buffer_id =
        slot_buffers.insert(instance, scheduler, MemoryUsage::DeviceLocal, overlap.begin,
                            AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress, size);
    auto& new_buffer = slot_buffers[new_buffer_id];
    t196_lifetime("create", new_buffer_id.index, new_buffer.CpuAddr(), new_buffer.SizeBytes(), scheduler.CurrentTick(), scheduler.GetMasterSemaphore()->KnownGpuTick(), 0);
    for (const BufferId overlap_id : overlap.ids) {
        JoinOverlap(new_buffer_id, overlap_id, !overlap.has_stream_leap);
    }
    Register(new_buffer_id);
#ifdef ME1_CP_B2_BINDRES_SHADOW
    Me1BcBumpHandleEpoch();
#endif
    return new_buffer_id;
}

void BufferCache::ProcessFaultBuffer() {
    fault_manager.ProcessFaultBuffer();
}

void BufferCache::Register(BufferId buffer_id) {
    ChangeRegister<true>(buffer_id);
}

void BufferCache::Unregister(BufferId buffer_id) {
    ChangeRegister<false>(buffer_id);
}

template <bool insert>
void BufferCache::ChangeRegister(BufferId buffer_id) {
    Buffer& buffer = slot_buffers[buffer_id];
    const auto size = buffer.SizeBytes();
    const VAddr device_addr_begin = buffer.CpuAddr();
    const VAddr device_addr_end = device_addr_begin + size;
    const u64 page_begin = device_addr_begin / CACHING_PAGESIZE;
    const u64 page_end = Common::DivCeil(device_addr_end, CACHING_PAGESIZE);
    const u64 size_pages = page_end - page_begin;
    for (u64 page = page_begin; page != page_end; ++page) {
        if constexpr (insert) {
            page_table[page].buffer_id = buffer_id;
        } else {
            page_table[page].buffer_id = BufferId{};
        }
    }
    if constexpr (insert) {
        total_used_memory += Common::AlignUp(size, CACHING_PAGESIZE);
        buffer.SetLRUId(lru_cache.Insert(buffer_id, gc_tick));
        boost::container::small_vector<vk::DeviceAddress, 128> bda_addrs;
        bda_addrs.reserve(size_pages);
        for (u64 i = 0; i < size_pages; ++i) {
            vk::DeviceAddress addr = buffer.BufferDeviceAddress() + (i << CACHING_PAGEBITS);
            bda_addrs.push_back(addr);
        }
        WriteDataBuffer(bda_pagetable_buffer, page_begin * sizeof(vk::DeviceAddress),
                        bda_addrs.data(), bda_addrs.size() * sizeof(vk::DeviceAddress));
        buffer_ranges.Add(buffer.CpuAddr(), buffer.SizeBytes(), buffer_id);
    } else {
        total_used_memory -= Common::AlignUp(size, CACHING_PAGESIZE);
        lru_cache.Free(buffer.LRUId());
        const u64 offset = bda_pagetable_buffer.Offset(page_begin * sizeof(vk::DeviceAddress));
        bda_pagetable_buffer.Fill(offset, size_pages * sizeof(vk::DeviceAddress), 0);
        buffer_ranges.Subtract(buffer.CpuAddr(), buffer.SizeBytes());
    }
}

#if ME1_FASE0_DIAG
namespace {
constexpr uint64_t Fase0PageSize = 4096;
struct Fase0Page {
    VAddr address{};
    uint64_t hash{};
    bool observed{};
};
thread_local std::array<Fase0Page, 64> fase0_pages{};
thread_local size_t fase0_page_count{};
thread_local bool fase0_sample_enabled{};

void Fase0SelectPage(VAddr address) {
    if (!fase0_sample_enabled || fase0_page_count == fase0_pages.size()) return;
    const auto page = address & ~(Fase0PageSize - 1);
    auto end = fase0_pages.begin() + fase0_page_count;
    if (std::none_of(fase0_pages.begin(), end, [page](const auto& entry) {
            return entry.address == page;
        })) {
        fase0_pages[fase0_page_count++].address = page;
    }
}
} // namespace

void Fase0SamplePages(uint64_t& compared, uint64_t& changed) {
    fase0_sample_enabled = true;
    for (size_t i = 0; i < fase0_page_count; ++i) {
        auto& entry = fase0_pages[i];
        if (!T8::guest_base || !T8::Mapped(entry.address, Fase0PageSize)) {
            entry.observed = false;
            continue;
        }
        const auto* bytes = T8::GuestToHost(entry.address, Fase0PageSize);
        const auto hash = XXH3_64bits(bytes, Fase0PageSize);
        if (entry.observed) {
            ++compared;
            changed += hash != entry.hash;
        }
        entry.hash = hash;
        entry.observed = true;
    }
}
#endif

bool BufferCache::SynchronizeBuffer(Buffer& buffer, VAddr device_addr, u32 size, bool is_written,
                                    bool is_texel_buffer, bool known_imported) {
    T8_CP_PROF_SCOPE(BufferCache_SynchronizeBuffer);
#ifdef LIFT_PC_SAMPLER
    sync_calls.fetch_add(1, std::memory_order_relaxed);
#endif
#if ME1_HOST_IMPORT_BUFFERS
    if (known_imported) {
        DEBUG_ASSERT_MSG(has_imported_buffer &&
                             buffer.Handle() == slot_buffers[imported_buffer_id].Handle(),
                         "known_imported SynchronizeBuffer called with non-imported buffer");
    }
    if(known_imported || (imported_range(this,device_addr,size) && buffer.Handle()==vk::Buffer{T351::imported.buffer})) {
#if ME1_FASE0_DIAG
        Fase0SelectPage(device_addr);
#endif
        const bool use_flush_filter =
            !is_written && !is_texel_buffer && !T351::imported.host_coherent;
#if defined(T8_SYNC_FILTER_HASH) && !defined(T8_DRAW_PIPE)
        struct FlushSlot {
            VAddr addr;
            u32 size;
            u32 gen;
        };
        static FlushSlot slots[256]{};
        static bool replace_way1[128]{};
        static u32 gen = 1;
        static u64 flushed_tick{};
        static vk::CommandBuffer flushed_cmdbuf{};
        static u64 flushed_write_epoch{};
#ifdef LIFT_PC_SAMPLER
        static const FlushSlot* last_slot{};
#endif
        const auto invalidate = [&] {
            if (++gen == 0) {
                std::memset(slots, 0, sizeof(slots));
                gen = 1;
            }
#ifdef LIFT_PC_SAMPLER
            last_slot = nullptr;
#endif
        };
        const size_t bucket = ((device_addr >> 12) ^ (device_addr >> 20)) & 127;
        auto& way0 = slots[bucket * 2];
        auto& way1 = slots[bucket * 2 + 1];
        if (use_flush_filter) {
            const u64 current_tick = scheduler.CurrentTick();
            const auto cmdbuf = scheduler.CommandBuffer();
            const u64 write_epoch = cpu_write_epoch.load(std::memory_order_acquire);
            if (owner != this || current_tick != flushed_tick || cmdbuf != flushed_cmdbuf ||
                write_epoch != flushed_write_epoch) {
                owner = this;
                flushed_tick = current_tick;
                flushed_cmdbuf = cmdbuf;
                flushed_write_epoch = write_epoch;
                invalidate();
            }
            const VAddr req_end = device_addr + size;
            const auto covers = [&](const FlushSlot& slot) {
                return slot.gen == gen && slot.addr <= device_addr &&
                       req_end <= slot.addr + slot.size;
            };
            const bool hit0 = covers(way0);
            const bool hit = hit0 || covers(way1);
#ifdef LIFT_PC_SAMPLER
            sync_iters.fetch_add(hit0 ? 1 : 2, std::memory_order_relaxed);
#endif
            if (hit) {
#ifdef LIFT_PC_SAMPLER
                sync_hits.fetch_add(1, std::memory_order_relaxed);
                if (last_slot && covers(*last_slot)) {
                    sync_last.fetch_add(1, std::memory_order_relaxed);
                }
#endif
                return false;
            }
        }
#else
        if (use_flush_filter) {
            const u64 current_tick = scheduler.CurrentTick();
            const auto cmdbuf = scheduler.CommandBuffer();
            const u64 write_epoch = cpu_write_epoch.load(std::memory_order_acquire);
            if (current_tick != flushed_tick || cmdbuf != flushed_cmdbuf ||
                write_epoch != flushed_write_epoch) {
                flushed_tick = current_tick;
                flushed_cmdbuf = cmdbuf;
                flushed_write_epoch = write_epoch;
                flushed_count = 0;
                flushed_cursor = 0;
            } else {
                const VAddr req_end = device_addr + size;
                for (size_t i = 0; i < flushed_count; ++i) {
                    const auto& r = flushed_ranges[i];
                    if (r.addr <= device_addr && req_end <= r.addr + r.size) {
#ifdef LIFT_PC_SAMPLER
                        sync_hits.fetch_add(1, std::memory_order_relaxed);
                        sync_iters.fetch_add(i + 1, std::memory_order_relaxed);
                        const auto& last =
                            flushed_ranges[(flushed_cursor + FLUSH_FILTER_SIZE - 1) %
                                           FLUSH_FILTER_SIZE];
                        if (last.addr <= device_addr && req_end <= last.addr + last.size) {
                            sync_last.fetch_add(1, std::memory_order_relaxed);
                        }
#endif
                        return false;
                    }
                }
#ifdef LIFT_PC_SAMPLER
                sync_iters.fetch_add(flushed_count, std::memory_order_relaxed);
#endif
            }
        }
#endif
        memory_tracker->ForEachUploadRange(
            device_addr, size, is_written,
            [](u64 device_addr_out, u64 range_size) {
                if (!T351::imported.host_coherent) {
                    ASSERT_MSG(T351::QueueFlush(device_addr_out - imported_bias, range_size),
                               "host arena flush failed");
                }
            },
            []{});
#if defined(T8_SYNC_FILTER_HASH) && !defined(T8_DRAW_PIPE)
        if (use_flush_filter) {
            const bool use_way1 = way0.gen == gen &&
                                  (way1.gen != gen || replace_way1[bucket]);
            auto& slot = use_way1 ? way1 : way0;
            slot = {device_addr, size, gen};
            replace_way1[bucket] = !use_way1;
#ifdef LIFT_PC_SAMPLER
            last_slot = &slot;
#endif
        } else if (is_written) {
            invalidate();
        }
#else
        if (use_flush_filter) {
            flushed_ranges[flushed_cursor] = {device_addr, size};
            flushed_cursor = (flushed_cursor + 1) % FLUSH_FILTER_SIZE;
            if (flushed_count < FLUSH_FILTER_SIZE) {
                ++flushed_count;
            }
        } else if (is_written) {
            flushed_count = 0;
            flushed_cursor = 0;
        }
#endif
        if(is_texel_buffer && !is_written)return CP_UPSTREAM_MEASURE(SyncClean, SynchronizeBufferFromImage(buffer,device_addr,size));
        return false;
    }
#endif
    T292::Touch(&buffer, scheduler.CurrentTick());
    T292::Touch(&buffer, scheduler.CurrentTick());
    if (dirty_scanner) {
        dirty_scanner->Scan(device_addr, size);
    }
    boost::container::small_vector<vk::BufferCopy, 4> copies;
    size_t total_size_bytes = 0;
    VAddr buffer_start = buffer.CpuAddr();
    vk::Buffer src_buffer = VK_NULL_HANDLE;
    memory_tracker->ForEachUploadRange(
        device_addr, size, is_written,
        [&](u64 device_addr_out, u64 range_size) {
            copies.emplace_back(total_size_bytes, device_addr_out - buffer_start, range_size);
            total_size_bytes += range_size;
        },
        [&] { src_buffer = UploadCopies(buffer, copies, total_size_bytes); });

    if (src_buffer) {
        scheduler.EndRendering();
        const auto cmdbuf = scheduler.CommandBuffer();
        const vk::BufferMemoryBarrier2 pre_barrier = {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite |
                             vk::AccessFlagBits2::eTransferRead |
                             vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .buffer = buffer.Handle(),
            .offset = 0,
            .size = buffer.SizeBytes(),
        };
        const vk::BufferMemoryBarrier2 post_barrier = {
            .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            .buffer = buffer.Handle(),
            .offset = 0,
            .size = buffer.SizeBytes(),
        };
        Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
            .dependencyFlags = vk::DependencyFlagBits::eByRegion,
            .bufferMemoryBarrierCount = 1,
            .pBufferMemoryBarriers = &pre_barrier,
        });
        Blackbox116::Command(cmdbuf).copyBuffer(src_buffer, buffer.buffer, copies);
        Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
            .dependencyFlags = vk::DependencyFlagBits::eByRegion,
            .bufferMemoryBarrierCount = 1,
            .pBufferMemoryBarriers = &post_barrier,
        });
        TouchBuffer(buffer);
    }
    if (is_texel_buffer && !is_written) {
        return CP_UPSTREAM_MEASURE(SyncUpload, SynchronizeBufferFromImage(buffer, device_addr, size));
    }
    return false;
}

vk::Buffer BufferCache::UploadCopies(Buffer& buffer, std::span<vk::BufferCopy> copies,
                                     size_t total_size_bytes) {
    if (copies.empty()) {
        return VK_NULL_HANDLE;
    }
    T31::Peak(T31::staging_peak, total_size_bytes);
    const auto [staging, offset] = staging_buffer.Map(total_size_bytes);
    if (staging) {
        for (auto& copy : copies) {
            u8* const src_pointer = staging + copy.srcOffset;
            const VAddr device_addr = buffer.CpuAddr() + copy.dstOffset;
            memory->CopySparseMemory(device_addr, src_pointer, copy.size);
#ifdef T8_DIRTY_SCANNER_TEST
            if (dirty_scanner && dirty_scanner->after_copy_sparse_hook) {
                dirty_scanner->after_copy_sparse_hook(device_addr, copy.size);
            }
#endif
            T292::Touch(&buffer, scheduler.CurrentTick());
    if (dirty_scanner) {
                dirty_scanner->OnUploadStaged(device_addr, src_pointer, copy.size);
            }
            // Apply the staging offset
            copy.srcOffset += offset;
        }
        staging_buffer.Commit();
        return staging_buffer.Handle();
    } else {
        ++T31::fallback;
        // For large one time transfers use a temporary host buffer.
        auto temp_buffer =
            std::make_unique<Buffer>(instance, scheduler, MemoryUsage::Upload, 0,
                                     vk::BufferUsageFlagBits::eTransferSrc, total_size_bytes);
        const vk::Buffer src_buffer = temp_buffer->Handle();
        u8* const staging = temp_buffer->mapped_data.data();
        for (const auto& copy : copies) {
            u8* const src_pointer = staging + copy.srcOffset;
            const VAddr device_addr = buffer.CpuAddr() + copy.dstOffset;
            memory->CopySparseMemory(device_addr, src_pointer, copy.size);
#ifdef T8_DIRTY_SCANNER_TEST
            if (dirty_scanner && dirty_scanner->after_copy_sparse_hook) {
                dirty_scanner->after_copy_sparse_hook(device_addr, copy.size);
            }
#endif
            T292::Touch(&buffer, scheduler.CurrentTick());
    if (dirty_scanner) {
                dirty_scanner->OnUploadStaged(device_addr, src_pointer, copy.size);
            }
        }
        Candidate115::Retire(scheduler,[buffer = std::move(temp_buffer)]() mutable { buffer.reset(); });
        return src_buffer;
    }
}

bool BufferCache::SynchronizeBufferFromImage(Buffer& buffer, VAddr device_addr, u32 size) {
    if (auto type = texture_cache.IsMeta(device_addr)) {
        if (*type == TextureCache::MetaType::HTile) {
            static constexpr u32 ZmaskUncompressed = 0xf;
            { T1285::Written(device_addr, size); gpu_modified_ranges.Add(device_addr, size); }
            buffer.Fill(buffer.Offset(device_addr), size, ZmaskUncompressed);
            CP_UPSTREAM_COUNT(SyncHtile);
            return true;
        } else {
            LOG_WARNING(Render_Vulkan, "Unhandled metadata type {}", magic_enum::enum_name(*type));
        }
    }
    const ImageId image_id = texture_cache.FindImageFromRange(device_addr, size);
    if (!image_id) {
        CP_UPSTREAM_COUNT(SyncNoImage);
        return false;
    }
    Image& image = texture_cache.GetImage(image_id);
    ASSERT_MSG(device_addr == image.info.guest_address,
               "Texel buffer aliases image subresources {:x} : {:x}", device_addr,
               image.info.guest_address);
    const u32 buf_offset = buffer.Offset(image.info.guest_address);
    boost::container::small_vector<vk::BufferImageCopy, 8> buffer_copies;
    u32 copy_size = 0;
    for (u32 mip = 0; mip < image.info.resources.levels; mip++) {
        const auto& mip_info = image.info.mips_layout[mip];
        const u32 width = std::max(image.info.size.width >> mip, 1u);
        const u32 height = std::max(image.info.size.height >> mip, 1u);
        const u32 depth = std::max(image.info.size.depth >> mip, 1u);
        if (buf_offset + mip_info.offset + mip_info.size > buffer.SizeBytes()) {
            break;
        }
        buffer_copies.push_back(vk::BufferImageCopy{
            .bufferOffset = mip_info.offset,
            .bufferRowLength = mip_info.pitch,
            .bufferImageHeight = mip_info.height,
            .imageSubresource{
                .aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
                .mipLevel = mip,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
            .imageOffset = {0, 0, 0},
            .imageExtent = {width, height, depth},
        });
        copy_size += mip_info.size;
    }
    if (copy_size == 0) {
        return false;
    }
    auto& tile_manager = texture_cache.GetTileManager();
    { T1285::Written(device_addr, size); gpu_modified_ranges.Add(device_addr, size); }
    tile_manager.TileImage(image, buffer_copies, buffer.Handle(), buf_offset, copy_size);
    CP_UPSTREAM_COUNT(SyncCopy);
    return true;
}

void BufferCache::SynchronizeBuffersInRange(VAddr device_addr, u64 size) {
    T8_CP_PROF_SCOPE(BufferCache_SynchronizeBuffersInRange);
    const VAddr device_addr_end = device_addr + size;
    ForEachBufferInRange(device_addr, size, [&](BufferId buffer_id, Buffer& buffer) {
        RENDERER_TRACE;
        VAddr start = std::max(buffer.CpuAddr(), device_addr);
        VAddr end = std::min(buffer.CpuAddr() + buffer.SizeBytes(), device_addr_end);
        u32 size = static_cast<u32>(end - start);
        SynchronizeBuffer(buffer, start, size, false, false);

    });
}

void BufferCache::WriteDataBuffer(Buffer& buffer, VAddr address, const void* value, u32 num_bytes) {
    cpu_write_epoch.fetch_add(1, std::memory_order_release);
    T31::Peak(T31::staging_peak, num_bytes);
    vk::BufferCopy copy = {
        .srcOffset = 0,
        .dstOffset = buffer.Offset(address),
        .size = num_bytes,
    };
    vk::Buffer src_buffer = staging_buffer.Handle();
    if (num_bytes < StagingBufferSize) {
        const auto [staging, offset] = staging_buffer.Map(num_bytes);
        std::memcpy(staging, value, num_bytes);
        copy.srcOffset = offset;
        staging_buffer.Commit();
    } else {
        ++T31::fallback;
        // For large one time transfers use a temporary host buffer.
        // RenderDoc can lag quite a bit if the stream buffer is too large.
        Buffer temp_buffer{
            instance, scheduler, MemoryUsage::Upload, 0, vk::BufferUsageFlagBits::eTransferSrc,
            num_bytes};
        src_buffer = temp_buffer.Handle();
        u8* const staging = temp_buffer.mapped_data.data();
        std::memcpy(staging, value, num_bytes);
        Candidate115::Retire(scheduler,[buffer = std::move(temp_buffer)]() mutable {});
    }
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();
    const vk::BufferMemoryBarrier2 pre_barrier = {
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .buffer = buffer.Handle(),
        .offset = buffer.Offset(address),
        .size = num_bytes,
    };
    const vk::BufferMemoryBarrier2 post_barrier = {
        .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .buffer = buffer.Handle(),
        .offset = buffer.Offset(address),
        .size = num_bytes,
    };
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &pre_barrier,
    });
    Blackbox116::Command(cmdbuf).copyBuffer(src_buffer, buffer.Handle(), copy);
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &post_barrier,
    });
}

void BufferCache::RunGarbageCollector() {
    T8_CP_PROF_SCOPE(BufferCache_RunGarbageCollector);
#ifdef T292_PC_BANK
    if (T292::bank_pending) { T292::bank_pending=false; T292::bank(std::getenv("T292_PROTECTION") != nullptr); }
#endif
#ifdef __SWITCH__
    T32::Drain(scheduler, [] { return t32_pending_bytes ? t32_pending_bytes() : 0; },
        [&](uint64_t tick,uint64_t timeout) {
            auto sem=scheduler.GetMasterSemaphore()->Handle();
            vk::SemaphoreWaitInfo info{.semaphoreCount=1,.pSemaphores=&sem,.pValues=&tick};
            return scheduler.GetMasterSemaphore()->Wait(tick,timeout);
        });
#endif
    ++gc_tick;
    const auto before = T292::BlockBytes(instance.GetAllocator());
    if (!T292_BUFFER_GC || before < (T292_BUDGET_MIB ? T8::Diag::GcThreshold(T292::Budget())/2 : T32::BufferTrigger)) return;
    unsigned count = 0;
    uint64_t retired = 0;
    const bool aggressive = before >= (T292_BUDGET_MIB ? T8::Diag::GcThreshold(T292::Budget()) : T32::BufferCritical);
    const auto ticks_to_destroy = std::min<uint64_t>(aggressive ? 80 : 160, gc_tick);
    lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, [&](BufferId id) {
        Buffer& buffer = slot_buffers[id];
#if ME1_HOST_IMPORT_BUFFERS
        if(has_imported_buffer && imported_buffer_id==id)return false;
#endif
        if (buffer.is_deleted || !T292::Old(&buffer, scheduler.CurrentTick()) ||
            gpu_modified_ranges.Intersects(buffer.CpuAddr(), buffer.SizeBytes()) ||
            IsRegionGpuModified(buffer.CpuAddr(), buffer.SizeBytes())) return false;
        // Unregister immediately; physical destruction keeps exact27's deferred lifetime.
        // Every page must upload again, including bytes not rewritten by the CPU.
        memory_tracker->MarkRegionAsCpuModified(buffer.CpuAddr(), buffer.SizeBytes());
        retired += buffer.SizeBytes();
        DeleteBuffer(id);
        return ++count == 64;
    });
    if (retired) T292::RecordEvicted(retired);
    if (count) std::fprintf(stderr, "T292_GC blocks_before=%llu retired=%llu count=%u tick=%llu\n",
        (unsigned long long)before, (unsigned long long)retired, count,
        (unsigned long long)scheduler.CurrentTick());
}

void BufferCache::TouchBuffer(const Buffer& buffer) {
    lru_cache.Touch(buffer.LRUId(), gc_tick);
}

void BufferCache::DeleteBuffer(BufferId buffer_id) {
    last_vb_cmdbuf = VK_NULL_HANDLE;
    cpu_write_epoch.fetch_add(1, std::memory_order_release);
    Buffer& buffer = slot_buffers[buffer_id];
    T292::last_use.erase(&buffer);
    Unregister(buffer_id);
    const auto bytes = buffer.SizeBytes();
    const auto address = buffer.CpuAddr();
    const auto retirement = scheduler.CurrentTick();
    Blackbox116::Life(2,1,Blackbox116::Id(buffer.Handle()),0,bytes,retirement,scheduler.GetMasterSemaphore()->KnownGpuTick());
    t196_lifetime("retire", buffer_id.index, address, bytes, retirement,
                   scheduler.GetMasterSemaphore()->KnownGpuTick(), retirement);
    const auto destroy = [this, buffer_id, bytes, address, retirement] {
        Blackbox116::Life(3,1,Blackbox116::Id(slot_buffers[buffer_id].Handle()),0,bytes,scheduler.CurrentTick(),scheduler.GetMasterSemaphore()->KnownGpuTick());
        slot_buffers.erase(buffer_id);
        t196_lifetime("destroy", buffer_id.index, address, bytes, scheduler.CurrentTick(),
                       scheduler.GetMasterSemaphore()->KnownGpuTick(), retirement);
    };
    // T249: a retirement of the current draw may still be referenced by its
    // bindings; an M1 recovery moves it to a later tick instead of destroying it.
    Candidate115::Retire(scheduler,[this, destroy, epoch = T249::Epoch()]() mutable {
        if (T249::KeepYoung(epoch)) {
            ++T249::kept_young;
            scheduler.DeferOperation(std::move(destroy));
            return;
        }
        destroy();
    });
    buffer.is_deleted = true;
#ifdef ME1_CP_B2_BINDRES_SHADOW
    Me1BcBumpHandleEpoch();
#endif
}

} // namespace VideoCore

#else
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <bit>
#if defined(T8_SYNC_FILTER_HASH) && !defined(T8_DRAW_PIPE)
#include <cstring>
#endif
#include <magic_enum/magic_enum.hpp>
#include "common/alignment.h"
#include "common/debug.h"
#include "common/scope_exit.h"
#include "core/memory.h"
#include "video_core/amdgpu/liverpool.h"
#include "t8_dirty_scanner.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/buffer_cache/memory_tracker.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"
#ifdef T8_DRAW_PIPE
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#endif

#include "t292_budget.h"
#include "t31_metrics.h"
#include "t32_drain.h"
#ifdef ME1_CP_DIFF_BENCH
static bool g_cp_ab_force_vb_rebind = false;
extern "C" void me1_cp_ab_on_vb_bind(const VkBuffer* bufs, const VkDeviceSize* offsets,
                                       const VkDeviceSize* sizes, const VkDeviceSize* strides,
                                       size_t count, int is_dyn_vtx_input);
extern "C" void me1_cp_ab_on_ib_bind(VkBuffer buf, VkDeviceSize offset, int index_type);
extern "C" void me1_cp_ab_record_guest_range(uint64_t addr, uint64_t size);
extern "C" void me1_cp_ab_reset_vb_cache(void) {
    g_cp_ab_force_vb_rebind = true;
}
#endif
#if ME1_HOST_IMPORT_BUFFERS
#include "t351_host_import.h"
#include "t8_guest_memory.h"
#include <unordered_map>
#endif
namespace VideoCore {
#if ME1_HOST_IMPORT_BUFFERS
static std::unordered_map<const BufferCache*,std::unique_ptr<StreamBuffer>> snapshot_pools;
static uint64_t imported_bias{},imported_size{};
#if defined(T8_SYNC_FILTER_HASH) && !defined(T8_DRAW_PIPE)
static const BufferCache* owner{};
#endif
static inline bool imported_range(const BufferCache* c,uint64_t a,uint64_t n) noexcept {return c->HasImportedBuffer() && a>=imported_bias && a-imported_bias<=imported_size && n<=imported_size-(a-imported_bias);}
#endif

static constexpr size_t DataShareBufferSize = 64_KB;
static constexpr size_t StagingBufferSize = 128_MB;
static constexpr size_t DownloadBufferSize = 32_MB;
static constexpr size_t UboStreamBufferSize = 64_MB;
static constexpr size_t DeviceBufferSize = 64_MB;

BufferCache::BufferCache(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                         AmdGpu::Liverpool* liverpool_, TextureCache& texture_cache_,
                         PageManager& tracker)
    : instance{instance_}, scheduler{scheduler_}, liverpool{liverpool_},
      memory{Core::Memory::Instance()}, texture_cache{texture_cache_},
      fault_manager{instance, scheduler, *this, CACHING_PAGEBITS, CACHING_NUMPAGES},
      staging_buffer{instance, scheduler, MemoryUsage::Upload, StagingBufferSize},
      stream_buffer{instance, scheduler, MemoryUsage::Stream, UboStreamBufferSize},
      download_buffer{instance, scheduler, MemoryUsage::Download, DownloadBufferSize},
      device_buffer{instance, scheduler, MemoryUsage::DeviceLocal, DeviceBufferSize},
      gds_buffer{instance, scheduler, MemoryUsage::DeviceLocal, 0, AllFlags, DataShareBufferSize},
      bda_pagetable_buffer{instance, scheduler, MemoryUsage::DeviceLocal,
                           0,        AllFlags,  BDA_PAGETABLE_SIZE} {
    Vulkan::SetObjectName(instance.GetDevice(), gds_buffer.Handle(), "GDS Buffer");
    Vulkan::SetObjectName(instance.GetDevice(), bda_pagetable_buffer.Handle(),
                          "BDA Page Table Buffer");

    memory_tracker = std::make_unique<MemoryTracker>(tracker);
#include "t32_pc_bank.inc"

    // Initialization is ordered on the GPU; DeviceLocal has no CPU mapping.
    gds_buffer.Fill(0, DataShareBufferSize, 0);

#if ME1_HOST_IMPORT_BUFFERS
#ifdef __SWITCH__
    void* host=T8::guest_base; imported_bias=0; imported_size=T8::guest_size;
#else
    void* host=T351::test_host; imported_bias=T351::test_bias; imported_size=T351::test_size;
#endif
    if(T351::Create(static_cast<VkPhysicalDevice>(instance.GetPhysicalDevice()),static_cast<VkDevice>(instance.GetDevice()),host,imported_size,static_cast<VkBufferUsageFlags>(AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress),T351::enabled)) {
        ASSERT_MSG(!has_imported_buffer,"BufferCache already owns a singleton imported buffer");
        auto id=slot_buffers.insert(instance,scheduler,MemoryUsage::DeviceLocal,imported_bias,AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress,imported_size,true);
        imported_buffer_id=id; has_imported_buffer=true; Register(id);
        std::fprintf(stderr,"T351_HOST_IMPORT size=%llu bda=%llx\n",(unsigned long long)imported_size,(unsigned long long)slot_buffers[id].BufferDeviceAddress());
    }
#ifdef __SWITCH__
    ASSERT_MSG(has_imported_buffer,"T351 host arena import failed");
#endif
#endif
    trigger_gc_memory = critical_gc_memory = T8::Diag::GcThreshold(T292::Budget());
}

BufferCache::~BufferCache() {
#if ME1_HOST_IMPORT_BUFFERS
#if defined(T8_SYNC_FILTER_HASH) && !defined(T8_DRAW_PIPE)
    if (owner == this) {
        owner = nullptr;
    }
#endif
 if(has_imported_buffer){has_imported_buffer=false; imported_buffer_id={}; { T8::Profile::FinishScope site{T8::Profile::FinishSite::Buffer}; scheduler.Finish(); }T351::Destroy();} snapshot_pools.erase(this);
#endif
}

void BufferCache::InvalidateMemory(VAddr device_addr, u64 size) {
    T8_CP_PROF_SCOPE(BufferCache_InvalidateMemory);
    if (!IsRegionRegistered(device_addr, size)) {
        return;
    }
    memory_tracker->InvalidateRegion(
        device_addr, size, [this, device_addr, size] { ReadMemory(device_addr, size, true); });
    cpu_write_epoch.fetch_add(1, std::memory_order_release);
}

void BufferCache::ReadMemory(VAddr device_addr, u64 size, bool is_write) {
    T8_CP_PROF_SCOPE(BufferCache_ReadMemory);
#if ME1_HOST_IMPORT_BUFFERS
    if(imported_range(this,device_addr,size)) {
        ++T376::read_memory_calls;
        auto run_read = [this,device_addr,size,is_write] {
            if (!gpu_modified_ranges.Intersects(device_addr,size)) {
                if(is_write) {
                    memory_tracker->MarkRegionAsCpuModified(device_addr,size);
                    cpu_write_epoch.fetch_add(1, std::memory_order_release);
                }
                return;
            }
            scheduler.EndRendering();
            vk::BufferMemoryBarrier2 barrier{.srcStageMask=vk::PipelineStageFlagBits2::eAllCommands,.srcAccessMask=vk::AccessFlagBits2::eMemoryWrite,.dstStageMask=vk::PipelineStageFlagBits2::eHost,.dstAccessMask=vk::AccessFlagBits2::eHostRead,.buffer=vk::Buffer{T351::imported.buffer},.offset=device_addr-imported_bias,.size=size};
            Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,.pBufferMemoryBarriers=&barrier});
            { T8::Profile::FinishScope site{T8::Profile::FinishSite::Buffer}; scheduler.Finish(); } ASSERT_MSG(T351::Sync(device_addr-imported_bias,size,false),"host arena invalidate failed");
            gpu_modified_ranges.Subtract(device_addr,size); memory_tracker->UnmarkRegionAsGpuModified(device_addr,size);
            if(is_write) {
                memory_tracker->MarkRegionAsCpuModified(device_addr,size);
                cpu_write_epoch.fetch_add(1, std::memory_order_release);
            }
        };
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_COHERENCE)
        if (Vulkan::DrawPipe::OnStageB()) {
            run_read();
            return;
        }
#endif
        liverpool->SendCommand<true>(std::move(run_read)); return;
    }
#endif
    auto run_read = [this, device_addr, size, is_write] {
        Buffer& buffer = slot_buffers[FindBuffer(device_addr, size)];
        // GPU-modified ranges come as many small scattered islands, so the download
        // is widened to a window around the request
        constexpr u64 WindowSize = 512_KB;
        const VAddr buf_start = buffer.CpuAddr();
        const VAddr buf_end = buf_start + buffer.SizeBytes();
        const VAddr window_start =
            std::max<VAddr>(Common::AlignDown(device_addr, WindowSize), buf_start);
        const VAddr window_end = std::min<VAddr>(
            std::max<VAddr>(window_start + WindowSize, device_addr + size), buf_end);
        DownloadBufferMemory<false>(buffer, window_start, window_end - window_start);
        if (is_write) {
            memory_tracker->MarkRegionAsCpuModified(device_addr, size);
            cpu_write_epoch.fetch_add(1, std::memory_order_release);
        }
    };
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_COHERENCE)
    if (Vulkan::DrawPipe::OnStageB()) {
        run_read();
        return;
    }
#endif
    liverpool->SendCommand<true>(std::move(run_read));
}

template <bool async>
void BufferCache::DownloadBufferMemory(Buffer& buffer, VAddr device_addr, u64 size) {
    T8_CP_PROF_SCOPE(BufferCache_DownloadBufferMemory);
    boost::container::small_vector<vk::BufferCopy, 1> copies;
    u64 total_size_bytes = 0;
    memory_tracker->ForEachDownloadRange<false>(
        device_addr, size, [&](u64 device_addr_out, u64 range_size) {
            const VAddr buffer_addr = buffer.CpuAddr();
            const auto add_download = [&](VAddr start, VAddr end) {
                const u64 new_offset = start - buffer_addr;
                const u64 new_size = end - start;
                copies.push_back(vk::BufferCopy{
                    .srcOffset = new_offset,
                    .dstOffset = total_size_bytes,
                    .size = new_size,
                });
                // Align up to avoid cache conflicts
                constexpr u64 align = 64ULL;
                constexpr u64 mask = ~(align - 1ULL);
                total_size_bytes += (new_size + align - 1) & mask;
            };
            gpu_modified_ranges.ForEachInRange(device_addr_out, range_size, add_download);
            gpu_modified_ranges.Subtract(device_addr_out, range_size);
        });
    if (total_size_bytes == 0) {
        return;
    }
    const auto [download, offset] = download_buffer.Map(total_size_bytes);
    for (auto& copy : copies) {
        // Modify copies to have the staging offset in mind
        copy.dstOffset += offset;
    }
    download_buffer.Commit();
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();
    // Synchronize prior GPU writes to this buffer before the transfer read
    const vk::BufferMemoryBarrier2 pre_barrier = {
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
        .buffer = buffer.buffer,
        .offset = 0,
        .size = buffer.SizeBytes(),
    };
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &pre_barrier,
    });
    Blackbox116::Command(cmdbuf).copyBuffer(buffer.buffer, download_buffer.Handle(), copies);
    const auto write_data = [&]() {
        auto* memory = Core::Memory::Instance();
        for (const auto& copy : copies) {
            const VAddr copy_device_addr = buffer.CpuAddr() + copy.srcOffset;
            const u64 dst_offset = copy.dstOffset - offset;
#ifdef ME1_OVERLAP_TRACE
            const bool wrote_guest =
#endif
            memory->TryWriteBacking(std::bit_cast<u8*>(copy_device_addr), download + dst_offset,
                                    copy.size);
#ifdef ME1_OVERLAP_TRACE
            if (wrote_guest && copy.size > 0) lift_overlap_trace_guest_write(5);
#endif
        }
        memory_tracker->UnmarkRegionAsGpuModified(device_addr, size);
    };
    if constexpr (async) {
        scheduler.DeferOperation(write_data);
    } else {
        { T8::Profile::FinishScope site{T8::Profile::FinishSite::Buffer}; scheduler.Finish(); }
        write_data();
    }
}

#ifdef LIFT_PC_SAMPLER
using VertexRange = std::pair<VAddr, u64>;
static Vulkan::VertexInputs<VertexRange> previous_ranges;
#endif

void BufferCache::BindVertexBuffers(
    const Vulkan::GraphicsPipeline& pipeline,
    boost::container::small_vector<vk::BufferMemoryBarrier2, 16>& barriers) {
    T8_CP_PROF_SCOPE(BufferCache_BindVertexBuffers);
#ifdef T8_DRAW_PIPE
    const auto* t8_rast = liverpool->GetRasterizer();
    const auto& regs = t8_rast ? t8_rast->Regs() : liverpool->regs;
#else
    const auto& regs = liverpool->regs;
#endif
    const auto cmdbuf = scheduler.CommandBuffer();
    const u64 current_tick = scheduler.CurrentTick();
#ifdef ME1_CP_DIFF_BENCH
    if (g_cp_ab_force_vb_rebind) {
        last_vb_cmdbuf = nullptr;
        g_cp_ab_force_vb_rebind = false;
    }
#endif
    if (cmdbuf != last_vb_cmdbuf || current_tick != last_vb_tick) {
        last_vb_cmdbuf = cmdbuf;
        last_vb_tick = current_tick;
        last_vb_pipeline = nullptr;
        last_vb_vsharps.clear();
        last_vb_host_buffers.clear();
        last_vb_host_offsets.clear();
        last_vb_host_sizes.clear();
        last_vb_host_strides.clear();
    }
    bool input_matches = false;
    if (last_vb_pipeline == &pipeline && last_vb_step_rate_0 == regs.vgt_instance_step_rate_0 &&
        last_vb_step_rate_1 == regs.vgt_instance_step_rate_1) {
        const auto& fetch_shader = pipeline.GetFetchShader();
        if (!fetch_shader || fetch_shader->attributes.empty()) {
            input_matches = last_vb_vsharps.empty();
        } else if (fetch_shader->attributes.size() == last_vb_vsharps.size()) {
            const auto& vs_info = pipeline.GetStage(Shader::LogicalStage::Vertex);
            input_matches = true;
            for (size_t i = 0; i < fetch_shader->attributes.size(); ++i) {
                const auto vsharp =
                    std::bit_cast<std::array<u32, 4>>(fetch_shader->attributes[i].GetSharp(vs_info));
                if (vsharp != last_vb_vsharps[i]) {
                    input_matches = false;
                    break;
                }
            }
        }
    }

    Vulkan::VertexInputs<AmdGpu::Buffer> guest_buffers;
    if (!input_matches) {
        Vulkan::VertexInputs<vk::VertexInputAttributeDescription2EXT> attributes;
        Vulkan::VertexInputs<vk::VertexInputBindingDescription2EXT> bindings;
        Vulkan::VertexInputs<vk::VertexInputBindingDivisorDescriptionEXT> divisors;
        pipeline.GetVertexInputs(attributes, bindings, divisors, guest_buffers,
                                 regs.vgt_instance_step_rate_0, regs.vgt_instance_step_rate_1);

        if (instance.IsVertexInputDynamicState()) {
            // Update current vertex inputs.
            cmdbuf.setVertexInputEXT(bindings, attributes);
        }

        last_vb_pipeline = &pipeline;
        last_vb_step_rate_0 = regs.vgt_instance_step_rate_0;
        last_vb_step_rate_1 = regs.vgt_instance_step_rate_1;
        last_vb_vsharps.clear();
        for (const auto& gb : guest_buffers) {
            last_vb_vsharps.push_back(std::bit_cast<std::array<u32, 4>>(gb));
        }
    } else {
        for (const auto& vsharp : last_vb_vsharps) {
            guest_buffers.push_back(std::bit_cast<AmdGpu::Buffer>(vsharp));
        }
    }

#ifdef LIFT_PC_SAMPLER
    // DrawPipe serializes renderer calls, including the fallback after a drain.
    Vulkan::VertexInputs<VertexRange> current_ranges;
    for (const auto& guest : guest_buffers) {
        current_ranges.emplace_back(guest.base_address, guest.GetSize());
    }
    const auto calls = vb_calls.fetch_add(1, std::memory_order_relaxed);
    if (calls && current_ranges == previous_ranges) {
        vb_same.fetch_add(1, std::memory_order_relaxed);
    }
    previous_ranges = current_ranges;
#endif
    if (guest_buffers.empty()) {
        // If there are no bindings, there is nothing further to do.
        return;
    }

    struct BufferRange {
        VAddr base_address;
        VAddr end_address;
        vk::Buffer vk_buffer;
        u64 offset;

        [[nodiscard]] size_t GetSize() const {
            return end_address - base_address;
        }
    };

    // Build list of ranges covering the requested buffers
    Vulkan::VertexInputs<BufferRange> ranges{};
    for (const auto& buffer : guest_buffers) {
        if (buffer.base_address != 0 && buffer.GetSize() > 0) {
#ifdef ME1_CP_DIFF_BENCH
            me1_cp_ab_record_guest_range(buffer.base_address, buffer.GetSize());
#endif
            ranges.emplace_back(buffer.base_address, buffer.base_address + buffer.GetSize());
        }
    }

    // Merge connecting ranges together
    Vulkan::VertexInputs<BufferRange> ranges_merged{};
    if (!ranges.empty()) {
        std::ranges::sort(ranges, [](const BufferRange& lhv, const BufferRange& rhv) {
            return lhv.base_address < rhv.base_address;
        });
        ranges_merged.emplace_back(ranges[0]);
        for (auto range : ranges) {
            auto& prev_range = ranges_merged.back();
            if (prev_range.end_address < range.base_address) {
                ranges_merged.emplace_back(range);
            } else {
                prev_range.end_address = std::max(prev_range.end_address, range.end_address);
            }
        }
    }

    // Map buffers for merged ranges
    for (auto& range : ranges_merged) {
        const u64 size = memory->ClampRangeSize(range.base_address, range.GetSize());
        const auto [buffer, offset] = ObtainBuffer(range.base_address, size, false);
        range.vk_buffer = buffer->buffer;
        range.offset = offset;
        if (IsRegionGpuModified(range.base_address, size)) {
            if (auto barrier =
                    buffer->GetBarrier(vk::AccessFlagBits2::eVertexAttributeRead,
                                       vk::PipelineStageFlagBits2::eVertexAttributeInput)) {
                barriers.emplace_back(*barrier);
            }
        }
    }

    // Bind vertex buffers
    Vulkan::VertexInputs<vk::Buffer> host_buffers;
    Vulkan::VertexInputs<vk::DeviceSize> host_offsets;
    Vulkan::VertexInputs<vk::DeviceSize> host_sizes;
    Vulkan::VertexInputs<vk::DeviceSize> host_strides;
    for (const auto& buffer : guest_buffers) {
        if (buffer.base_address != 0 && buffer.GetSize() > 0) {
#ifdef ME1_CP_DIFF_BENCH
            me1_cp_ab_record_guest_range(buffer.base_address, buffer.GetSize());
#endif
            const auto host_buffer_info =
                std::ranges::find_if(ranges_merged, [&](const BufferRange& range) {
                    return buffer.base_address >= range.base_address &&
                           buffer.base_address < range.end_address;
                });
            ASSERT(host_buffer_info != ranges_merged.cend());
            host_buffers.emplace_back(host_buffer_info->vk_buffer);
            host_offsets.push_back(host_buffer_info->offset + buffer.base_address -
                                   host_buffer_info->base_address);
        } else {
            host_buffers.emplace_back(VK_NULL_HANDLE);
            host_offsets.push_back(0);
        }
        host_sizes.push_back(buffer.GetSize());
        host_strides.push_back(buffer.GetStride());
    }

    const bool vb_bindings_match =
        host_buffers.size() == last_vb_host_buffers.size() &&
        std::equal(host_buffers.begin(), host_buffers.end(), last_vb_host_buffers.begin()) &&
        std::equal(host_offsets.begin(), host_offsets.end(), last_vb_host_offsets.begin()) &&
        std::equal(host_sizes.begin(), host_sizes.end(), last_vb_host_sizes.begin()) &&
        std::equal(host_strides.begin(), host_strides.end(), last_vb_host_strides.begin());
#if (ME1_NATIVE_PASS_SHADOW || ME1_NATIVE_PASS_P1_ACTIVE) && NATIVE_PASS_CORE_ENABLED
    if (me1_native_pass_on_vb_bound) {
        constexpr uint32_t kMaxCapturedVbs = 16u;
        uint64_t cap_addrs[kMaxCapturedVbs];
        uint64_t cap_handles[kMaxCapturedVbs];
        uint64_t cap_offsets[kMaxCapturedVbs];
        uint64_t cap_sizes[kMaxCapturedVbs];
        const uint32_t cap_count = std::min<uint32_t>(
            static_cast<uint32_t>(guest_buffers.size()), kMaxCapturedVbs);
        for (uint32_t i = 0; i < cap_count; ++i) {
            cap_addrs[i] = static_cast<uint64_t>(guest_buffers[i].base_address);
            cap_handles[i] = static_cast<uint64_t>(
                reinterpret_cast<uintptr_t>(static_cast<VkBuffer>(host_buffers[i])));
            cap_offsets[i] = static_cast<uint64_t>(host_offsets[i]);
            cap_sizes[i] = static_cast<uint64_t>(host_sizes[i]);
        }
        me1_native_pass_on_vb_bound(cap_addrs, cap_handles, cap_offsets, cap_sizes, cap_count);
    }
#endif
    if (vb_bindings_match) {
        return;
    }
    last_vb_host_buffers.assign(host_buffers.begin(), host_buffers.end());
    last_vb_host_offsets.assign(host_offsets.begin(), host_offsets.end());
    last_vb_host_sizes.assign(host_sizes.begin(), host_sizes.end());
    last_vb_host_strides.assign(host_strides.begin(), host_strides.end());

    const auto num_buffers = guest_buffers.size();
    if (instance.IsVertexInputDynamicState()) {
        cmdbuf.bindVertexBuffers(0, num_buffers, host_buffers.data(), host_offsets.data());
    } else {
        cmdbuf.bindVertexBuffers2(0, num_buffers, host_buffers.data(), host_offsets.data(),
                                  host_sizes.data(), host_strides.data());
    }
#ifdef ME1_CP_DIFF_BENCH
    me1_cp_ab_on_vb_bind(reinterpret_cast<const VkBuffer*>(host_buffers.data()),
                         host_offsets.data(), host_sizes.data(), host_strides.data(),
                         num_buffers, instance.IsVertexInputDynamicState() ? 1 : 0);
#endif
}

void BufferCache::BindIndexBuffer(
    u32 index_offset, boost::container::small_vector<vk::BufferMemoryBarrier2, 16>& barriers) {
    T8_CP_PROF_SCOPE(BufferCache_BindIndexBuffer);
#ifdef T8_DRAW_PIPE
    const auto* t8_rast = liverpool->GetRasterizer();
    const auto& regs = t8_rast ? t8_rast->Regs() : liverpool->regs;
#else
    const auto& regs = liverpool->regs;
#endif

    // Figure out index type and size.
    const bool is_index16 = regs.index_buffer_type.index_type == AmdGpu::IndexType::Index16;
    const vk::IndexType index_type = is_index16 ? vk::IndexType::eUint16 : vk::IndexType::eUint32;
    const u32 index_size = is_index16 ? sizeof(u16) : sizeof(u32);
    const VAddr index_address =
        regs.index_base_address.Address<VAddr>() + index_offset * index_size;

    // Bind index buffer.
    const u32 index_buffer_size = regs.num_indices * index_size;
#ifdef ME1_CP_DIFF_BENCH
    me1_cp_ab_record_guest_range(index_address, index_buffer_size);
#endif
    const auto [vk_buffer, offset] = ObtainBuffer(index_address, index_buffer_size, false);
    if (IsRegionGpuModified(index_address, index_buffer_size)) {
        if (auto barrier = vk_buffer->GetBarrier(vk::AccessFlagBits2::eIndexRead,
                                                 vk::PipelineStageFlagBits2::eIndexInput)) {
            barriers.emplace_back(*barrier);
        }
    }
    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.bindIndexBuffer(vk_buffer->Handle(), offset, index_type);
#if (ME1_NATIVE_PASS_SHADOW || ME1_NATIVE_PASS_P1_ACTIVE) && NATIVE_PASS_CORE_ENABLED
    if (me1_native_pass_on_ib_bound) {
        me1_native_pass_on_ib_bound(
            static_cast<uint64_t>(index_address),
            static_cast<uint64_t>(reinterpret_cast<uintptr_t>(static_cast<VkBuffer>(vk_buffer->Handle()))),
            static_cast<uint64_t>(offset),
            static_cast<uint64_t>(index_buffer_size));
    }
#endif
#ifdef ME1_CP_DIFF_BENCH
    me1_cp_ab_on_ib_bind(static_cast<VkBuffer>(vk_buffer->Handle()), offset,
                         static_cast<int>(index_type));
#endif
}

void BufferCache::FillBuffer(VAddr address, u32 num_bytes, u32 value, bool is_gds) {
    ASSERT_MSG(address % 4 == 0, "GDS offset must be dword aligned");
    const bool uniform_bytes = ((value & 0xffu) * 0x01010101u) == value;
    if (!is_gds) {
        texture_cache.ClearMeta(address);
        if (!IsRegionGpuModified(address, num_bytes)) {
            u32* buffer = std::bit_cast<u32*>(address);
            std::fill(buffer, buffer + num_bytes / sizeof(u32), value);
            if (uniform_bytes) {
                texture_cache.MarkUniformStencilFill(address, num_bytes, static_cast<u8>(value & 0xffu));
            } else {
                texture_cache.ClearPendingUniformStencil(address, num_bytes);
            }
            return;
        }
    }
    Buffer* buffer = [&] {
        if (is_gds) {
            return &gds_buffer;
        }
        const auto [buffer, offset] = ObtainBuffer(address, num_bytes, true);
        return buffer;
    }();
    if (is_gds) {
        scheduler.EndRendering();
        const vk::MemoryBarrier2 barrier{
            .srcStageMask=vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask=vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask=vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask=vk::AccessFlagBits2::eTransferWrite};
        Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{
            .memoryBarrierCount=1, .pMemoryBarriers=&barrier});
    }
    buffer->Fill(buffer->Offset(address), num_bytes, value);
    if (!is_gds) {
        if (uniform_bytes) {
            texture_cache.MarkUniformStencilFill(address, num_bytes, static_cast<u8>(value & 0xffu));
        } else {
            texture_cache.ClearPendingUniformStencil(address, num_bytes);
        }
    }
}

void BufferCache::CopyBuffer(VAddr dst, VAddr src, u32 num_bytes, bool dst_gds, bool src_gds) {
    if (!dst_gds && !IsRegionGpuModified(dst, num_bytes)) {
        if (!src_gds && !IsRegionGpuModified(src, num_bytes) &&
            !texture_cache.FindImageFromRange(src, num_bytes)) {
            // Both buffers were not transferred to GPU yet. Can safely copy in host memory.
            memcpy(std::bit_cast<void*>(dst), std::bit_cast<void*>(src), num_bytes);
            texture_cache.ClearPendingUniformStencil(dst, num_bytes);
            return;
        }
        // Without a readback there's nothing we can do with this
        // Fallback to creating dst buffer on GPU to at least have this data there
    }
    texture_cache.InvalidateMemoryFromGPU(dst, num_bytes);
    auto& src_buffer = [&] -> const Buffer& {
        if (src_gds) {
            return gds_buffer;
        }
        const auto buffer_id = FindBuffer(src, num_bytes);
        auto& buffer = slot_buffers[buffer_id];
        SynchronizeBuffer(buffer, src, num_bytes, false, true);
        return buffer;
    }();
    auto& dst_buffer = [&] -> const Buffer& {
        if (dst_gds) {
            return gds_buffer;
        }
        const auto buffer_id = FindBuffer(dst, num_bytes);
        auto& buffer = slot_buffers[buffer_id];
        SynchronizeBuffer(buffer, dst, num_bytes, true, true);
        { T1285::Written(dst, num_bytes); gpu_modified_ranges.Add(dst, num_bytes); }
        return buffer;
    }();
    const vk::BufferCopy region = {
        .srcOffset = src_buffer.Offset(src),
        .dstOffset = dst_buffer.Offset(dst),
        .size = num_bytes,
    };
    const vk::BufferMemoryBarrier2 buf_barriers_before[2] = {
        {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .buffer = dst_buffer.Handle(),
            .offset = dst_buffer.Offset(dst),
            .size = num_bytes,
        },
        {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
            .buffer = src_buffer.Handle(),
            .offset = src_buffer.Offset(src),
            .size = num_bytes,
        },
    };
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 2,
        .pBufferMemoryBarriers = buf_barriers_before,
    });
    Blackbox116::Command(cmdbuf).copyBuffer(src_buffer.Handle(), dst_buffer.Handle(), region);
    const vk::BufferMemoryBarrier2 buf_barriers_after[2] = {
        {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead,
            .buffer = dst_buffer.Handle(),
            .offset = dst_buffer.Offset(dst),
            .size = num_bytes,
        },
        {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eTransferRead,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .buffer = src_buffer.Handle(),
            .offset = src_buffer.Offset(src),
            .size = num_bytes,
        },
    };
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 2,
        .pBufferMemoryBarriers = buf_barriers_after,
    });
}

std::pair<Buffer*, u32> BufferCache::ObtainBuffer(VAddr device_addr, u32 size, bool is_written,
                                                  bool is_texel_buffer, BufferId buffer_id) {
    T8_CP_PROF_SCOPE(BufferCache_ObtainBuffer);
#if ME1_HOST_IMPORT_BUFFERS
    if(imported_range(this,device_addr,size)) {
        if (T1285::enabled && T1285::consumer && T1285::preparation && !T1285::preparation->recorded) {
            ++T1285::counts.considered;
            if (is_written || is_texel_buffer || !size || !T1285::Untouched(device_addr,size)) {
                ++T1285::counts.excluded;
            } else if (IsRegionGpuModified(device_addr,size) || gpu_modified_ranges.Intersects(device_addr,size)) {
                ++T1285::counts.dirty;
            } else if (texture_cache.FindImageFromRange(device_addr,size)) {
                ++T1285::counts.image;
            } else if (size>4*1024*1024) {
                ++T1285::counts.pressure;
            } else {
                // CPU is authoritative: no historical/pending GPU writer, image,
                // readback, DMA or writable alias. Never invalidate CPU dirty data.
                // Nonblocking Map cannot submit/advance the consumer's tick.
                auto& pool=snapshot_pools[this];
                if (!pool) pool=std::make_unique<StreamBuffer>(instance,scheduler,MemoryUsage::Stream,4*1024*1024);
                const auto [data,offset]=pool->Map(size,instance.StorageMinAlignment(),false);
                if (data) {
                    T1285::preparation->Track(pool.get(),[](void* p,uint64_t tick){
                        static_cast<StreamBuffer*>(p)->SealSnapshots(tick);
                    });
                    memory->CopySparseMemory(device_addr,data,size);
                    pool->CommitSnapshot(); // flush now; completion tick remains unresolved
                    ++T1285::counts.copied; T1285::counts.bytes+=size;
                    T1285::counts.max_copy=std::max<uint64_t>(T1285::counts.max_copy,size);
                    T1285::counts.high_offset=std::max<uint64_t>(T1285::counts.high_offset,offset+size);
                    return {pool.get(),static_cast<u32>(offset)};
                }
                ++T1285::counts.pressure;
            }
        }
        ++T400::imported_hit; T400::imported_bytes += size;
        Buffer& b=slot_buffers[imported_buffer_id]; SynchronizeBuffer(b,device_addr,size,is_written,is_texel_buffer,true);
        if(is_written){ T1285::Written(device_addr,size); gpu_modified_ranges.Add(device_addr,size); } return {&b,static_cast<u32>(device_addr-imported_bias)};
    }
#endif
    // For read-only buffers use device local stream buffer to reduce renderpass breaks.
    if (!is_written && size <= CACHING_PAGESIZE && !IsRegionGpuModified(device_addr, size)) {
        ++T400::stream_hit; T400::stream_bytes += size;
        const u64 offset = stream_buffer.Copy(device_addr, size, instance.UniformMinAlignment());
        return {&stream_buffer, offset};
    }
    if (IsBufferInvalid(buffer_id)) {
        buffer_id = FindBuffer(device_addr, size);
    }
    Buffer& buffer = slot_buffers[buffer_id];
    SynchronizeBuffer(buffer, device_addr, size, is_written, is_texel_buffer);
    if (is_written) {
        { T1285::Written(device_addr, size); gpu_modified_ranges.Add(device_addr, size); }
    }
    return {&buffer, buffer.Offset(device_addr)};
}

std::pair<Buffer*, u32> BufferCache::ObtainBufferForImage(VAddr gpu_addr, u32 size, bool gpu_written) {
    T8_CP_PROF_SCOPE(BufferCache_ObtainBufferForImage);
#if ME1_HOST_IMPORT_BUFFERS
    if(imported_range(this,gpu_addr,size)) {
        const u64 offset = gpu_addr-imported_bias;
        // GPU-only writes need no host cache maintenance. CPU dirty tracking
        // remains authoritative even if an image proxy has not seen that write.
        if (gpu_written && !IsRegionCpuModified(gpu_addr, size) &&
            !T351::NeedsStaging(offset, instance.StorageMinAlignment())) {
            ++T400::imported_hit; T400::imported_bytes += size;
            return {&slot_buffers[imported_buffer_id], static_cast<u32>(offset)};
        }
        ASSERT_MSG(T351::QueueFlush(offset,size),"host image flush queue failed");
        if (!T351::NeedsStaging(offset,instance.StorageMinAlignment())) return ObtainBuffer(gpu_addr,size,false,false);
        ASSERT_MSG(size <= StagingBufferSize,"unaligned image exceeds staging buffer");
        const bool tracker_modified = IsRegionGpuModified(gpu_addr,size);
        const bool ranges_modified = gpu_modified_ranges.Intersects(gpu_addr,size);
        if (tracker_modified || ranges_modified) {
            T400::RecordImageFinish(tracker_modified,ranges_modified);
            scheduler.EndRendering();
            vk::BufferMemoryBarrier2 barrier{.srcStageMask=vk::PipelineStageFlagBits2::eAllCommands,.srcAccessMask=vk::AccessFlagBits2::eMemoryWrite,.dstStageMask=vk::PipelineStageFlagBits2::eHost,.dstAccessMask=vk::AccessFlagBits2::eHostRead,.buffer=vk::Buffer{T351::imported.buffer},.offset=offset,.size=size};
            Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{.bufferMemoryBarrierCount=1,.pBufferMemoryBarriers=&barrier});
            ++T400::finishes;
            { T8::Profile::FinishScope site{T8::Profile::FinishSite::Buffer}; scheduler.Finish(); }
            ASSERT_MSG(T351::Sync(offset,size,false),"host arena invalidate failed");
            gpu_modified_ranges.Subtract(gpu_addr,size);
            memory_tracker->UnmarkRegionAsGpuModified(gpu_addr,size);
        }
        ++T400::staging; ++T400::staging_hit; T400::staging_bytes += size;
        const auto [data, staged_offset] = staging_buffer.Map(size, instance.StorageMinAlignment());
        ASSERT_MSG(data != nullptr,"unaligned image staging allocation failed");
        memory->CopySparseMemory(gpu_addr,data,size);
        staging_buffer.Commit();
        return {&staging_buffer,static_cast<u32>(staged_offset)};
    }
#endif
    // Check if any buffer contains the full requested range.
    const BufferId buffer_id = page_table[gpu_addr >> CACHING_PAGEBITS].buffer_id;
    if (buffer_id) {
        if (Buffer& buffer = slot_buffers[buffer_id]; buffer.IsInBounds(gpu_addr, size)) {
            SynchronizeBuffer(buffer, gpu_addr, size, false, false);
            return {&buffer, buffer.Offset(gpu_addr)};
        }
    }
    // If some buffer within was GPU modified create a full buffer to avoid losing GPU data.
    if (IsRegionGpuModified(gpu_addr, size)) {
        return ObtainBuffer(gpu_addr, size, false, false);
    }
    // In all other cases, just do a CPU copy to the staging buffer.
    if (size > StagingBufferSize) return ObtainBuffer(gpu_addr, size, false, false);
    ++T400::staging_hit; T400::staging_bytes += size;
    const auto [data, offset] = staging_buffer.Map(size, instance.StorageMinAlignment());
    memory->CopySparseMemory(gpu_addr, data, size);
    staging_buffer.Commit();
    return {&staging_buffer, offset};
}

bool BufferCache::IsRegionRegistered(VAddr addr, size_t size) {
    // Check if we are missing some edge case here
    return buffer_ranges.Intersects(addr, size);
}

bool BufferCache::IsRegionCpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionCpuModified(addr, size);
}

bool BufferCache::IsRegionGpuModified(VAddr addr, size_t size) {
    return memory_tracker->IsRegionGpuModified(addr, size);
}

BufferId BufferCache::FindBuffer(VAddr device_addr, u32 size) {
#if ME1_HOST_IMPORT_BUFFERS
    if(imported_range(this,device_addr,size))return imported_buffer_id;
    if(has_imported_buffer && device_addr<imported_bias+imported_size && (device_addr>=imported_bias || size>imported_bias-device_addr))
        ASSERT_MSG(false,"buffer crosses host-import boundary");
#endif
    ASSERT(device_addr != 0);
    const u64 page = device_addr >> CACHING_PAGEBITS;
    const BufferId buffer_id = page_table[page].buffer_id;
    if (!buffer_id) {
        return CreateBuffer(device_addr, size);
    }
    const Buffer& buffer = slot_buffers[buffer_id];
    if (buffer.IsInBounds(device_addr, size)) {
        return buffer_id;
    }
    return CreateBuffer(device_addr, size);
}

BufferCache::OverlapResult BufferCache::ResolveOverlaps(VAddr device_addr, u32 wanted_size) {
    static constexpr int STREAM_LEAP_THRESHOLD = 16;
    boost::container::small_vector<BufferId, 16> overlap_ids;
    VAddr begin = device_addr;
    VAddr end = device_addr + wanted_size;
    int stream_score = 0;
    bool has_stream_leap = false;
    const auto expand_begin = [&](VAddr add_value) {
        static constexpr VAddr min_page = CACHING_PAGESIZE + DEVICE_PAGESIZE;
        if (add_value > begin - min_page) {
            begin = min_page;
            device_addr = DEVICE_PAGESIZE;
            return;
        }
        begin -= add_value;
        device_addr = begin - CACHING_PAGESIZE;
    };
    const auto expand_end = [&](VAddr add_value) {
        static constexpr VAddr max_page = 1ULL << MemoryTracker::MAX_CPU_PAGE_BITS;
        if (add_value > max_page - end) {
            end = max_page;
            return;
        }
        end += add_value;
    };
    if (begin == 0) {
        return OverlapResult{
            .ids = std::move(overlap_ids),
            .begin = begin,
            .end = end,
            .has_stream_leap = has_stream_leap,
        };
    }
    for (; device_addr >> CACHING_PAGEBITS < Common::DivCeil(end, CACHING_PAGESIZE);
         device_addr += CACHING_PAGESIZE) {
        const BufferId overlap_id = page_table[device_addr >> CACHING_PAGEBITS].buffer_id;
        if (!overlap_id) {
            continue;
        }
        Buffer& overlap = slot_buffers[overlap_id];
        if (overlap.is_picked) {
            continue;
        }
        overlap_ids.push_back(overlap_id);
        overlap.is_picked = true;
        const VAddr overlap_device_addr = overlap.CpuAddr();
        const bool expands_left = overlap_device_addr < begin;
        if (expands_left) {
            begin = overlap_device_addr;
        }
        const VAddr overlap_end = overlap_device_addr + overlap.SizeBytes();
        const bool expands_right = overlap_end > end;
        if (overlap_end > end) {
            end = overlap_end;
        }
        stream_score += overlap.StreamScore();
        if (stream_score > STREAM_LEAP_THRESHOLD && !has_stream_leap) {
            // When this memory region has been joined a bunch of times, we assume it's being used
            // as a stream buffer. Increase the size to skip constantly recreating buffers.
            has_stream_leap = true;
            if (expands_right) {
                expand_end(CACHING_PAGESIZE * 128);
            }
            if (expands_left) {
                expand_begin(CACHING_PAGESIZE * 128);
            }
        }
    }
    return OverlapResult{
        .ids = std::move(overlap_ids),
        .begin = begin,
        .end = end,
        .has_stream_leap = has_stream_leap,
    };
}

void BufferCache::JoinOverlap(BufferId new_buffer_id, BufferId overlap_id,
                              bool accumulate_stream_score) {
    Buffer& new_buffer = slot_buffers[new_buffer_id];
    Buffer& overlap = slot_buffers[overlap_id];
    if (accumulate_stream_score) {
        new_buffer.IncreaseStreamScore(overlap.StreamScore() + 1);
    }
    T292::Touch(&new_buffer, scheduler.CurrentTick());
    T292::Touch(&overlap, scheduler.CurrentTick());
    const size_t dst_base_offset = overlap.CpuAddr() - new_buffer.CpuAddr();
    const vk::BufferCopy copy = {
        .srcOffset = 0,
        .dstOffset = dst_base_offset,
        .size = overlap.SizeBytes(),
    };
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();

    boost::container::static_vector<vk::BufferMemoryBarrier2, 2> pre_barriers{};
    if (auto src_barrier = overlap.GetBarrier(vk::AccessFlagBits2::eTransferRead,
                                              vk::PipelineStageFlagBits2::eTransfer)) {
        pre_barriers.push_back(*src_barrier);
    }
    if (auto dst_barrier =
            new_buffer.GetBarrier(vk::AccessFlagBits2::eTransferWrite,
                                  vk::PipelineStageFlagBits2::eTransfer, dst_base_offset)) {
        pre_barriers.push_back(*dst_barrier);
    }
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = static_cast<u32>(pre_barriers.size()),
        .pBufferMemoryBarriers = pre_barriers.data(),
    });

    Blackbox116::Command(cmdbuf).copyBuffer(overlap.Handle(), new_buffer.Handle(), copy);

    boost::container::static_vector<vk::BufferMemoryBarrier2, 2> post_barriers{};
    if (auto src_barrier =
            overlap.GetBarrier(vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
                               vk::PipelineStageFlagBits2::eAllCommands)) {
        post_barriers.push_back(*src_barrier);
    }
    if (auto dst_barrier = new_buffer.GetBarrier(
            vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            vk::PipelineStageFlagBits2::eAllCommands, dst_base_offset)) {
        post_barriers.push_back(*dst_barrier);
    }
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = static_cast<u32>(post_barriers.size()),
        .pBufferMemoryBarriers = post_barriers.data(),
    });
    DeleteBuffer(overlap_id);
#ifdef ME1_CP_B2_BINDRES_SHADOW
    Me1BcBumpHandleEpoch();
#endif
}

BufferId BufferCache::CreateBuffer(VAddr device_addr, u32 wanted_size) {
    const VAddr device_addr_end = Common::AlignUp(device_addr + wanted_size, CACHING_PAGESIZE);
    device_addr = Common::AlignDown(device_addr, CACHING_PAGESIZE);
    wanted_size = static_cast<u32>(device_addr_end - device_addr);
    const OverlapResult overlap = ResolveOverlaps(device_addr, wanted_size);
    const u32 size = static_cast<u32>(overlap.end - overlap.begin);
    const BufferId new_buffer_id =
        slot_buffers.insert(instance, scheduler, MemoryUsage::DeviceLocal, overlap.begin,
                            AllFlags | vk::BufferUsageFlagBits::eShaderDeviceAddress, size);
    auto& new_buffer = slot_buffers[new_buffer_id];
    for (const BufferId overlap_id : overlap.ids) {
        JoinOverlap(new_buffer_id, overlap_id, !overlap.has_stream_leap);
    }
    Register(new_buffer_id);
#ifdef ME1_CP_B2_BINDRES_SHADOW
    Me1BcBumpHandleEpoch();
#endif
    return new_buffer_id;
}

void BufferCache::ProcessFaultBuffer() {
    fault_manager.ProcessFaultBuffer();
}

void BufferCache::Register(BufferId buffer_id) {
    ChangeRegister<true>(buffer_id);
}

void BufferCache::Unregister(BufferId buffer_id) {
    ChangeRegister<false>(buffer_id);
}

template <bool insert>
void BufferCache::ChangeRegister(BufferId buffer_id) {
    Buffer& buffer = slot_buffers[buffer_id];
    const auto size = buffer.SizeBytes();
    const VAddr device_addr_begin = buffer.CpuAddr();
    const VAddr device_addr_end = device_addr_begin + size;
    const u64 page_begin = device_addr_begin / CACHING_PAGESIZE;
    const u64 page_end = Common::DivCeil(device_addr_end, CACHING_PAGESIZE);
    const u64 size_pages = page_end - page_begin;
    for (u64 page = page_begin; page != page_end; ++page) {
        if constexpr (insert) {
            page_table[page].buffer_id = buffer_id;
        } else {
            page_table[page].buffer_id = BufferId{};
        }
    }
    if constexpr (insert) {
        total_used_memory += Common::AlignUp(size, CACHING_PAGESIZE);
        buffer.SetLRUId(lru_cache.Insert(buffer_id, gc_tick));
        boost::container::small_vector<vk::DeviceAddress, 128> bda_addrs;
        bda_addrs.reserve(size_pages);
        for (u64 i = 0; i < size_pages; ++i) {
            vk::DeviceAddress addr = buffer.BufferDeviceAddress() + (i << CACHING_PAGEBITS);
            bda_addrs.push_back(addr);
        }
        WriteDataBuffer(bda_pagetable_buffer, page_begin * sizeof(vk::DeviceAddress),
                        bda_addrs.data(), bda_addrs.size() * sizeof(vk::DeviceAddress));
        buffer_ranges.Add(buffer.CpuAddr(), buffer.SizeBytes(), buffer_id);
    } else {
        total_used_memory -= Common::AlignUp(size, CACHING_PAGESIZE);
        lru_cache.Free(buffer.LRUId());
        const u64 offset = bda_pagetable_buffer.Offset(page_begin * sizeof(vk::DeviceAddress));
        bda_pagetable_buffer.Fill(offset, size_pages * sizeof(vk::DeviceAddress), 0);
        buffer_ranges.Subtract(buffer.CpuAddr(), buffer.SizeBytes());
    }
}

bool BufferCache::SynchronizeBuffer(Buffer& buffer, VAddr device_addr, u32 size, bool is_written,
                                    bool is_texel_buffer, bool known_imported) {
    T8_CP_PROF_SCOPE(BufferCache_SynchronizeBuffer);
#ifdef LIFT_PC_SAMPLER
    sync_calls.fetch_add(1, std::memory_order_relaxed);
#endif
#if ME1_HOST_IMPORT_BUFFERS
    if (known_imported) {
        DEBUG_ASSERT_MSG(has_imported_buffer &&
                             buffer.Handle() == slot_buffers[imported_buffer_id].Handle(),
                         "known_imported SynchronizeBuffer called with non-imported buffer");
    }
    if(known_imported || (imported_range(this,device_addr,size) && buffer.Handle()==vk::Buffer{T351::imported.buffer})) {
        const bool use_flush_filter =
            !is_written && !is_texel_buffer && !T351::imported.host_coherent;
#if defined(T8_SYNC_FILTER_HASH) && !defined(T8_DRAW_PIPE)
        struct FlushSlot {
            VAddr addr;
            u32 size;
            u32 gen;
        };
        static FlushSlot slots[256]{};
        static bool replace_way1[128]{};
        static u32 gen = 1;
        static u64 flushed_tick{};
        static vk::CommandBuffer flushed_cmdbuf{};
        static u64 flushed_write_epoch{};
#ifdef LIFT_PC_SAMPLER
        static const FlushSlot* last_slot{};
#endif
        const auto invalidate = [&] {
            if (++gen == 0) {
                std::memset(slots, 0, sizeof(slots));
                gen = 1;
            }
#ifdef LIFT_PC_SAMPLER
            last_slot = nullptr;
#endif
        };
        const size_t bucket = ((device_addr >> 12) ^ (device_addr >> 20)) & 127;
        auto& way0 = slots[bucket * 2];
        auto& way1 = slots[bucket * 2 + 1];
        if (use_flush_filter) {
            const u64 current_tick = scheduler.CurrentTick();
            const auto cmdbuf = scheduler.CommandBuffer();
            const u64 write_epoch = cpu_write_epoch.load(std::memory_order_acquire);
            if (owner != this || current_tick != flushed_tick || cmdbuf != flushed_cmdbuf ||
                write_epoch != flushed_write_epoch) {
                owner = this;
                flushed_tick = current_tick;
                flushed_cmdbuf = cmdbuf;
                flushed_write_epoch = write_epoch;
                invalidate();
            }
            const VAddr req_end = device_addr + size;
            const auto covers = [&](const FlushSlot& slot) {
                return slot.gen == gen && slot.addr <= device_addr &&
                       req_end <= slot.addr + slot.size;
            };
            const bool hit0 = covers(way0);
            const bool hit = hit0 || covers(way1);
#ifdef LIFT_PC_SAMPLER
            sync_iters.fetch_add(hit0 ? 1 : 2, std::memory_order_relaxed);
#endif
            if (hit) {
#ifdef LIFT_PC_SAMPLER
                sync_hits.fetch_add(1, std::memory_order_relaxed);
                if (last_slot && covers(*last_slot)) {
                    sync_last.fetch_add(1, std::memory_order_relaxed);
                }
#endif
                return false;
            }
        }
#else
        if (use_flush_filter) {
            const u64 current_tick = scheduler.CurrentTick();
            const auto cmdbuf = scheduler.CommandBuffer();
            const u64 write_epoch = cpu_write_epoch.load(std::memory_order_acquire);
            if (current_tick != flushed_tick || cmdbuf != flushed_cmdbuf ||
                write_epoch != flushed_write_epoch) {
                flushed_tick = current_tick;
                flushed_cmdbuf = cmdbuf;
                flushed_write_epoch = write_epoch;
                flushed_count = 0;
                flushed_cursor = 0;
            } else {
                const VAddr req_end = device_addr + size;
                for (size_t i = 0; i < flushed_count; ++i) {
                    const auto& r = flushed_ranges[i];
                    if (r.addr <= device_addr && req_end <= r.addr + r.size) {
#ifdef LIFT_PC_SAMPLER
                        sync_hits.fetch_add(1, std::memory_order_relaxed);
                        sync_iters.fetch_add(i + 1, std::memory_order_relaxed);
                        const auto& last =
                            flushed_ranges[(flushed_cursor + FLUSH_FILTER_SIZE - 1) %
                                           FLUSH_FILTER_SIZE];
                        if (last.addr <= device_addr && req_end <= last.addr + last.size) {
                            sync_last.fetch_add(1, std::memory_order_relaxed);
                        }
#endif
                        return false;
                    }
                }
#ifdef LIFT_PC_SAMPLER
                sync_iters.fetch_add(flushed_count, std::memory_order_relaxed);
#endif
            }
        }
#endif
        memory_tracker->ForEachUploadRange(
            device_addr, size, is_written,
            [](u64 device_addr_out, u64 range_size) {
                if (!T351::imported.host_coherent) {
                    ASSERT_MSG(T351::QueueFlush(device_addr_out - imported_bias, range_size),
                               "host arena flush failed");
                }
            },
            []{});
#if defined(T8_SYNC_FILTER_HASH) && !defined(T8_DRAW_PIPE)
        if (use_flush_filter) {
            const bool use_way1 = way0.gen == gen &&
                                  (way1.gen != gen || replace_way1[bucket]);
            auto& slot = use_way1 ? way1 : way0;
            slot = {device_addr, size, gen};
            replace_way1[bucket] = !use_way1;
#ifdef LIFT_PC_SAMPLER
            last_slot = &slot;
#endif
        } else if (is_written) {
            invalidate();
        }
#else
        if (use_flush_filter) {
            flushed_ranges[flushed_cursor] = {device_addr, size};
            flushed_cursor = (flushed_cursor + 1) % FLUSH_FILTER_SIZE;
            if (flushed_count < FLUSH_FILTER_SIZE) {
                ++flushed_count;
            }
        } else if (is_written) {
            flushed_count = 0;
            flushed_cursor = 0;
        }
#endif
        if(is_texel_buffer && !is_written)return CP_UPSTREAM_MEASURE(SyncClean, SynchronizeBufferFromImage(buffer,device_addr,size));
        return false;
    }
#endif
    T292::Touch(&buffer, scheduler.CurrentTick());
    T292::Touch(&buffer, scheduler.CurrentTick());
    if (dirty_scanner) {
        dirty_scanner->Scan(device_addr, size);
    }
    boost::container::small_vector<vk::BufferCopy, 4> copies;
    size_t total_size_bytes = 0;
    VAddr buffer_start = buffer.CpuAddr();
    vk::Buffer src_buffer = VK_NULL_HANDLE;
    memory_tracker->ForEachUploadRange(
        device_addr, size, is_written,
        [&](u64 device_addr_out, u64 range_size) {
            copies.emplace_back(total_size_bytes, device_addr_out - buffer_start, range_size);
            total_size_bytes += range_size;
        },
        [&] { src_buffer = UploadCopies(buffer, copies, total_size_bytes); });

    if (src_buffer) {
        scheduler.EndRendering();
        const auto cmdbuf = scheduler.CommandBuffer();
        const vk::BufferMemoryBarrier2 pre_barrier = {
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite |
                             vk::AccessFlagBits2::eTransferRead |
                             vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .buffer = buffer.Handle(),
            .offset = 0,
            .size = buffer.SizeBytes(),
        };
        const vk::BufferMemoryBarrier2 post_barrier = {
            .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
            .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
            .buffer = buffer.Handle(),
            .offset = 0,
            .size = buffer.SizeBytes(),
        };
        Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
            .dependencyFlags = vk::DependencyFlagBits::eByRegion,
            .bufferMemoryBarrierCount = 1,
            .pBufferMemoryBarriers = &pre_barrier,
        });
        Blackbox116::Command(cmdbuf).copyBuffer(src_buffer, buffer.buffer, copies);
        Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
            .dependencyFlags = vk::DependencyFlagBits::eByRegion,
            .bufferMemoryBarrierCount = 1,
            .pBufferMemoryBarriers = &post_barrier,
        });
        TouchBuffer(buffer);
    }
    if (is_texel_buffer && !is_written) {
        return CP_UPSTREAM_MEASURE(SyncUpload, SynchronizeBufferFromImage(buffer, device_addr, size));
    }
    return false;
}

vk::Buffer BufferCache::UploadCopies(Buffer& buffer, std::span<vk::BufferCopy> copies,
                                     size_t total_size_bytes) {
    if (copies.empty()) {
        return VK_NULL_HANDLE;
    }
    T31::Peak(T31::staging_peak, total_size_bytes);
    const auto [staging, offset] = staging_buffer.Map(total_size_bytes);
    if (staging) {
        for (auto& copy : copies) {
            u8* const src_pointer = staging + copy.srcOffset;
            const VAddr device_addr = buffer.CpuAddr() + copy.dstOffset;
            memory->CopySparseMemory(device_addr, src_pointer, copy.size);
#ifdef T8_DIRTY_SCANNER_TEST
            if (dirty_scanner && dirty_scanner->after_copy_sparse_hook) {
                dirty_scanner->after_copy_sparse_hook(device_addr, copy.size);
            }
#endif
            T292::Touch(&buffer, scheduler.CurrentTick());
    if (dirty_scanner) {
                dirty_scanner->OnUploadStaged(device_addr, src_pointer, copy.size);
            }
            // Apply the staging offset
            copy.srcOffset += offset;
        }
        staging_buffer.Commit();
        return staging_buffer.Handle();
    } else {
        ++T31::fallback;
        // For large one time transfers use a temporary host buffer.
        auto temp_buffer =
            std::make_unique<Buffer>(instance, scheduler, MemoryUsage::Upload, 0,
                                     vk::BufferUsageFlagBits::eTransferSrc, total_size_bytes);
        const vk::Buffer src_buffer = temp_buffer->Handle();
        u8* const staging = temp_buffer->mapped_data.data();
        for (const auto& copy : copies) {
            u8* const src_pointer = staging + copy.srcOffset;
            const VAddr device_addr = buffer.CpuAddr() + copy.dstOffset;
            memory->CopySparseMemory(device_addr, src_pointer, copy.size);
#ifdef T8_DIRTY_SCANNER_TEST
            if (dirty_scanner && dirty_scanner->after_copy_sparse_hook) {
                dirty_scanner->after_copy_sparse_hook(device_addr, copy.size);
            }
#endif
            T292::Touch(&buffer, scheduler.CurrentTick());
    if (dirty_scanner) {
                dirty_scanner->OnUploadStaged(device_addr, src_pointer, copy.size);
            }
        }
        Candidate115::Retire(scheduler,[buffer = std::move(temp_buffer)]() mutable { buffer.reset(); });
        return src_buffer;
    }
}

bool BufferCache::SynchronizeBufferFromImage(Buffer& buffer, VAddr device_addr, u32 size) {
    if (auto type = texture_cache.IsMeta(device_addr)) {
        if (*type == TextureCache::MetaType::HTile) {
            static constexpr u32 ZmaskUncompressed = 0xf;
            { T1285::Written(device_addr, size); gpu_modified_ranges.Add(device_addr, size); }
            buffer.Fill(buffer.Offset(device_addr), size, ZmaskUncompressed);
            CP_UPSTREAM_COUNT(SyncHtile);
            return true;
        } else {
            LOG_WARNING(Render_Vulkan, "Unhandled metadata type {}", magic_enum::enum_name(*type));
        }
    }
    const ImageId image_id = texture_cache.FindImageFromRange(device_addr, size);
    if (!image_id) {
        CP_UPSTREAM_COUNT(SyncNoImage);
        return false;
    }
    Image& image = texture_cache.GetImage(image_id);
    ASSERT_MSG(device_addr == image.info.guest_address,
               "Texel buffer aliases image subresources {:x} : {:x}", device_addr,
               image.info.guest_address);
    const u32 buf_offset = buffer.Offset(image.info.guest_address);
    boost::container::small_vector<vk::BufferImageCopy, 8> buffer_copies;
    u32 copy_size = 0;
    for (u32 mip = 0; mip < image.info.resources.levels; mip++) {
        const auto& mip_info = image.info.mips_layout[mip];
        const u32 width = std::max(image.info.size.width >> mip, 1u);
        const u32 height = std::max(image.info.size.height >> mip, 1u);
        const u32 depth = std::max(image.info.size.depth >> mip, 1u);
        if (buf_offset + mip_info.offset + mip_info.size > buffer.SizeBytes()) {
            break;
        }
        buffer_copies.push_back(vk::BufferImageCopy{
            .bufferOffset = mip_info.offset,
            .bufferRowLength = mip_info.pitch,
            .bufferImageHeight = mip_info.height,
            .imageSubresource{
                .aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
                .mipLevel = mip,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
            .imageOffset = {0, 0, 0},
            .imageExtent = {width, height, depth},
        });
        copy_size += mip_info.size;
    }
    if (copy_size == 0) {
        return false;
    }
    auto& tile_manager = texture_cache.GetTileManager();
    { T1285::Written(device_addr, size); gpu_modified_ranges.Add(device_addr, size); }
    tile_manager.TileImage(image, buffer_copies, buffer.Handle(), buf_offset, copy_size);
    CP_UPSTREAM_COUNT(SyncCopy);
    return true;
}

void BufferCache::SynchronizeBuffersInRange(VAddr device_addr, u64 size) {
    T8_CP_PROF_SCOPE(BufferCache_SynchronizeBuffersInRange);
    const VAddr device_addr_end = device_addr + size;
    ForEachBufferInRange(device_addr, size, [&](BufferId buffer_id, Buffer& buffer) {
        RENDERER_TRACE;
        VAddr start = std::max(buffer.CpuAddr(), device_addr);
        VAddr end = std::min(buffer.CpuAddr() + buffer.SizeBytes(), device_addr_end);
        u32 size = static_cast<u32>(end - start);
        SynchronizeBuffer(buffer, start, size, false, false);

    });
}

void BufferCache::WriteDataBuffer(Buffer& buffer, VAddr address, const void* value, u32 num_bytes) {
    cpu_write_epoch.fetch_add(1, std::memory_order_release);
    T31::Peak(T31::staging_peak, num_bytes);
    vk::BufferCopy copy = {
        .srcOffset = 0,
        .dstOffset = buffer.Offset(address),
        .size = num_bytes,
    };
    vk::Buffer src_buffer = staging_buffer.Handle();
    if (num_bytes < StagingBufferSize) {
        const auto [staging, offset] = staging_buffer.Map(num_bytes);
        std::memcpy(staging, value, num_bytes);
        copy.srcOffset = offset;
        staging_buffer.Commit();
    } else {
        ++T31::fallback;
        // For large one time transfers use a temporary host buffer.
        // RenderDoc can lag quite a bit if the stream buffer is too large.
        Buffer temp_buffer{
            instance, scheduler, MemoryUsage::Upload, 0, vk::BufferUsageFlagBits::eTransferSrc,
            num_bytes};
        src_buffer = temp_buffer.Handle();
        u8* const staging = temp_buffer.mapped_data.data();
        std::memcpy(staging, value, num_bytes);
        Candidate115::Retire(scheduler,[buffer = std::move(temp_buffer)]() mutable {});
    }
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();
    const vk::BufferMemoryBarrier2 pre_barrier = {
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .buffer = buffer.Handle(),
        .offset = buffer.Offset(address),
        .size = num_bytes,
    };
    const vk::BufferMemoryBarrier2 post_barrier = {
        .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .buffer = buffer.Handle(),
        .offset = buffer.Offset(address),
        .size = num_bytes,
    };
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &pre_barrier,
    });
    Blackbox116::Command(cmdbuf).copyBuffer(src_buffer, buffer.Handle(), copy);
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &post_barrier,
    });
}

void BufferCache::RunGarbageCollector() {
    T8_CP_PROF_SCOPE(BufferCache_RunGarbageCollector);
#ifdef T292_PC_BANK
    if (T292::bank_pending) { T292::bank_pending=false; T292::bank(std::getenv("T292_PROTECTION") != nullptr); }
#endif
#ifdef __SWITCH__
    T32::Drain(scheduler, [] { return t32_pending_bytes ? t32_pending_bytes() : 0; },
        [&](uint64_t tick,uint64_t timeout) {
            auto sem=scheduler.GetMasterSemaphore()->Handle();
            vk::SemaphoreWaitInfo info{.semaphoreCount=1,.pSemaphores=&sem,.pValues=&tick};
            return scheduler.GetMasterSemaphore()->Wait(tick,timeout);
        });
#endif
    ++gc_tick;
    const auto before = T292::BlockBytes(instance.GetAllocator());
    if (!T292_BUFFER_GC || before < (T292_BUDGET_MIB ? T8::Diag::GcThreshold(T292::Budget())/2 : T32::BufferTrigger)) return;
    unsigned count = 0;
    uint64_t retired = 0;
    const bool aggressive = before >= (T292_BUDGET_MIB ? T8::Diag::GcThreshold(T292::Budget()) : T32::BufferCritical);
    const auto ticks_to_destroy = std::min<uint64_t>(aggressive ? 80 : 160, gc_tick);
    lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, [&](BufferId id) {
        Buffer& buffer = slot_buffers[id];
#if ME1_HOST_IMPORT_BUFFERS
        if(has_imported_buffer && imported_buffer_id==id)return false;
#endif
        if (buffer.is_deleted || !T292::Old(&buffer, scheduler.CurrentTick()) ||
            gpu_modified_ranges.Intersects(buffer.CpuAddr(), buffer.SizeBytes()) ||
            IsRegionGpuModified(buffer.CpuAddr(), buffer.SizeBytes())) return false;
        // Unregister immediately; physical destruction keeps exact27's deferred lifetime.
        // Every page must upload again, including bytes not rewritten by the CPU.
        memory_tracker->MarkRegionAsCpuModified(buffer.CpuAddr(), buffer.SizeBytes());
        retired += buffer.SizeBytes();
        DeleteBuffer(id);
        return ++count == 64;
    });
    if (retired) T292::RecordEvicted(retired);
    if (count) std::fprintf(stderr, "T292_GC blocks_before=%llu retired=%llu count=%u tick=%llu\n",
        (unsigned long long)before, (unsigned long long)retired, count,
        (unsigned long long)scheduler.CurrentTick());
}

void BufferCache::TouchBuffer(const Buffer& buffer) {
    lru_cache.Touch(buffer.LRUId(), gc_tick);
}

void BufferCache::DeleteBuffer(BufferId buffer_id) {
    last_vb_cmdbuf = VK_NULL_HANDLE;
    cpu_write_epoch.fetch_add(1, std::memory_order_release);
    Buffer& buffer = slot_buffers[buffer_id];
    T292::last_use.erase(&buffer);
    Unregister(buffer_id);
    Candidate115::Retire(scheduler,[this, buffer_id] { slot_buffers.erase(buffer_id); });
    buffer.is_deleted = true;
#ifdef ME1_CP_B2_BINDRES_SHADOW
    Me1BcBumpHandleEpoch();
#endif
}

} // namespace VideoCore

#endif
