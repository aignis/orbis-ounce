#include "va1354.h"
#include "blackbox116.h"
#include "candidate115.h"
#include "t1285_snapshot.h"
#include "t31_metrics.h"
#ifdef __SWITCH__
// T149_VULKAN_EMERGENCY
#include "lift_session.h"
#endif
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "common/alignment.h"
#include "common/assert.h"
#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

#include <vk_mem_alloc.h>
#include "m2_buffer_allocation.h"
#include "t249_oom_retry.h"
#if ME1_HOST_IMPORT_BUFFERS
#include "t351_host_import.h"
#endif
#ifdef __SWITCH__
#include "t8_oom_diag.cpp"
#endif

#include "commands116.h"
namespace VideoCore {

// T249: the scheduler that owns a Buffer under construction, for UniqueBuffer::Create.
static thread_local Vulkan::Scheduler* t249_scheduler{};
struct T249SchedulerScope {
    Vulkan::Scheduler* previous;
    explicit T249SchedulerScope(Vulkan::Scheduler* s) : previous{t249_scheduler} { t249_scheduler = s; }
    ~T249SchedulerScope() { t249_scheduler = previous; }
};

std::string_view BufferTypeName(MemoryUsage type) {
    switch (type) {
    case MemoryUsage::Upload:
        return "Upload";
    case MemoryUsage::Download:
        return "Download";
    case MemoryUsage::Stream:
        return "Stream";
    case MemoryUsage::DeviceLocal:
        return "DeviceLocal";
    default:
        return "Invalid";
    }
}

[[nodiscard]] VkMemoryPropertyFlags MemoryUsagePreferredVmaFlags(MemoryUsage usage) {
    return usage != MemoryUsage::DeviceLocal ? VK_MEMORY_PROPERTY_HOST_COHERENT_BIT
                                             : VkMemoryPropertyFlagBits{};
}

[[nodiscard]] VmaAllocationCreateFlags MemoryUsageVmaFlags(MemoryUsage usage) {
    switch (usage) {
    case MemoryUsage::Upload:
    case MemoryUsage::Stream:
        return VMA_ALLOCATION_CREATE_MAPPED_BIT |
               VMA_ALLOCATION_CREATE_HOST_ACCESS_SEQUENTIAL_WRITE_BIT;
    case MemoryUsage::Download:
        return VMA_ALLOCATION_CREATE_MAPPED_BIT | VMA_ALLOCATION_CREATE_HOST_ACCESS_RANDOM_BIT;
    case MemoryUsage::DeviceLocal:
        return {};
    }
    return {};
}

[[nodiscard]] VmaMemoryUsage MemoryUsageVma(MemoryUsage usage) {
    switch (usage) {
    case MemoryUsage::DeviceLocal:
    case MemoryUsage::Stream:
        return VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
    case MemoryUsage::Upload:
    case MemoryUsage::Download:
        return VMA_MEMORY_USAGE_AUTO_PREFER_HOST;
    }
    return VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
}

UniqueBuffer::UniqueBuffer(vk::Device device_, VmaAllocator allocator_)
    : device{device_}, allocator{allocator_} {}

UniqueBuffer::~UniqueBuffer() {
    if (buffer && allocation) {
        Blackbox116::Life(3,1,Blackbox116::Id(buffer));
        VA1354::Retire(Blackbox116::Id(buffer));
        vmaDestroyBuffer(allocator, buffer, allocation);

    }
}

void UniqueBuffer::Create(const vk::BufferCreateInfo& buffer_ci, MemoryUsage usage,
                          VmaAllocationInfo* out_alloc_info) {
    const bool with_bda = bool(buffer_ci.usage & vk::BufferUsageFlagBits::eShaderDeviceAddress);
    const VmaAllocationCreateFlags bda_flag =
        0 /* T261 M2 shared blocks */;
    const VmaAllocationCreateInfo alloc_ci = {
        .flags = VMA_ALLOCATION_CREATE_WITHIN_BUDGET_BIT | bda_flag | MemoryUsageVmaFlags(usage),
        .usage = MemoryUsageVma(usage),
        .requiredFlags = 0,
        .preferredFlags = MemoryUsagePreferredVmaFlags(usage),
        .pool = VK_NULL_HANDLE,
        .pUserData = nullptr,
    };

    const VkBufferCreateInfo buffer_ci_unsafe = static_cast<VkBufferCreateInfo>(buffer_ci);
    VkBuffer unsafe_buffer{};
    // Each attempt leaves its own T196 vma_failure record; M1 adds one oom_retry record.
    const auto attempt = [&]() -> VkResult {
        t196_vma_begin(buffer_ci_unsafe.size);
        const VkResult r = M2::CreateBuffer(allocator, &buffer_ci_unsafe, &alloc_ci,
                                           &unsafe_buffer, &allocation, out_alloc_info);
        t196_vma_end(static_cast<int32_t>(r));
        return r;
    };
    const auto wait = [&](u64 tick, u64 timeout_ns) -> VkResult {
        return static_cast<VkResult>(t249_scheduler->GetMasterSemaphore()->Wait(tick, timeout_ns));
    };
    VkResult result = T249::CreateWithRetry(t249_scheduler, allocator, buffer_ci_unsafe.size,
                                            attempt, wait);
    #ifdef __SWITCH__
    if (result != VK_SUCCESS) (void)lift_session_failure("buffer","vmaCreateBuffer",static_cast<int32_t>(result),buffer_ci_unsafe.size,-1,alloc_ci.memoryTypeBits);
    #endif
#ifdef __SWITCH__
    if (result != VK_SUCCESS) t8_oom_report(allocator, &buffer_ci_unsafe, &alloc_ci, result);
#endif
    #ifdef __SWITCH__
    if (result != VK_SUCCESS) (void)lift_session_failure("buffer","vmaCreateBuffer",static_cast<int32_t>(result),buffer_ci_unsafe.size,-1,alloc_ci.memoryTypeBits);
    #endif
    ASSERT_MSG(result == VK_SUCCESS, "Failed allocating buffer with error {}",
               vk::to_string(vk::Result{result}));
    buffer = vk::Buffer{unsafe_buffer};
    Blackbox116::Create(1,Blackbox116::Id(buffer),buffer_ci.size);

    VmaAllocationInfo va_info{};
    vmaGetAllocationInfo(allocator,allocation,&va_info);
    const auto va_usage=uint64_t(static_cast<VkBufferUsageFlags>(buffer_ci.usage));
    const bool va_eligible=VA1354::Eligible(va_usage,VA1354::allocator_bda);
    if (with_bda) {
        ASSERT_MSG(va_eligible,"T1354 BDA prerequisites not accredited");
        vk::BufferDeviceAddressInfo bda_info{
            .buffer = buffer,
        };
        auto bda_result = device.getBufferAddress(bda_info);
        ASSERT_MSG(bda_result != 0, "Failed to get buffer device address");
        bda_addr = bda_result;
        Blackbox116::Address(Blackbox116::Id(buffer),bda_result);
    }
    VA1354::Add(Blackbox116::Id(buffer),buffer_ci.size,bda_addr,Blackbox116::Id(vk::DeviceMemory{va_info.deviceMemory}),va_info.offset,va_info.size,va_usage,va_eligible,with_bda,"VMA");
}

Buffer::Buffer(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_, MemoryUsage usage_,
               VAddr cpu_addr_, vk::BufferUsageFlags flags, u64 size_bytes_)
    : cpu_addr{cpu_addr_}, size_bytes{size_bytes_}, instance{&instance_}, scheduler{&scheduler_},
      usage{usage_}, buffer{instance->GetDevice(), instance->GetAllocator()} {
    // Create buffer object.
    const vk::BufferCreateInfo buffer_ci = {
        .size = size_bytes,
        .usage = flags,
    };
    VmaAllocationInfo alloc_info{};
    {
        T249SchedulerScope t249_scope{scheduler};
        buffer.Create(buffer_ci, usage, &alloc_info);
    }

    VA1354::Guest(Blackbox116::Id(Handle()),cpu_addr,cpu_addr!=0);
    const auto device = instance->GetDevice();
    Vulkan::SetObjectName(device, Handle(), "Buffer {:#x}:{:#x}", cpu_addr, size_bytes);

    // Map it if it is host visible.
    VkMemoryPropertyFlags property_flags{};
    vmaGetAllocationMemoryProperties(instance->GetAllocator(), buffer.allocation, &property_flags);
    if (alloc_info.pMappedData) {
        mapped_data = std::span<u8>{std::bit_cast<u8*>(alloc_info.pMappedData), size_bytes};
    }
    is_coherent = property_flags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
}

#if ME1_HOST_IMPORT_BUFFERS
Buffer::Buffer(const Vulkan::Instance& inst,Vulkan::Scheduler& sched,MemoryUsage u,VAddr addr,vk::BufferUsageFlags,u64 size,bool)
 : cpu_addr{addr},size_bytes{size},instance{&inst},scheduler{&sched},usage{u},buffer{inst.GetDevice(),inst.GetAllocator()} {
 buffer.allocation=VK_NULL_HANDLE;
 buffer.buffer=vk::Buffer{T351::imported.buffer};
 const auto va_usage=uint64_t(T351::imported.va_usage);
 const bool va_eligible=VA1354::Eligible(va_usage,true);
 ASSERT_MSG(va_eligible,"T1354 imported BDA prerequisites not accredited");
 buffer.bda_addr=inst.GetDevice().getBufferAddress(vk::BufferDeviceAddressInfo{.buffer=buffer.buffer});
 ASSERT_MSG(buffer.bda_addr!=0,"Imported arena has no BDA");
 Blackbox116::Create(1,Blackbox116::Id(buffer.buffer),size);
 Blackbox116::Address(Blackbox116::Id(buffer.buffer),buffer.bda_addr);
 VA1354::Add(Blackbox116::Id(buffer.buffer),size,buffer.bda_addr,Blackbox116::Id(vk::DeviceMemory{T351::imported.mem}),0,T351::imported.size,va_usage,va_eligible,true,"T351");
 VA1354::Guest(Blackbox116::Id(buffer.buffer),addr,true,"T351");
 VA1354::Dump("startup/T351");
}
#endif

void Buffer::Fill(u64 offset, u32 num_bytes, u32 value) {
    scheduler->EndRendering();
    ASSERT_MSG(offset % 4 == 0 && num_bytes % 4 == 0,
               "FillBuffer size must be a multiple of 4 bytes");
    const auto cmdbuf = scheduler->CommandBuffer();
    const vk::BufferMemoryBarrier2 pre_barrier = {
        .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .srcAccessMask = vk::AccessFlagBits2::eMemoryRead,
        .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .dstAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .buffer = buffer,
        .offset = offset,
        .size = num_bytes,
    };
    const vk::BufferMemoryBarrier2 post_barrier = {
        .srcStageMask = vk::PipelineStageFlagBits2::eTransfer,
        .srcAccessMask = vk::AccessFlagBits2::eTransferWrite,
        .dstStageMask = vk::PipelineStageFlagBits2::eAllCommands,
        .dstAccessMask = vk::AccessFlagBits2::eMemoryRead | vk::AccessFlagBits2::eMemoryWrite,
        .buffer = buffer,
        .offset = offset,
        .size = num_bytes,
    };
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &pre_barrier,
    });
    Blackbox116::Command(cmdbuf).fillBuffer(buffer, offset, num_bytes, value);
    Blackbox116::Command(cmdbuf).pipelineBarrier2(vk::DependencyInfo{
        .dependencyFlags = vk::DependencyFlagBits::eByRegion,
        .bufferMemoryBarrierCount = 1,
        .pBufferMemoryBarriers = &post_barrier,
    });
}

constexpr u64 WATCHES_INITIAL_RESERVE = 0x4000;
constexpr u64 WATCHES_RESERVE_CHUNK = 0x1000;

StreamBuffer::StreamBuffer(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler,
                           MemoryUsage usage, u64 size_bytes)
    : Buffer{instance, scheduler, usage, 0, AllFlags, size_bytes} {
    VA1354::Guest(Blackbox116::Id(Handle()),0,false,"stream/staging");
    ReserveWatches(current_watches, WATCHES_INITIAL_RESERVE);
    ReserveWatches(previous_watches, WATCHES_INITIAL_RESERVE);
    const auto device = instance.GetDevice();
    Vulkan::SetObjectName(device, Handle(), "StreamBuffer({}):{:#x}", BufferTypeName(usage),
                          size_bytes);
}

void StreamBuffer::Seal115(u64 tick) {
    for (size_t i=0; i<current_watch_cursor; ++i)
        if (current_watches[i].tick==UINT64_MAX) current_watches[i].tick=tick;
    if (invalidation_mark) for (size_t i=0; i<*invalidation_mark; ++i)
        if (previous_watches[i].tick==UINT64_MAX) previous_watches[i].tick=tick;
}
void StreamBuffer::Rotate115() {
    // A pending CPU preparation cannot wait for its own not-yet-recorded use.
    // Keep its backing allocation in the existing scheduler retirement queue.
    // No handle is overwritten in place, and no pending bytes are recycled.
    auto old = std::make_unique<Buffer>(std::move(static_cast<Buffer&>(*this)));
    Buffer replacement(*instance, *scheduler, usage, 0, AllFlags, size_bytes);
    static_cast<Buffer&>(*this) = std::move(replacement);
    Candidate115::Retire(*scheduler,[old=std::move(old)]() mutable {old.reset();});
    offset=0; current_watch_cursor=0; invalidation_mark.reset(); wait_cursor=0; wait_bound=0;
    ++Candidate115::rotations;
}
std::pair<u8*, u64> StreamBuffer::Map(u64 size, u64 alignment, bool allow_wait) {
    if (!is_coherent && usage == MemoryUsage::Stream) {
        size = Common::AlignUp(size, instance->NonCoherentAtomSize());
    }

    if (size > this->size_bytes) {
        return {nullptr, 0};
    }

    if (Candidate115::Preparing(scheduler)) {
        Candidate115::preparation->Track(this, [](void* p, uint64_t t) {
            static_cast<StreamBuffer*>(p)->Seal115(t);
        });
        // Pin the whole generation conservatively, including older watches.
        for (size_t i=0; i<current_watch_cursor; ++i) current_watches[i].tick=UINT64_MAX;
        if (invalidation_mark) for (size_t i=0; i<*invalidation_mark; ++i)
            previous_watches[i].tick=UINT64_MAX;
        const auto aligned = alignment ? Common::AlignUp(offset, alignment) : offset;
        // A previous generation may overlap even without a new wrap.
        if (aligned > size_bytes-size || invalidation_mark) Rotate115();
    }
    if (usage == MemoryUsage::DeviceLocal) T31::Peak(T31::device_peak, offset + size);
    if (usage == MemoryUsage::Upload) T31::Peak(T31::staging_peak, size);
    mapped_size = size;

    if (alignment > 0) {
        offset = Common::AlignUp(offset, alignment);
    }

    if (offset + size > this->size_bytes) {
        // A rejected or cancelled partial generation must not discard older
        // live watches when another request wraps for a second time.
        if ((T1285::enabled || Candidate115::a) && !WaitPendingOperations(this->size_bytes,allow_wait))
            return {nullptr,0};
        // The buffer would overflow, save the amount of used watches and reset the state.
        invalidation_mark = current_watch_cursor;
        current_watch_cursor = 0;
        offset = 0;

        // Swap watches and reset waiting cursors.
        std::swap(previous_watches, current_watches);
        wait_cursor = 0;
        wait_bound = 0;
    }

    const u64 mapped_upper_bound = offset + size;
    if (!WaitPendingOperations(mapped_upper_bound, allow_wait)) {
        return {nullptr, 0};
    }

    Blackbox116::Life(4,1,Blackbox116::Id(Handle()),offset,size,scheduler->CurrentTick(),scheduler->GetMasterSemaphore()->KnownGpuTick());
    return {mapped_data.data() + offset, offset};
}

void StreamBuffer::Commit() { CommitTick(scheduler->CurrentTick()); }

void StreamBuffer::CommitSnapshot() { CommitTick(UINT64_MAX); }

void StreamBuffer::SealSnapshots(u64 tick) {
    ASSERT(tick!=UINT64_MAX);
    // Zero cancels only a preparation with no recorded consumer.
    for(size_t i=0;i<current_watch_cursor;++i)
        if(current_watches[i].tick==UINT64_MAX) current_watches[i].tick=tick;
    if(invalidation_mark) for(size_t i=0;i<*invalidation_mark;++i)
        if(previous_watches[i].tick==UINT64_MAX) previous_watches[i].tick=tick;
}

void StreamBuffer::CommitTick(u64 tick) {
    if(Candidate115::Preparing(scheduler)) tick=UINT64_MAX;
    if (!is_coherent) {
        if (usage == MemoryUsage::Download) {
            vmaInvalidateAllocation(instance->GetAllocator(), buffer.allocation, offset,
                                    mapped_size);
        } else {
            vmaFlushAllocation(instance->GetAllocator(), buffer.allocation, offset, mapped_size);
        }
    }

    offset += mapped_size;
    if (current_watch_cursor != 0 &&
        current_watches[current_watch_cursor - ((T1285::enabled || Candidate115::a) ? 1 : 0)].tick == tick) {
        current_watches[current_watch_cursor - ((T1285::enabled || Candidate115::a) ? 1 : 0)].upper_bound = offset;
        return;
    }

    if (current_watch_cursor + 1 >= current_watches.size()) {
        // Ensure that there are enough watches.
        ReserveWatches(current_watches, WATCHES_RESERVE_CHUNK);
    }

    auto& watch = current_watches[current_watch_cursor++];
    watch.upper_bound = offset;
    watch.tick = tick;
}

void StreamBuffer::ReserveWatches(std::vector<Watch>& watches, std::size_t grow_size) {
    watches.resize(watches.size() + grow_size);
}

bool StreamBuffer::WaitPendingOperations(u64 requested_upper_bound, bool allow_wait) {
    if (!invalidation_mark) {
        return true;
    }
    while (requested_upper_bound > wait_bound && wait_cursor < *invalidation_mark) {
        auto& watch = previous_watches[wait_cursor];
        if (watch.tick==UINT64_MAX) return false; // unresolved reservation; never wait/recycle
        if (!scheduler->IsFree(watch.tick) && !allow_wait) {
            return false;
        }
        scheduler->Wait(watch.tick);
        wait_bound = watch.upper_bound;
        ++wait_cursor;
    }
    return true;
}

} // namespace VideoCore
