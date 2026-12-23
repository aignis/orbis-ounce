#include <cstdio>
extern "C" void me2_rlog_line(const char *s) __attribute__((weak));
#ifdef ME1_CP_UPSTREAM_DIAG
#include <cstdint>

extern "C" bool lift_cp_upstream_diag_active(void);
extern "C" void lift_cp_upstream_diag_add(unsigned id, uint64_t ticks);

namespace {
// IDs match the metric table in lift_session.c.
enum CpUpstreamMetric : unsigned { HashInitial = 4, HashReduced = 5, HashMip = 6,
                                   RegionInvalidate = 7, RegionFind = 8, RegionRange = 9 };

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
extern "C" bool o2o_replace_texture_in_place(uint8_t* guest_px, uint32_t w, uint32_t h, uint32_t mip0_bytes) __attribute__((weak));

#include <cstdio>
extern "C" void me2_rlog_line(const char *s) __attribute__((weak));
#ifdef ME1_CP_UPSTREAM_DIAG
#define CP_UPSTREAM_REGION(id, match, address, size, ...) do { \
    const auto& callback = (__VA_ARGS__); \
    if (lift_cp_upstream_diag_active()) { \
        uint64_t callback_ticks = 0; \
        const uint64_t start = CpUpstreamTick(); \
        ForEachImageInRegion<match>(address, size, [&](auto image_id, auto& image) { \
            const uint64_t callback_start = CpUpstreamTick(); \
            callback(image_id, image); \
            callback_ticks += CpUpstreamTick() - callback_start; \
        }); \
        lift_cp_upstream_diag_add(id, CpUpstreamTick() - start - callback_ticks); \
    } else { \
        ForEachImageInRegion<match>(address, size, callback); \
    } \
} while (false)
#else
#define CP_UPSTREAM_REGION(id, match, address, size, ...) ForEachImageInRegion<match>(address, size, __VA_ARGS__)
#endif

#ifdef ME1_OVERLAP_TRACE
extern "C" void lift_overlap_trace_guest_write(unsigned kind);
#endif

#include "t3157_hooks.h"
#include "gc1403.h"
#include "t514_budget_snapshot.h"
#include "blackbox116.h"
#include "candidate115.h"
#include "t487_gpu_passes.h"
#include "t8_diag_switches.h"
#include "t8_cp_scope_prof.h"
#include "t3985_slow_frames.h"
#ifndef __SWITCH__
#include <atomic>
extern "C" { std::atomic<uint64_t> t450_gpu_dirty_marks{0}; }
#endif
#ifdef __SWITCH__
// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <xxhash.h>
#include <atomic>
#include "t8_frame_profile.h"

#include "common/assert.h"
#include "common/debug.h"
#include "common/div_ceil.h"
#include "common/scope_exit.h"
#include "core/emulator_settings.h"
#include "core/memory.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/page_manager.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/host_compatibility.h"
#include "t8_dirty_scanner.h"
#include "t400_metrics.h"
#include "video_core/texture_cache/texture_cache.h"
#include "t249_oom_retry.h"
#include "t718_image_recovery.h"
#include "video_core/texture_cache/tile_manager.h"

#include "t292_budget.h"
#include "t31_metrics.h"
#include "t32_drain.h"
#if ME1_HOST_IMPORT_BUFFERS
#include "t351_host_import.h"
#endif
extern "C" { std::atomic<uint64_t> t450_gpu_dirty_marks{0}; std::atomic<uint64_t> t450_gpu_dirty_frame{0}; }
#include "commands116.h"
namespace VideoCore {

static constexpr u64 PageShift = 12;
static constexpr u64 NumFramesBeforeRemoval = 32;

TextureCache::TextureCache(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                           AmdGpu::Liverpool* liverpool_, BufferCache& buffer_cache_,
                           PageManager& tracker_)
    : instance{instance_}, scheduler{scheduler_}, liverpool{liverpool_},
      buffer_cache{buffer_cache_}, tracker{tracker_}, blit_helper{instance, scheduler},
      tile_manager{instance, scheduler, buffer_cache.GetUtilityBuffer(MemoryUsage::Stream)},
      readback_linear_images{EmulatorSettings.IsReadbackLinearImagesEnabled()} {

    u32 max_samplers = instance.GetMaxSamplerAllocationCount();
    trigger_gc_samplers = max_samplers * 3 / 4;
    pressure_gc_samplers = max_samplers * 7 / 8;
    critical_gc_samplers = max_samplers * 15 / 16;

#ifdef __SWITCH__
    trigger_gc_memory = 1900ULL * 1024 * 1024;
    pressure_gc_memory = 2050ULL * 1024 * 1024;
    critical_gc_memory = 2200ULL * 1024 * 1024;
#else
    trigger_gc_memory = T292_BUDGET_MIB ? T292::Budget()/2 : T32::Trigger;
    pressure_gc_memory = T292_BUDGET_MIB ? T292::Budget()*7/10 : T32::Pressure;
    critical_gc_memory = T292_BUDGET_MIB ? T292::Budget()*85/100 : T32::Critical;
#endif
}

TextureCache::~TextureCache() = default;

void TextureCache::ProcessDownloadImages() {
    std::unique_lock lk{download_images_mutex};
    for (const ImageId image_id : download_images) {
        DownloadImageMemory(image_id, true);
    }
    download_images.clear();
}

void TextureCache::DownloadImageMemory(ImageId image_id, bool sync) {
    Image& image = slot_images[image_id];
    if (False(image.flags & ImageFlagBits::GpuModified)) {
        return;
    }
    T3985::CauseScope cause_download{T3985::Causes::Instance().img_download};
    auto& download_buffer = buffer_cache.GetUtilityBuffer(MemoryUsage::Download);
    const u32 download_size = image.info.pitch * image.info.size.height * image.info.size.depth *
                              image.info.resources.layers * (image.info.num_bits / 8);
    ASSERT(download_size <= image.info.guest_size);
    const auto [download, offset] = download_buffer.Map(download_size);
    download_buffer.Commit();
    const vk::BufferImageCopy image_download = {
        .bufferOffset = offset,
        .bufferRowLength = image.info.pitch,
        .bufferImageHeight = image.info.size.height,
        .imageSubresource =
            {
                .aspectMask = image.info.props.is_depth ? vk::ImageAspectFlagBits::eDepth
                                                        : vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
        .imageOffset = {0, 0, 0},
        .imageExtent = {image.info.size.width, image.info.size.height, image.info.size.depth},
    };
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();
    image.Transit(vk::ImageLayout::eTransferSrcOptimal, vk::AccessFlagBits2::eTransferRead, {});
    Blackbox116::Command(cmdbuf).copyImageToBuffer(image.GetImage(), vk::ImageLayout::eTransferSrcOptimal,
                             download_buffer.Handle(), image_download);

    if (sync) {
        { T8::Profile::FinishScope site{T8::Profile::FinishSite::Image}; scheduler.Finish(); }
#ifdef ME1_OVERLAP_TRACE
        const bool wrote_guest =
#endif
        Core::Memory::Instance()->TryWriteBacking(T8::GuestCast<u8*>(image.info.guest_address),
                                                  download, download_size);
#ifdef ME1_OVERLAP_TRACE
        if (wrote_guest && download_size > 0) lift_overlap_trace_guest_write(6);
#endif
    } else {
        scheduler.DeferPriorityOperation(
            [this, device_addr = image.info.guest_address, download, download_size] {
#ifdef ME1_OVERLAP_TRACE
                const bool wrote_guest =
#endif
                Core::Memory::Instance()->TryWriteBacking(std::bit_cast<u8*>(device_addr), download,
                                                          download_size);
#ifdef ME1_OVERLAP_TRACE
                if (wrote_guest && download_size > 0) lift_overlap_trace_guest_write(6);
#endif
            });
    }
}

void TextureCache::MarkAsMaybeDirty(ImageId image_id, Image& image) {
    if (image.hash == 0) {
        // Initialize hash
        const u8* addr = T8::GuestCast<u8*>(image.info.guest_address);
        image.hash = CP_UPSTREAM_MEASURE(HashInitial, XXH3_64bits(addr, image.info.guest_size));
    }
    image.flags |= ImageFlagBits::MaybeCpuDirty;
    image.pending_uniform_stencil.reset();
    UntrackImage(image_id);
}

void TextureCache::InvalidateMemory(VAddr addr, size_t size) {
    T8_CP_PROF_SCOPE(TextureCache_InvalidateMemory);
#if T8_TEXCACHE_OPT
    // Attribution: shadps4-emu/shadPS4 PR #5219 (author: raphaelthegreat, GPL-2.0-or-later)
    std::shared_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    const auto pages_start = PageManager::GetPageAddr(addr);
    const auto pages_end = PageManager::GetNextPageAddr(addr + size - 1);
    bool touched = false;
    const auto invalidate = [&](ImageId image_id, Image& image) {
#if T8_TEXCACHE_OPT
        std::scoped_lock img_lock{image.mutex};
#endif
        touched = true;
        const auto image_begin = image.info.guest_address;
        const auto image_end = image.info.guest_address + image.info.guest_size;
        if (image.Overlaps(addr, size)) {
            // Modified region overlaps image, so the image was definitely accessed by this fault.
            // Untrack the image, so that the range is unprotected and the guest can write freely.
            image.flags |= ImageFlagBits::CpuDirty;
            image.pending_uniform_stencil.reset();
            UntrackImage(image_id);
        } else if (pages_end < image_end) {
            // This page access may or may not modify the image.
            // We should not mark it as dirty now. If it really was modified
            // it will receive more invalidations on its other pages.
            // Remove tracking from this page only.
            UntrackImageHead(image_id);
        } else if (image_begin < pages_start) {
            // This page access does not modify the image but the page should be untracked.
            // We should not mark this image as dirty now. If it really was modified
            // it will receive more invalidations on its other pages.
            UntrackImageTail(image_id);
        } else {
            // Image begins and ends on this page so it can not receive any more invalidations.
            // We will check it's hash later to see if it really was modified.
            MarkAsMaybeDirty(image_id, image);
        }
    };
    CP_UPSTREAM_REGION(RegionInvalidate, false, pages_start, pages_end - pages_start, invalidate);
    if (touched) {
        BumpEpoch();
    }
}

void TextureCache::InvalidateMemoryFromGPU(VAddr address, size_t max_size) {
    // The existing backend publishes completed flips; preserve its object and ABI.
    LiftVcProfile profile{};
    T8::Profile::snapshots.Read(profile);
#if T8_TEXCACHE_OPT
    std::shared_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    if (t450_gpu_dirty_frame.load(std::memory_order_relaxed) != profile.frames) {
        t450_gpu_dirty_marks.store(0, std::memory_order_relaxed);
        t450_gpu_dirty_frame.store(profile.frames, std::memory_order_relaxed);
    }
    bool touched = false;
    ForEachImageInRegion(address, max_size, [&](ImageId image_id, Image& image) {
#if T8_TEXCACHE_OPT
        std::scoped_lock img_lock{image.mutex};
#endif
        image.pending_uniform_stencil.reset();
        if (T8::Diag::Get(T8_DIAG_COMPUTE)==T8_COMPUTE_BASE_ADDR && image.info.guest_address != address) return;
        t450_gpu_dirty_marks.fetch_add(1, std::memory_order_relaxed);
        ++T8::Profile::t450_gpu_dirty_marks;
        // Ensure image is reuploaded when accessed again.
        image.flags |= ImageFlagBits::GpuDirty;
        touched = true;
    });
    if (touched) {
        BumpEpoch();
    }
}

void TextureCache::MarkUniformStencilFill(VAddr addr, u64 size, u8 value) {
    if (size == 0) {
        return;
    }
#if T8_TEXCACHE_OPT
    std::shared_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    bool touched = false;
    ForEachImageInRegion(addr, size, [&](ImageId, Image& image) {
#if T8_TEXCACHE_OPT
        std::scoped_lock img_lock{image.mutex};
#endif
        if (!GetAssociatedDepth(image)) {
            return;
        }
        const u64 img_size = image.info.guest_size;
        if (img_size > 0 && size >= img_size && addr <= image.info.guest_address &&
            (image.info.guest_address - addr) <= (size - img_size)) {
            image.pending_uniform_stencil = value;
            image.flags |= ImageFlagBits::GpuDirty;
            touched = true;
        } else {
            image.pending_uniform_stencil.reset();
        }
    });
    if (touched) {
        BumpEpoch();
    }
}

void TextureCache::ClearPendingUniformStencil(VAddr addr, u64 size) {
    if (size == 0) {
        return;
    }
#if T8_TEXCACHE_OPT
    std::shared_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    ForEachImageInRegion(addr, size, [&](ImageId, Image& image) {
#if T8_TEXCACHE_OPT
        std::scoped_lock img_lock{image.mutex};
#endif
        image.pending_uniform_stencil.reset();
    });
}

void TextureCache::UnmapMemory(VAddr cpu_addr, size_t size) {
#if T8_TEXCACHE_OPT
    std::unique_lock lk{page_table_mutex};
#else
    std::scoped_lock lk{mutex};
#endif

    ImageIdList deleted_images;
    ForEachImageInRegion(cpu_addr, size, [&](ImageId id, Image&) { deleted_images.push_back(id); });
    for (const ImageId id : deleted_images) {
        // TODO: Download image data back to host.
#if T8_TEXCACHE_OPT
        {
            std::scoped_lock img_lock{slot_images[id].mutex};
        }
#endif
        FreeImage(id);
    }
}

ImageId TextureCache::ResolveDepthOverlap(const ImageInfo& requested_info, BindingType binding,
                                          ImageId cache_image_id) {
    auto& cache_image = slot_images[cache_image_id];

    if (!cache_image.info.props.is_depth && !requested_info.props.is_depth) {
        return {};
    }

    const bool stencil_match =
        requested_info.props.has_stencil == cache_image.info.props.has_stencil;
    const bool bpp_match = requested_info.num_bits == cache_image.info.num_bits;

    // If an image in the cache has less slices we need to expand it
    bool recreate = cache_image.info.resources < requested_info.resources;

    switch (binding) {
    case BindingType::Texture:
        // The guest requires a depth sampled texture, but cache can offer only Rxf. Need to
        // recreate the image.
        recreate |= requested_info.props.is_depth && !cache_image.info.props.is_depth;
        break;
    case BindingType::Storage:
        // If the guest is going to use previously created depth as storage, the image needs to be
        // recreated. (TODO: Probably a case with linear rgba8 aliasing is legit)
        recreate |= cache_image.info.props.is_depth;
        break;
    case BindingType::RenderTarget:
        // Render target can have only Rxf format. If the cache contains only Dx[S8] we need to
        // re-create the image.
        ASSERT(!requested_info.props.is_depth);
        recreate |= cache_image.info.props.is_depth;
        break;
    case BindingType::DepthTarget:
        // The guest has requested previously allocated texture to be bound as a depth target.
        // In this case we need to convert Rx float to a Dx[S8] as requested
        recreate |= !cache_image.info.props.is_depth;

        // The guest is trying to bind a depth target and cache has it. Need to be sure that aspects
        // and bpp match
        recreate |= cache_image.info.props.is_depth && !(stencil_match && bpp_match);
        break;
    default:
        break;
    }

    if (recreate) {
        ImageId new_image_id{};
        auto new_info = requested_info;
        new_info.resources = std::max(requested_info.resources, cache_image.info.resources);
        {
            T3985::CauseScope cause_create{T3985::Causes::Instance().img_create};
            new_image_id =
                slot_images.insert(instance, scheduler, blit_helper, slot_image_views, new_info);
            RegisterImage(new_image_id);
        }

        // Inherit image usage
        auto& new_image = slot_images[new_image_id];
        new_image.usage = cache_image.usage;
        new_image.flags &= ~ImageFlagBits::Dirty;
        // When creating a depth buffer through overlap resolution don't clear it on first use.
        new_image.info.meta_info.htile_clear_mask = 0;

        if (cache_image.info.num_samples == 1 && new_info.num_samples == 1) {
            // Perform depth<->color copy using the intermediate copy buffer.
            if (instance.IsMaintenance8Supported()) {
                new_image.CopyImage(cache_image);
            } else {
                const auto& copy_buffer = buffer_cache.GetUtilityBuffer(MemoryUsage::DeviceLocal);
                new_image.CopyImageWithBuffer(cache_image, copy_buffer.Handle(), 0);
            }
        } else if (cache_image.info.num_samples == 1 && new_info.props.is_depth &&
                   new_info.num_samples > 1) {
            // Perform a rendering pass to transfer the channels of source as samples in dest.
            cache_image.Transit(vk::ImageLayout::eShaderReadOnlyOptimal,
                                vk::AccessFlagBits2::eShaderRead, {});
            new_image.Transit(vk::ImageLayout::eDepthAttachmentOptimal,
                              vk::AccessFlagBits2::eDepthStencilAttachmentWrite, {});
            new_image.flags |= ImageFlagBits::GpuContentWritten;
            if (True(cache_image.flags & ImageFlagBits::GpuModified)) new_image.flags |= ImageFlagBits::GpuModified;
            blit_helper.ReinterpretColorAsMsDepth(
                new_info.size.width, new_info.size.height, new_info.num_samples,
                cache_image.info.pixel_format, new_info.pixel_format, cache_image.GetImage(),
                new_image.GetImage());
        } else {
            LOG_WARNING(Render_Vulkan, "Unimplemented depth overlap copy");
        }

        // Free the cache image.
        FreeImage(cache_image_id);
        return new_image_id;
    }

    // Will be handled by view
    return cache_image_id;
}

std::tuple<ImageId, int, int> TextureCache::ResolveOverlap(const ImageInfo& image_info,
                                                           BindingType binding,
                                                           ImageId cache_image_id,
                                                           ImageId merged_image_id) {
    auto& cache_image = slot_images[cache_image_id];
    const bool safe_to_delete =
        scheduler.CurrentTick() - cache_image.tick_accessed_last > NumFramesBeforeRemoval;

    // Equal address
    if (image_info.guest_address == cache_image.info.guest_address) {
        const u32 lhs_block_size = image_info.num_bits * image_info.num_samples;
        const u32 rhs_block_size = cache_image.info.num_bits * cache_image.info.num_samples;
        if (image_info.BlockDim() != cache_image.info.BlockDim() ||
            lhs_block_size != rhs_block_size) {
            // Very likely this kind of overlap is caused by allocation from a pool.
            if (safe_to_delete) {
                FreeImage(cache_image_id);
            }
            return {merged_image_id, -1, -1};
        }

        if (const auto depth_image_id = ResolveDepthOverlap(image_info, binding, cache_image_id)) {
            return {depth_image_id, -1, -1};
        }

        // Compressed view of uncompressed image with same block size.
        if (image_info.props.is_block && !cache_image.info.props.is_block) {
            return {ExpandImage(image_info, cache_image_id), -1, -1};
        }

        if (image_info.guest_size == cache_image.info.guest_size &&
            (image_info.type == AmdGpu::ImageType::Color3D ||
             cache_image.info.type == AmdGpu::ImageType::Color3D)) {
            return {ExpandImage(image_info, cache_image_id), -1, -1};
        }

        // Size and resources are less than or equal, use image view.
        if (image_info.pixel_format != cache_image.info.pixel_format ||
            image_info.guest_size <= cache_image.info.guest_size) {
            auto result_id = merged_image_id ? merged_image_id : cache_image_id;
            const auto& result_image = slot_images[result_id];
            const bool is_compatible =
                IsVulkanFormatCompatible(result_image.info.pixel_format, image_info.pixel_format);
            return {is_compatible ? result_id : ImageId{}, -1, -1};
        }

        // Size and resources are greater, expand the image.
        if (image_info.type == cache_image.info.type &&
            image_info.resources > cache_image.info.resources) {
            return {ExpandImage(image_info, cache_image_id), -1, -1};
        }

        // Size is greater but resources are not, because the tiling mode is different.
        // Likely the address is reused for a image with a different tiling mode.
        if (image_info.tile_mode != cache_image.info.tile_mode) {
            if (safe_to_delete) {
                FreeImage(cache_image_id);
            }
            return {merged_image_id, -1, -1};
        }

        // Enhanced debug logging for unreachable case
        // Calculate expected size based on format and dimensions
        u64 expected_size =
            (static_cast<u64>(image_info.size.width) * static_cast<u64>(image_info.size.height) *
             static_cast<u64>(image_info.size.depth) * static_cast<u64>(image_info.num_bits) / 8);
        LOG_ERROR(Render_Vulkan,
                  "Unresolvable image overlap with equal memory address:\n"
                  "=== OLD IMAGE (cached) ===\n"
                  "  Address:        {:#x}\n"
                  "  Size:           {:#x} bytes\n"
                  "  Format:         {}\n"
                  "  Type:           {}\n"
                  "  Width:          {}\n"
                  "  Height:         {}\n"
                  "  Depth:          {}\n"
                  "  Pitch:          {}\n"
                  "  Mip levels:     {}\n"
                  "  Array layers:   {}\n"
                  "  Samples:        {}\n"
                  "  Tile mode:      {:#x}\n"
                  "  Block size:     {} bits\n"
                  "  Is block-comp:  {}\n"
                  "  Guest size:     {:#x}\n"
                  "  Last accessed:  tick {}\n"
                  "  Safe to delete: {}\n"
                  "\n"
                  "=== NEW IMAGE (requested) ===\n"
                  "  Address:        {:#x}\n"
                  "  Size:           {:#x} bytes\n"
                  "  Format:         {}\n"
                  "  Type:           {}\n"
                  "  Width:          {}\n"
                  "  Height:         {}\n"
                  "  Depth:          {}\n"
                  "  Pitch:          {}\n"
                  "  Mip levels:     {}\n"
                  "  Array layers:   {}\n"
                  "  Samples:        {}\n"
                  "  Tile mode:      {:#x}\n"
                  "  Block size:     {} bits\n"
                  "  Is block-comp:  {}\n"
                  "  Guest size:     {:#x}\n"
                  "\n"
                  "=== COMPARISON ===\n"
                  "  Same format:           {}\n"
                  "  Same type:             {}\n"
                  "  Same tile mode:        {}\n"
                  "  Same block size:       {}\n"
                  "  Same BlockDim:         {}\n"
                  "  Same pitch:            {}\n"
                  "  Old resources <= new:  {} (old: {}, new: {})\n"
                  "  Old size <= new size:  {}\n"
                  "  Expected size (calc):  {} bytes\n"
                  "  Size ratio (new/expected): {:.2f}x\n"
                  "  Size ratio (new/old):  {:.2f}x\n"
                  "  Old vs expected diff:  {} bytes ({:+.2f}%)\n"
                  "  New vs expected diff:  {} bytes ({:+.2f}%)\n"
                  "  Merged image ID:       {}\n"
                  "  Binding type:          {}\n"
                  "  Current tick:          {}\n"
                  "  Age (ticks since last access): {}",

                  // Old image details
                  cache_image.info.guest_address, cache_image.info.guest_size,
                  vk::to_string(cache_image.info.pixel_format),
                  static_cast<int>(cache_image.info.type), cache_image.info.size.width,
                  cache_image.info.size.height, cache_image.info.size.depth, cache_image.info.pitch,
                  cache_image.info.resources.levels, cache_image.info.resources.layers,
                  cache_image.info.num_samples, static_cast<u32>(cache_image.info.tile_mode),
                  cache_image.info.num_bits, +cache_image.info.props.is_block,
                  cache_image.info.guest_size, cache_image.tick_accessed_last, safe_to_delete,

                  // New image details
                  image_info.guest_address, image_info.guest_size,
                  vk::to_string(image_info.pixel_format), static_cast<int>(image_info.type),
                  image_info.size.width, image_info.size.height, image_info.size.depth,
                  image_info.pitch, image_info.resources.levels, image_info.resources.layers,
                  image_info.num_samples, static_cast<u32>(image_info.tile_mode),
                  image_info.num_bits, image_info.props.is_block, image_info.guest_size,

                  // Comparison
                  (image_info.pixel_format == cache_image.info.pixel_format),
                  (image_info.type == cache_image.info.type),
                  (image_info.tile_mode == cache_image.info.tile_mode),
                  (image_info.num_bits == cache_image.info.num_bits),
                  (image_info.BlockDim() == cache_image.info.BlockDim()),
                  (image_info.pitch == cache_image.info.pitch),
                  (cache_image.info.resources <= image_info.resources),
                  cache_image.info.resources.levels, image_info.resources.levels,
                  (cache_image.info.guest_size <= image_info.guest_size), expected_size,

                  // Size ratios
                  static_cast<double>(image_info.guest_size) / expected_size,
                  static_cast<double>(image_info.guest_size) / cache_image.info.guest_size,

                  // Difference between actual and expected sizes with percentages
                  static_cast<s64>(cache_image.info.guest_size) - static_cast<s64>(expected_size),
                  (static_cast<double>(cache_image.info.guest_size) / expected_size - 1.0) * 100.0,

                  static_cast<s64>(image_info.guest_size) - static_cast<s64>(expected_size),
                  (static_cast<double>(image_info.guest_size) / expected_size - 1.0) * 100.0,

                  merged_image_id.index, static_cast<int>(binding), scheduler.CurrentTick(),
                  scheduler.CurrentTick() - cache_image.tick_accessed_last);

        UNREACHABLE_MSG("Encountered unresolvable image overlap with equal memory address.");
    }

    // Right overlap, the image requested is a possible subresource of the image from cache.
    if (image_info.guest_address > cache_image.info.guest_address) {
        if (auto mip = image_info.MipOf(cache_image.info); mip >= 0) {
            if (auto slice = image_info.SliceOf(cache_image.info, mip); slice >= 0) {
                return {cache_image_id, mip, slice};
            }
        }

        // Image isn't a subresource but a chance overlap.
        if (safe_to_delete) {
            FreeImage(cache_image_id);
        }

        return {{}, -1, -1};
    } else {
        // Left overlap, the image from cache is a possible subresource of the image requested
        if (auto mip = cache_image.info.MipOf(image_info); mip >= 0) {
            if (auto slice = cache_image.info.SliceOf(image_info, mip); slice >= 0) {
                // We have a larger image created and a separate one, representing a subres of it
                // bound as render target. In this case we need to rebind render target.
                if (cache_image.binding.is_target) {
                    cache_image.binding.needs_rebind = 1u;
                    if (merged_image_id) {
                        GetImage(merged_image_id).binding.is_target = 1u;
                    }

                    FreeImage(cache_image_id);
                    return {merged_image_id, -1, -1};
                }

                // We need to have a larger, already allocated image to copy this one into
                if (merged_image_id) {
                    auto& merged_image = slot_images[merged_image_id];
                    merged_image.CopyMip(cache_image, mip, slice);
                    FreeImage(cache_image_id);
                }
            }
        }
    }

    return {merged_image_id, -1, -1};
}

ImageId TextureCache::ExpandImage(const ImageInfo& info, ImageId image_id) {
    ImageId new_image_id{};
    {
        T3985::CauseScope cause_create{T3985::Causes::Instance().img_create};
        new_image_id =
            slot_images.insert(instance, scheduler, blit_helper, slot_image_views, info);
        RegisterImage(new_image_id);
    }

    auto& src_image = slot_images[image_id];
    auto& new_image = slot_images[new_image_id];

    RefreshImage(new_image, false);
    new_image.CopyImage(src_image);

    if (src_image.binding.is_bound || src_image.binding.is_target) {
        src_image.binding.needs_rebind = 1u;
    }

    FreeImage(image_id);

    TrackImage(new_image_id);
    new_image.flags &= ~ImageFlagBits::Dirty;
    return new_image_id;
}

ImageId TextureCache::FindImage(ImageDesc& desc, bool exact_fmt) {
    T8_CP_PROF_SCOPE(TextureCache_FindImage);
    const auto& info = desc.info;
    ASSERT(info.guest_address != 0);

#if T8_TEXCACHE_OPT
    std::unique_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    ImageIdList image_ids;
    CP_UPSTREAM_REGION(RegionFind, false, info.guest_address, info.guest_size,
                       [&](ImageId image_id, Image& image) { image_ids.push_back(image_id); });

    ImageId image_id{};

    // Check for a perfect match first
    for (const auto& cache_id : image_ids) {
        auto& cache_image = slot_images[cache_id];
        if (cache_image.info.guest_address != info.guest_address) {
            continue;
        }
        if (cache_image.info.guest_size != info.guest_size) {
            continue;
        }
        if (cache_image.info.size != info.size) {
            continue;
        }
        if (!IsVulkanFormatCompatible(cache_image.info.pixel_format, info.pixel_format) ||
            (cache_image.info.type != info.type && info.size != Extent3D{1, 1, 1})) {
            continue;
        }
        if (exact_fmt && info.pixel_format != cache_image.info.pixel_format) {
            continue;
        }
        image_id = cache_id;
    }

    // Try to resolve overlaps (if any)
    int view_mip{-1};
    int view_slice{-1};
    if (!image_id) {
        for (const auto& cache_id : image_ids) {
            view_mip = -1;
            view_slice = -1;

            const auto& merged_info = image_id ? slot_images[image_id].info : info;
            auto [overlap_image_id, overlap_view_mip, overlap_view_slice] =
                ResolveOverlap(merged_info, desc.type, cache_id, image_id);
            if (overlap_image_id) {
                image_id = overlap_image_id;
                view_mip = overlap_view_mip;
                view_slice = overlap_view_slice;
            }
        }
    }

    if (image_id) {
        Image& image_resolved = slot_images[image_id];
        if (exact_fmt && info.pixel_format != image_resolved.info.pixel_format) {
            // Cannot reuse this image as we need the exact requested format.
            image_id = {};
        } else if (image_resolved.info.resources < info.resources) {
            // The image was clearly picked up wrong.
            FreeImage(image_id);
            image_id = {};
            LOG_WARNING(Render_Vulkan, "Image overlap resolve failed");
        }
    }
    // Create and register a new image
    if (!image_id) {
        T3985::CauseScope cause_create{T3985::Causes::Instance().img_create};
        // Only old, clean images are discardable. Keep every overlap candidate and
        // anything used by this command buffer; current draw descriptors remain valid.
        T249::EvictionScope recovery{[&] {
            tile_manager.DiscardCompletedScratch();
            T718::Collect<ImageId>([&](auto visit) {
                lru_cache.ForEachItemBelow(gc_tick, visit);
            }, [&](ImageId old_id) {
                const auto& old = slot_images[old_id];
                if (old.tick_accessed_last >= scheduler.CurrentTick()) return T718::Current;
                if (old.SafeToDownload()) return T718::Download;
                if (True(old.flags & ImageFlagBits::GpuModified)) return T718::Modified;
                if (std::find(image_ids.begin(), image_ids.end(), old_id) != image_ids.end())
                    return T718::Overlap;
                return T718::Safe;
            }, [&](ImageId old_id) { FreeImage(old_id); });
        }, [&] { tile_manager.DiscardCompletedScratch(); }};
        image_id = slot_images.insert(instance, scheduler, blit_helper, slot_image_views, info);
        RegisterImage(image_id);
    }

    Image& image = slot_images[image_id];
    image.tick_accessed_last = scheduler.CurrentTick();
    TouchImage(image);

    // If the image requested is a subresource of the image from cache record its location.
    if (view_mip > 0) {
        desc.view_info.range.base.level = view_mip;
    }
    if (view_slice > 0) {
        desc.view_info.range.base.layer = view_slice;
    }

    return image_id;
}

ImageId TextureCache::FindImageFromRange(VAddr address, size_t size, bool ensure_valid) {
    ImageIdList image_ids;
    const auto collect = [&](ImageId image_id, Image& image) {
        if (ensure_valid && !image.SafeToDownload()) {
            return;
        }
        image_ids.push_back(image_id);
    };
    if (T8::Diag::Get(T8_DIAG_COMPUTE) == T8_COMPUTE_BASE_ADDR) {
        CP_UPSTREAM_REGION(RegionRange, true, address, size, collect);
    } else {
        CP_UPSTREAM_REGION(RegionRange, false, address, size, collect);
    }
    if (image_ids.size() == 1) {
        // Sometimes image size might not exactly match with requested buffer size
        // If we only found 1 candidate image use it without too many questions.
        return image_ids.back();
    }
    if (!image_ids.empty()) {
        for (s32 i = 0; i < image_ids.size(); ++i) {
            Image& image = slot_images[image_ids[i]];
            if (image.info.guest_size == size) {
                return image_ids[i];
            }
        }
        LOG_WARNING(Render_Vulkan,
                    "Failed to find exact image match for copy addr={:#x}, size={:#x}", address,
                    size);
    }
    return {};
}

ImageView& TextureCache::FindTexture(ImageId image_id, const ImageDesc& desc) {
    T8_CP_PROF_SCOPE(TextureCache_FindTexture);
    Image& image = slot_images[image_id];
    if (desc.type == BindingType::Storage) {
        image.flags |= ImageFlagBits::GpuModified;
        if (readback_linear_images && (!image.info.props.is_tiled || image.info.size.width <= 8) &&
            image.info.guest_address != 0) {
            std::unique_lock lk{download_images_mutex};
            download_images.emplace(image_id);
        }
    }
    UpdateImage(image_id);
    return image.FindView(desc.view_info);
}

ImageView& TextureCache::FindRenderTarget(ImageId image_id, const ImageDesc& desc) {
    T8_CP_PROF_SCOPE(TextureCache_FindRenderTarget);
    Image& image = slot_images[image_id];
    image.flags |= ImageFlagBits::GpuModified;
    if (readback_linear_images && (!image.info.props.is_tiled || image.info.size.width <= 8)) {
        std::unique_lock lk{download_images_mutex};
        download_images.emplace(image_id);
    }
    image.usage.render_target = 1u;
    UpdateImage(image_id);

    // Register meta data for this color buffer
    if (desc.info.meta_info.cmask_addr) {
        surface_metas.emplace(desc.info.meta_info.cmask_addr,
                              MetaDataInfo{.type = MetaType::CMask});
        image.info.meta_info.cmask_addr = desc.info.meta_info.cmask_addr;
    }

    if (desc.info.meta_info.fmask_addr) {
        surface_metas.emplace(desc.info.meta_info.fmask_addr,
                              MetaDataInfo{.type = MetaType::FMask});
        image.info.meta_info.fmask_addr = desc.info.meta_info.fmask_addr;
    }

    return image.FindView(desc.view_info, false);
}

ImageView& TextureCache::FindDepthTarget(ImageId image_id, const ImageDesc& desc) {
    T8_CP_PROF_SCOPE(TextureCache_FindDepthTarget);
    Image& image = slot_images[image_id];
    image.flags |= ImageFlagBits::GpuModified;
    image.usage.depth_target = 1u;
    UpdateImage(image_id);

    // Register meta data for this depth buffer
    if (desc.info.meta_info.htile_addr) {
        surface_metas.emplace(desc.info.meta_info.htile_addr,
                              MetaDataInfo{.type = MetaType::HTile,
                                           .clear_mask = image.info.meta_info.htile_clear_mask});
        image.info.meta_info.htile_addr = desc.info.meta_info.htile_addr;
    }

    // If there is a stencil attachment, link depth and stencil.
    if (desc.info.stencil_addr != 0) {
        ImageId stencil_id{};
#if T8_TEXCACHE_OPT
        std::unique_lock pt_lock{page_table_mutex};
#endif
        ForEachImageInRegion(desc.info.stencil_addr, desc.info.stencil_size,
                             [&](ImageId image_id, Image& image) {
                                 if (image.info.guest_address == desc.info.stencil_addr) {
                                     stencil_id = image_id;
                                 }
                             });
        if (!stencil_id) {
            T3985::CauseScope cause_create{T3985::Causes::Instance().img_create};
            ImageInfo info{};
            info.guest_address = desc.info.stencil_addr;
            info.guest_size = desc.info.stencil_size;
            info.size = desc.info.size;
            stencil_id =
                slot_images.insert(instance, scheduler, blit_helper, slot_image_views, info);
            RegisterImage(stencil_id);
        }
#if T8_TEXCACHE_OPT
        pt_lock.unlock();
#endif
        Image& stencil_image = slot_images[stencil_id];
        TouchImage(stencil_image);
        stencil_image.AssociateDepth(image_id, image.image_uid);
        RefreshImage(stencil_image);
    }

    return image.FindView(desc.view_info, false);
}

bool TextureCache::HasGpuModifiedImageInRegion(VAddr addr, size_t size) {
#if T8_TEXCACHE_OPT
    std::shared_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    bool found = false;
    ForEachImageInRegion(addr, size, [&](ImageId, Image& img) {
#if T8_TEXCACHE_OPT
        std::scoped_lock img_lock{img.mutex};
#endif
        if (True(img.flags & ImageFlagBits::GpuModified) &&
            True(img.flags & ImageFlagBits::GpuContentWritten) && img.Overlaps(addr, size)) {
            found = true;
            return true;
        }
        return false;
    });
    return found;
}

bool TextureCache::IsDirtyScanCurrent(const Image& image) const {
    if (!dirty_scanner || image.info.guest_size == 0) {
        return true;
    }
    const u32 flags = std::atomic_ref<u32>(
                          const_cast<u32&>(reinterpret_cast<const u32&>(image.flags)))
                          .load(std::memory_order_acquire);
    constexpr u32 GpuOwned = static_cast<u32>(ImageFlagBits::GpuModified) |
                             static_cast<u32>(ImageFlagBits::GpuContentWritten);
    if ((flags & GpuOwned) == GpuOwned) {
        return true;
    }
    return dirty_scanner->IsImageScanCurrent(image.last_scan_frame, image.last_scan_write_epoch);
}

void TextureCache::ScanImageIfNeeded(Image& image) {
    if (!dirty_scanner || image.depth_id || image.info.guest_size == 0) {
        return;
    }
    const u32 flags = std::atomic_ref<u32>(
                          const_cast<u32&>(reinterpret_cast<const u32&>(image.flags)))
                          .load(std::memory_order_acquire);
    constexpr u32 GpuOwned = static_cast<u32>(ImageFlagBits::GpuModified) |
                             static_cast<u32>(ImageFlagBits::GpuContentWritten);
    constexpr u32 GpuDirty = static_cast<u32>(ImageFlagBits::GpuDirty);
    if ((flags & GpuOwned) == GpuOwned || (flags & GpuDirty) != 0) {
        return;
    }
    dirty_scanner->ScanImage(image.info.guest_address, image.info.guest_size,
                             image.last_scan_frame, image.last_scan_write_epoch);
}

void TextureCache::RefreshImage(Image& image, bool allow_scan) {
    T8_CP_PROF_SCOPE(TextureCache_RefreshImage);
    // Stencil is tracked by a proxy image because guest depth and stencil have
    // separate allocations. Buffer writes must refresh only its associated aspect.
    if (image.depth_id) {
        if (False(image.flags & ImageFlagBits::GpuDirty)) {
            return;
        }
        Image& depth = slot_images[image.depth_id];
        if (depth.image_uid != image.depth_uid || depth.info.num_samples != 1) {
            return;
        }
        T3985::CauseScope cause_refresh{T3985::Causes::Instance().img_refresh};
        if (image.pending_uniform_stencil.has_value()) {
            T3157::Scope scope(T3157::Textures);
            T8::Profile::CpScope stencil_time{T8::Profile::cp_stencil_ns};
            scheduler.EndRendering();
            T487::BeginCategory(scheduler, T487::Category::Stencil);
            depth.Transit(vk::ImageLayout::eTransferDstOptimal,
                          vk::AccessFlagBits2::eTransferWrite, {});
            const vk::ClearDepthStencilValue clear_value{
                .depth = 0.0f,
                .stencil = *image.pending_uniform_stencil,
            };
            const vk::ImageSubresourceRange clear_range{
                .aspectMask = vk::ImageAspectFlagBits::eStencil,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = depth.info.resources.layers,
            };
            Blackbox116::Command(scheduler.CommandBuffer()).clearDepthStencilImage(
                depth.GetImage(), vk::ImageLayout::eTransferDstOptimal, clear_value, clear_range);
            depth.Transit(vk::ImageLayout::eGeneral,
                          vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite, {});
            T487::EndCategory(scheduler);
            ++T8::Profile::stencil_refreshes;
            ++T8::Profile::stencil_clear_fast;
            image.flags &= ~ImageFlagBits::Dirty;
            image.pending_uniform_stencil.reset();
            return;
        }
        T3157::Scope scope(T3157::Textures);
        T8::Profile::CpScope stencil_time{T8::Profile::cp_stencil_ns};
        scheduler.EndRendering();
        T487::BeginCategory(scheduler, T487::Category::StencilFlush);
        const auto [source, source_offset] =
            buffer_cache.ObtainBufferForImage(image.info.guest_address, image.info.guest_size,
                False(image.flags & (ImageFlagBits::CpuDirty | ImageFlagBits::MaybeCpuDirty)));
        if (auto barrier = source->GetBarrier(vk::AccessFlagBits2::eTransferRead,
                                              vk::PipelineStageFlagBits2::eTransfer)) {
            Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{
                .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &*barrier});
        }
        // ObtainBufferForImage performs host cache maintenance for CPU writes.
        ImageInfo stencil_info = depth.info;
        stencil_info.guest_address = image.info.guest_address;
        stencil_info.guest_size = image.info.guest_size;
        stencil_info.num_bits = 8;
        stencil_info.pixel_format = vk::Format::eR8Uint;
        stencil_info.mips_layout[0].size = image.info.guest_size;
        stencil_info.mips_layout[0].offset = 0;
        T487::EndCategory(scheduler);
        const auto [buffer, offset] =
            [&] { T3157::Scope scope(T3157::Detile); T8::Profile::CpScope detile_time{T8::Profile::cp_detile_ns};
            return tile_manager.DetileImage(source->Handle(), source_offset, stencil_info, true); }();
        T487::BeginCategory(scheduler, T487::Category::StencilCopy);
        const vk::BufferMemoryBarrier2 barrier{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
            .buffer = buffer, .offset = offset, .size = image.info.guest_size};
        Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{
            .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &barrier});
        depth.Transit(vk::ImageLayout::eTransferDstOptimal,
                      vk::AccessFlagBits2::eTransferWrite, {});
        const vk::BufferImageCopy copy{
            .bufferOffset = offset,
            .bufferRowLength = stencil_info.pitch,
            .bufferImageHeight = stencil_info.mips_layout[0].height,
            .imageSubresource{.aspectMask = vk::ImageAspectFlagBits::eStencil,
                              .mipLevel = 0, .baseArrayLayer = 0,
                              .layerCount = stencil_info.resources.layers},
            .imageExtent = {stencil_info.size.width, stencil_info.size.height, 1}};
        ++T8::Profile::stencil_refreshes;
        ++T8::Profile::stencil_copy_fallback;
        T8::Profile::img_upload_bytes += image.info.guest_size;
        Blackbox116::Command(scheduler.CommandBuffer()).copyBufferToImage(buffer, depth.GetImage(),
            vk::ImageLayout::eTransferDstOptimal, copy);
        depth.Transit(vk::ImageLayout::eGeneral,
                      vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                      vk::AccessFlagBits2::eDepthStencilAttachmentWrite, {});
        T487::EndCategory(scheduler);
        image.flags &= ~ImageFlagBits::Dirty;
        return;
    }

#ifdef T8_DIRTY_SCANNER_TEST
    if (t8_test_fresh_image_addr && t8_test_fresh_image_addr == image.info.guest_address) {
        ASSERT(True(image.flags & ImageFlagBits::GpuModified));
        ASSERT(False(image.flags & ImageFlagBits::GpuContentWritten));
        ASSERT(!HasGpuModifiedImageInRegion(image.info.guest_address, image.info.guest_size));
        ++t8_test_fresh_image_checks;
        t8_test_fresh_image_addr = 0;
    }
#endif
    // GpuModified is set at binding time, before the initial upload. Only actual
    // GPU content establishes ownership; GpuDirty then selects a newer GPU buffer
    // alias (including the stencil proxy handled above), never stale guest RAM.
    const bool gpu_owned = True(image.flags & ImageFlagBits::GpuModified) &&
                           True(image.flags & ImageFlagBits::GpuContentWritten);
    if (gpu_owned && False(image.flags & ImageFlagBits::GpuDirty) &&
        False(image.flags & ImageFlagBits::CpuDirty) &&
        False(image.flags & ImageFlagBits::MaybeCpuDirty)) {
        return;
    }
    if (allow_scan && dirty_scanner && !gpu_owned &&
        False(image.flags & ImageFlagBits::GpuDirty) && image.info.guest_size > 0) {
        dirty_scanner->ScanImage(image.info.guest_address, image.info.guest_size,
                                 image.last_scan_frame, image.last_scan_write_epoch);
    }
    if (False(image.flags & ImageFlagBits::Dirty) || image.info.num_samples > 1) {
        return;
    }

    T3985::CauseScope cause_refresh{T3985::Causes::Instance().img_refresh};
    T3157::Scope scope(T3157::Textures);
    RENDERER_TRACE;
    TRACE_HINT(fmt::format("{:x}:{:x}", image.info.guest_address, image.info.guest_size));

    if (True(image.flags & ImageFlagBits::MaybeCpuDirty) &&
        False(image.flags & ImageFlagBits::CpuDirty)) {
        // The image size should be less than page size to be considered MaybeCpuDirty
        // So this calculation should be very uncommon and reasonably fast
        // For now we'll just check up to 64 first pixels
        const auto addr = T8::GuestCast<u8*>(image.info.guest_address);
        const u32 w = std::min(image.info.size.width, u32(8));
        const u32 h = std::min(image.info.size.height, u32(8));

        const u32 s_w = image.info.props.is_block ? Common::DivCeil(w, 4u) : w;
        const u32 s_h = image.info.props.is_block ? Common::DivCeil(h, 4u) : h;
        const u32 size = s_w * s_h * (image.info.num_bits / 8);
        const u64 hash = CP_UPSTREAM_MEASURE(HashReduced, XXH3_64bits(addr, size));
        if (image.hash == hash) {
            image.flags &= ~ImageFlagBits::MaybeCpuDirty;
            return;
        }
        image.hash = hash;
    }

    const u32 num_layers = image.info.resources.layers;
    const u32 num_mips = image.info.resources.levels;
    const bool is_gpu_modified = True(image.flags & ImageFlagBits::GpuModified);
    const bool is_gpu_dirty = True(image.flags & ImageFlagBits::GpuDirty);

    uint64_t uploaded_bytes = 0;
    boost::container::small_vector<vk::BufferImageCopy, 14> image_copies;
    for (u32 m = 0; m < num_mips; m++) {
        const u32 width = std::max(image.info.size.width >> m, 1u);
        const u32 height = std::max(image.info.size.height >> m, 1u);
        const u32 depth =
            image.info.props.is_volume ? std::max(image.info.size.depth >> m, 1u) : 1u;
        const auto [mip_size, mip_pitch, mip_height, mip_offset] = image.info.mips_layout[m];

        // Protect GPU modified resources from accidental CPU reuploads.
        if (is_gpu_modified && !is_gpu_dirty) {
            const u8* addr = T8::GuestCast<u8*>(image.info.guest_address);
            const u64 hash = CP_UPSTREAM_MEASURE(HashMip, XXH3_64bits(addr + mip_offset, mip_size));
            if (image.mip_hashes[m] == hash) {
                continue;
            }
            image.mip_hashes[m] = hash;
        }

        const u32 extent_width = mip_pitch ? std::min(mip_pitch, width) : width;
        const u32 extent_height = mip_height ? std::min(mip_height, height) : height;
        uploaded_bytes += mip_size;
        image_copies.push_back({
            .bufferOffset = mip_offset,
            .bufferRowLength = mip_pitch,
            .bufferImageHeight = mip_height,
            .imageSubresource{
                .aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
                .mipLevel = m,
                .baseArrayLayer = 0,
                .layerCount = num_layers,
            },
            .imageOffset = {0, 0, 0},
            .imageExtent = {extent_width, extent_height, depth},
        });
    }

    if (image_copies.empty()) {
        image.flags &= ~ImageFlagBits::Dirty;
        return;
    }

    T8::Profile::CpScope upload_time{T8::Profile::cp_upload_ns};
    T400::Upload(image.info.guest_address);
    T8::Profile::img_upload_bytes += uploaded_bytes;
    // Exclude initial loads and GPU buffer aliases from CPU RT refreshes.
    if (gpu_owned && !is_gpu_dirty) ++T8::Profile::rt_reuploads;
    scheduler.EndRendering();
    T487::BeginCategory(scheduler, T487::Category::UploadDetile);

    if (o2o_replace_texture_in_place &&
        image.info.props.is_block && !image.info.props.is_volume &&
        image.info.resources.layers == 1 && !is_gpu_modified && !is_gpu_dirty &&
        image.info.size.width == image.info.size.height &&
        (image.info.size.width == 128u || image.info.size.width == 256u)) {
        o2o_replace_texture_in_place(
            T8::GuestCast<u8*>(image.info.guest_address + image.info.mips_layout[0].offset),
            image.info.size.width, image.info.size.height, image.info.mips_layout[0].size);
    }

    const auto [in_buffer, in_offset] =
        buffer_cache.ObtainBufferForImage(image.info.guest_address, image.info.guest_size);
    if (auto barrier = in_buffer->GetBarrier(vk::AccessFlagBits2::eTransferRead,
                                             vk::PipelineStageFlagBits2::eTransfer)) {
        Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{
            .dependencyFlags = vk::DependencyFlagBits::eByRegion,
            .bufferMemoryBarrierCount = 1,
            .pBufferMemoryBarriers = &barrier.value(),
        });
    }

#if ME1_HOST_IMPORT_BUFFERS
    if (in_buffer->Handle() == vk::Buffer{T351::imported.buffer}) {
        ASSERT_MSG(T351::QueueFlush(in_offset,image.info.guest_size),"host image flush failed");
    }
#endif
    const auto [buffer, offset] =
        [&] { T3157::Scope scope(T3157::Detile); T8::Profile::CpScope detile_time{T8::Profile::cp_detile_ns};
            return tile_manager.DetileImage(in_buffer->Handle(), in_offset, image.info); }();
    for (auto& copy : image_copies) {
        copy.bufferOffset += offset;
    }

    static unsigned me2_tc_up = 0;
    const unsigned me2_tc_id = ++me2_tc_up;
    if (me2_tc_id <= 8 && me2_rlog_line) {
        char mb[80];
        std::snprintf(mb, sizeof mb, "ME2_TC #%u before_upload sz=%u", me2_tc_id, image.info.guest_size);
        me2_rlog_line(mb);
    }
    {T3157::Scope scope(T3157::Upload);image.Upload(image_copies, buffer, offset);}
    if (me2_tc_id <= 8 && me2_rlog_line) {
        char mb[80];
        std::snprintf(mb, sizeof mb, "ME2_TC #%u after_upload", me2_tc_id);
        me2_rlog_line(mb);
    }
    T487::EndCategory(scheduler);
}

vk::Sampler TextureCache::GetSampler(const AmdGpu::Sampler& sampler,
                                     AmdGpu::BorderColorBuffer border_color_base) {
    const u64 hash = XXH3_64bits(&sampler, sizeof(sampler));

#if !T8_TEXCACHE_OPT
    std::scoped_lock lock{samplers_mutex};
#endif
    const auto [it, new_sampler] = samplers.try_emplace(hash, instance, sampler, border_color_base);
    if (new_sampler) {
        samplers.at(hash).lru_id = sampler_lru_cache.Insert(hash, gc_tick);
    } else {
        sampler_lru_cache.Touch(it->second.lru_id, gc_tick);
    }

    return it->second.Handle();
}

void TextureCache::RegisterImage(ImageId image_id) {
    ++T31::registered;
    BumpEpoch();
    Image& image = slot_images[image_id];
    ASSERT_MSG(False(image.flags & ImageFlagBits::Registered),
               "Trying to register an already registered image");
    image.flags |= ImageFlagBits::Registered;
    total_used_memory += Common::AlignUp(image.info.guest_size, 1024);
    T32::image_bytes += Common::AlignUp(image.info.guest_size,1024);
    image.lru_id = lru_cache.Insert(image_id, gc_tick);
    image.lru_touched_tick = gc_tick;
#if T8_TEXCACHE_OPT
    ForEachPage(image.info.guest_address, image.info.guest_size,
                [this, image_id, addr = image.info.guest_address, size = image.info.guest_size](u64 page) {
                    page_table[page].push_back(PageTableEntry{image_id, addr, size});
                });
#else
    ForEachPage(image.info.guest_address, image.info.guest_size,
                [this, image_id](u64 page) { page_table[page].push_back(image_id); });
#endif
}

void TextureCache::UnregisterImage(ImageId image_id) {
    --T31::registered;
    BumpEpoch();
    Image& image = slot_images[image_id];
    ASSERT_MSG(True(image.flags & ImageFlagBits::Registered),
               "Trying to unregister an already unregistered image");
    image.flags &= ~ImageFlagBits::Registered;
    lru_cache.Free(image.lru_id);
    total_used_memory -= Common::AlignUp(image.info.guest_size, 1024);
    T32::image_bytes -= Common::AlignUp(image.info.guest_size,1024);
    ForEachPage(image.info.guest_address, image.info.guest_size, [this, image_id](u64 page) {
        const auto page_it = page_table.find(page);
        if (page_it == nullptr) {
            UNREACHABLE_MSG("Unregistering unregistered page=0x{:x}", page << PageShift);
            return;
        }
        auto& image_ids = *page_it;
#if T8_TEXCACHE_OPT
        const auto vector_it = std::ranges::find(image_ids, image_id, &PageTableEntry::image_id);
#else
        const auto vector_it = std::ranges::find(image_ids, image_id);
#endif
        if (vector_it == image_ids.end()) {
            ASSERT_MSG(false, "Unregistering unregistered image in page=0x{:x}", page << PageShift);
            return;
        }
        image_ids.erase(vector_it);
    });
}

void TextureCache::TrackImage(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_begin = image.info.guest_address;
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (image_begin == image.track_addr && image_end == image.track_addr_end) {
        return;
    }

    if (!image.IsTracked()) {
        // Re-track the whole image
        image.track_addr = image_begin;
        image.track_addr_end = image_end;
        tracker.UpdatePageWatchers<1>(image_begin, image.info.guest_size);
    } else {
        if (image_begin < image.track_addr) {
            TrackImageHead(image_id);
        }
        if (image.track_addr_end < image_end) {
            TrackImageTail(image_id);
        }
    }
}

void TextureCache::TrackImageHead(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_begin = image.info.guest_address;
    if (image_begin == image.track_addr) {
        return;
    }
    ASSERT(image.track_addr != 0 && image_begin < image.track_addr);
    const auto size = image.track_addr - image_begin;
    image.track_addr = image_begin;
    tracker.UpdatePageWatchers<1>(image_begin, size);
}

void TextureCache::TrackImageTail(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (image_end == image.track_addr_end) {
        return;
    }
    ASSERT(image.track_addr_end != 0 && image.track_addr_end < image_end);
    const auto addr = image.track_addr_end;
    const auto size = image_end - image.track_addr_end;
    image.track_addr_end = image_end;
    tracker.UpdatePageWatchers<1>(addr, size);
}

void TextureCache::UntrackImage(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!image.IsTracked()) {
        return;
    }
    const auto addr = image.track_addr;
    const auto size = image.track_addr_end - image.track_addr;
    image.track_addr = 0;
    image.track_addr_end = 0;
    if (size != 0) {
        tracker.UpdatePageWatchers<false>(addr, size);
    }
}

void TextureCache::UntrackImageHead(ImageId image_id) {
    auto& image = slot_images[image_id];
    const auto image_begin = image.info.guest_address;
    if (!image.IsTracked() || image_begin < image.track_addr) {
        return;
    }
    const auto addr = tracker.GetNextPageAddr(image_begin);
    const auto size = addr - image_begin;
    image.track_addr = addr;
    if (image.track_addr == image.track_addr_end) {
        // This image spans only 2 pages and both are modified,
        // but the image itself was not directly affected.
        // Cehck its hash later.
        MarkAsMaybeDirty(image_id, image);
    }
    tracker.UpdatePageWatchers<false>(image_begin, size);
}

void TextureCache::UntrackImageTail(ImageId image_id) {
    auto& image = slot_images[image_id];
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (!image.IsTracked() || image.track_addr_end < image_end) {
        return;
    }
    ASSERT(image.track_addr_end != 0);
    const auto addr = tracker.GetPageAddr(image_end);
    const auto size = image_end - addr;
    image.track_addr_end = addr;
    if (image.track_addr == image.track_addr_end) {
        // This image spans only 2 pages and both are modified,
        // but the image itself was not directly affected.
        // Cehck its hash later.
        MarkAsMaybeDirty(image_id, image);
    }
    tracker.UpdatePageWatchers<false>(addr, size);
}

void TextureCache::GarbageCollectImages() {
#if T8_TEXCACHE_OPT
    std::unique_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    const auto mode=T8::Diag::Get(T8_DIAG_GC);
    T514BudgetSnapshot budget{};
    const auto read_budget=[&] {
        ASSERT_MSG(t514_budget_snapshot(1,sizeof(budget),&budget)==0 && budget.initialized,
                   "T1406 admission snapshot unavailable");
        total_used_memory=T292::BlockBytes(instance.GetAllocator());
    };
    read_budget();
    const auto all=Recovery1403::Compute(budget.total_limit,mode);
    const auto host=Recovery1403::Compute(budget.host_visible_limit,mode);
    const Recovery1403::Thresholds legacy{Recovery1403::Scale(trigger_gc_memory,mode),Recovery1403::Scale(pressure_gc_memory,mode),Recovery1403::Scale(critical_gc_memory,mode)};
    const auto levels=[&] {return Recovery1403::Classify(budget.total_committed,budget.host_visible_committed,total_used_memory,all,host,legacy);};
    static uint64_t logged_total{},logged_host{}; static unsigned logged_mode=~0u;
    if(logged_total!=budget.total_limit || logged_host!=budget.host_visible_limit || logged_mode!=mode){
        std::fprintf(stderr,"T1406_GC mode=%u total_limit=%llu host_limit=%llu total=%llu/%llu/%llu host=%llu/%llu/%llu legacy=%llu/%llu/%llu committed=%llu host_committed=%llu\n",mode,(unsigned long long)budget.total_limit,(unsigned long long)budget.host_visible_limit,(unsigned long long)all.trigger,(unsigned long long)all.pressure,(unsigned long long)all.critical,(unsigned long long)host.trigger,(unsigned long long)host.pressure,(unsigned long long)host.critical,(unsigned long long)legacy.trigger,(unsigned long long)legacy.pressure,(unsigned long long)legacy.critical,(unsigned long long)budget.total_committed,(unsigned long long)budget.host_visible_committed);
        logged_total=budget.total_limit;logged_host=budget.host_visible_limit;logged_mode=mode;
    }
    if(!levels().trigger)return;
    if(levels().host_pressure){tile_manager.DiscardCompletedScratch();scheduler.PopPendingOperations();read_budget();}

    bool pressured = false;
    bool aggresive = false;
    u64 ticks_to_destroy = 0;
    size_t num_deletions = 0;

    const auto configure = [&](bool allow_aggressive) {
        pressured = levels().pressure;
        aggresive = allow_aggressive && levels().critical;
        ticks_to_destroy = aggresive ? 160 : pressured ? 80 : 16;
        ticks_to_destroy = std::min(ticks_to_destroy, gc_tick);
        num_deletions = aggresive ? 40 : pressured ? 20 : 10;
    };
    const auto clean_up = [&](ImageId image_id) {
        if (num_deletions == 0) {
            return true;
        }
        ++T31::visited;
        auto& image = slot_images[image_id];
        const bool download = image.SafeToDownload();
        const bool tiled = image.info.IsTiled();
        if (tiled && download) {
            ++T31::skipped;
            // This is a workaround for now. We can't handle non-linear image downloads.
            return false;
        }
        if (download && !pressured) {
            ++T31::skipped;
            return false;
        }
        if (download) {
            DownloadImageMemory(image_id);
        }
        --num_deletions;
        ++T31::evicted;
        FreeImage(image_id);
        read_budget();
        if (!levels().critical) {
            if (aggresive) {
                num_deletions >>= 2;
                aggresive = false;
                return false;
            }
            if (pressured && !levels().pressure) {
                num_deletions >>= 1;
                pressured = false;
            }
        }
        return false;
    };

    // Try to remove anything old enough and not high priority.
    configure(false);
    lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);

    if (levels().critical) {
        // If we are still over the critical limit, run an aggressive GC
        configure(true);
        lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);
    }
}

void TextureCache::GarbageCollectSamplers() {
    total_used_samplers = samplers.size();
    if (total_used_samplers < trigger_gc_samplers) {
        return;
    }
#if !T8_TEXCACHE_OPT
    std::scoped_lock lock{samplers_mutex};
#endif
    bool pressured = false;
    bool aggresive = false;
    u64 ticks_to_destroy = 0;
    size_t num_deletions = 0;

    const auto configure = [&](bool allow_aggressive) {
        pressured = total_used_samplers >= pressure_gc_samplers;
        aggresive = allow_aggressive && total_used_samplers >= critical_gc_samplers;
        ticks_to_destroy = aggresive ? 160 : pressured ? 80 : 16;
        ticks_to_destroy = std::min(ticks_to_destroy, gc_tick);
        num_deletions = aggresive ? 40 : pressured ? 20 : 10;
    };
    const auto clean_up = [&](u64 hash) {
        if (num_deletions == 0) {
            return true;
        }
        --num_deletions;
        const size_t lru_id = samplers.at(hash).lru_id;
        samplers.erase(hash);
        sampler_lru_cache.Free(lru_id);
        BumpEpoch();
        BumpSamplerEpoch();
        return false;
    };

    // Try to remove anything old enough and not high priority.
    configure(false);
    sampler_lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);

    if (total_used_samplers >= critical_gc_samplers) {
        // If we are still over the critical limit, run an aggressive GC
        configure(true);
        sampler_lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);
    }
}

void TextureCache::RunGarbageCollector() {
    T8_CP_PROF_SCOPE(TextureCache_RunGarbageCollector);
    SCOPE_EXIT {
        ++gc_tick;
    };

    GarbageCollectImages();
    GarbageCollectSamplers();
}

void TextureCache::TouchImage(Image& image) {
    if (False(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    lru_cache.Touch(image.lru_id, gc_tick);
    image.lru_touched_tick = gc_tick;
}

void TextureCache::DeleteImage(ImageId image_id) {
    BumpEpoch();
    Image& image = slot_images[image_id];
    Blackbox116::Life(2,3,Blackbox116::Id(image.GetImage()),0,image.info.guest_size,scheduler.CurrentTick(),scheduler.GetMasterSemaphore()->KnownGpuTick());
    ASSERT_MSG(!image.IsTracked(), "Image was not untracked");
    ASSERT_MSG(False(image.flags & ImageFlagBits::Registered), "Image was not unregistered");

    // Remove any registered meta areas.
    const auto& meta_info = image.info.meta_info;
    if (meta_info.cmask_addr) {
        surface_metas.erase(meta_info.cmask_addr);
    }
    if (meta_info.fmask_addr) {
        surface_metas.erase(meta_info.fmask_addr);
    }
    if (meta_info.htile_addr) {
        surface_metas.erase(meta_info.htile_addr);
    }

    {
        std::unique_lock lk{download_images_mutex};
        if (download_images.contains(image_id)) {
            download_images.erase(image_id);
        }
    }

    // Reclaim image and any image views it references.
    const auto reclaim = [this, image_id] {
        Image& image = slot_images[image_id];
        for (auto& backing : image.backing_images) {
            for (const ImageViewId image_view_id : backing.image_view_ids) {
                slot_image_views.erase(image_view_id);
            }
        }
        slot_images.erase(image_id);
    };
    // T249: current-draw image views may still be bound; keep them past M1.
    Candidate115::Retire(scheduler,[this, reclaim, epoch = T249::retiring_old ? 0 : T249::Epoch()]() mutable {
        if (T249::KeepYoung(epoch)) {
            ++T249::kept_young;
            scheduler.DeferOperation(std::move(reclaim));
            return;
        }
        reclaim();
    });
}

} // namespace VideoCore

#else
// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <xxhash.h>
#include <atomic>

#include "common/assert.h"
#include "common/debug.h"
#include "common/div_ceil.h"
#include "common/scope_exit.h"
#include "core/emulator_settings.h"
#include "core/memory.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/page_manager.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/host_compatibility.h"
#include "t8_dirty_scanner.h"
#include "t400_metrics.h"
#include "video_core/texture_cache/texture_cache.h"
#include "video_core/texture_cache/tile_manager.h"

#include "t292_budget.h"
#include "t31_metrics.h"
#include "t32_drain.h"
#if ME1_HOST_IMPORT_BUFFERS
#include "t351_host_import.h"
#endif
namespace VideoCore {

static constexpr u64 PageShift = 12;
static constexpr u64 NumFramesBeforeRemoval = 32;

TextureCache::TextureCache(const Vulkan::Instance& instance_, Vulkan::Scheduler& scheduler_,
                           AmdGpu::Liverpool* liverpool_, BufferCache& buffer_cache_,
                           PageManager& tracker_)
    : instance{instance_}, scheduler{scheduler_}, liverpool{liverpool_},
      buffer_cache{buffer_cache_}, tracker{tracker_}, blit_helper{instance, scheduler},
      tile_manager{instance, scheduler, buffer_cache.GetUtilityBuffer(MemoryUsage::Stream)},
      readback_linear_images{EmulatorSettings.IsReadbackLinearImagesEnabled()} {

    u32 max_samplers = instance.GetMaxSamplerAllocationCount();
    trigger_gc_samplers = max_samplers * 3 / 4;
    pressure_gc_samplers = max_samplers * 7 / 8;
    critical_gc_samplers = max_samplers * 15 / 16;

#ifdef __SWITCH__
    trigger_gc_memory = 2600ULL * 1024 * 1024;
    pressure_gc_memory = 2850ULL * 1024 * 1024;
    critical_gc_memory = 3100ULL * 1024 * 1024;
#else
    trigger_gc_memory = T292_BUDGET_MIB ? T292::Budget()/2 : T32::Trigger;
    pressure_gc_memory = T292_BUDGET_MIB ? T292::Budget()*7/10 : T32::Pressure;
    critical_gc_memory = T292_BUDGET_MIB ? T292::Budget()*85/100 : T32::Critical;
#endif
}

TextureCache::~TextureCache() = default;

void TextureCache::ProcessDownloadImages() {
    std::unique_lock lk{download_images_mutex};
    for (const ImageId image_id : download_images) {
        DownloadImageMemory(image_id, true);
    }
    download_images.clear();
}

void TextureCache::DownloadImageMemory(ImageId image_id, bool sync) {
    Image& image = slot_images[image_id];
    if (False(image.flags & ImageFlagBits::GpuModified)) {
        return;
    }
    T3985::CauseScope cause_download{T3985::Causes::Instance().img_download};
    auto& download_buffer = buffer_cache.GetUtilityBuffer(MemoryUsage::Download);
    const u32 download_size = image.info.pitch * image.info.size.height * image.info.size.depth *
                              image.info.resources.layers * (image.info.num_bits / 8);
    ASSERT(download_size <= image.info.guest_size);
    const auto [download, offset] = download_buffer.Map(download_size);
    download_buffer.Commit();
    const vk::BufferImageCopy image_download = {
        .bufferOffset = offset,
        .bufferRowLength = image.info.pitch,
        .bufferImageHeight = image.info.size.height,
        .imageSubresource =
            {
                .aspectMask = image.info.props.is_depth ? vk::ImageAspectFlagBits::eDepth
                                                        : vk::ImageAspectFlagBits::eColor,
                .mipLevel = 0,
                .baseArrayLayer = 0,
                .layerCount = image.info.resources.layers,
            },
        .imageOffset = {0, 0, 0},
        .imageExtent = {image.info.size.width, image.info.size.height, image.info.size.depth},
    };
    scheduler.EndRendering();
    const auto cmdbuf = scheduler.CommandBuffer();
    image.Transit(vk::ImageLayout::eTransferSrcOptimal, vk::AccessFlagBits2::eTransferRead, {});
    Blackbox116::Command(cmdbuf).copyImageToBuffer(image.GetImage(), vk::ImageLayout::eTransferSrcOptimal,
                             download_buffer.Handle(), image_download);

    if (sync) {
        { T8::Profile::FinishScope site{T8::Profile::FinishSite::Image}; scheduler.Finish(); }
#ifdef ME1_OVERLAP_TRACE
        const bool wrote_guest =
#endif
        Core::Memory::Instance()->TryWriteBacking(std::bit_cast<u8*>(image.info.guest_address),
                                                  download, download_size);
#ifdef ME1_OVERLAP_TRACE
        if (wrote_guest && download_size > 0) lift_overlap_trace_guest_write(6);
#endif
    } else {
        scheduler.DeferPriorityOperation(
            [this, device_addr = image.info.guest_address, download, download_size] {
#ifdef ME1_OVERLAP_TRACE
                const bool wrote_guest =
#endif
                Core::Memory::Instance()->TryWriteBacking(std::bit_cast<u8*>(device_addr), download,
                                                          download_size);
#ifdef ME1_OVERLAP_TRACE
                if (wrote_guest && download_size > 0) lift_overlap_trace_guest_write(6);
#endif
            });
    }
}

void TextureCache::MarkAsMaybeDirty(ImageId image_id, Image& image) {
    if (image.hash == 0) {
        // Initialize hash
        const u8* addr = std::bit_cast<u8*>(image.info.guest_address);
        image.hash = CP_UPSTREAM_MEASURE(HashInitial, XXH3_64bits(addr, image.info.guest_size));
    }
    image.flags |= ImageFlagBits::MaybeCpuDirty;
    image.pending_uniform_stencil.reset();
    UntrackImage(image_id);
}

void TextureCache::InvalidateMemory(VAddr addr, size_t size) {
    T8_CP_PROF_SCOPE(TextureCache_InvalidateMemory);
#if T8_TEXCACHE_OPT
    // Attribution: shadps4-emu/shadPS4 PR #5219 (author: raphaelthegreat, GPL-2.0-or-later)
    std::shared_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    const auto pages_start = PageManager::GetPageAddr(addr);
    const auto pages_end = PageManager::GetNextPageAddr(addr + size - 1);
    bool touched = false;
    const auto invalidate = [&](ImageId image_id, Image& image) {
#if T8_TEXCACHE_OPT
        std::scoped_lock img_lock{image.mutex};
#endif
        touched = true;
        const auto image_begin = image.info.guest_address;
        const auto image_end = image.info.guest_address + image.info.guest_size;
        if (image.Overlaps(addr, size)) {
            // Modified region overlaps image, so the image was definitely accessed by this fault.
            // Untrack the image, so that the range is unprotected and the guest can write freely.
            image.flags |= ImageFlagBits::CpuDirty;
            image.pending_uniform_stencil.reset();
            UntrackImage(image_id);
        } else if (pages_end < image_end) {
            // This page access may or may not modify the image.
            // We should not mark it as dirty now. If it really was modified
            // it will receive more invalidations on its other pages.
            // Remove tracking from this page only.
            UntrackImageHead(image_id);
        } else if (image_begin < pages_start) {
            // This page access does not modify the image but the page should be untracked.
            // We should not mark this image as dirty now. If it really was modified
            // it will receive more invalidations on its other pages.
            UntrackImageTail(image_id);
        } else {
            // Image begins and ends on this page so it can not receive any more invalidations.
            // We will check it's hash later to see if it really was modified.
            MarkAsMaybeDirty(image_id, image);
        }
    };
    CP_UPSTREAM_REGION(RegionInvalidate, false, pages_start, pages_end - pages_start, invalidate);
    if (touched) {
        BumpEpoch();
    }
}

void TextureCache::InvalidateMemoryFromGPU(VAddr address, size_t max_size) {
#if T8_TEXCACHE_OPT
    std::shared_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    bool touched = false;
    ForEachImageInRegion(address, max_size, [&](ImageId image_id, Image& image) {
#if T8_TEXCACHE_OPT
        std::scoped_lock img_lock{image.mutex};
#endif
        image.pending_uniform_stencil.reset();
        if (T8::Diag::Get(T8_DIAG_COMPUTE)==T8_COMPUTE_BASE_ADDR && image.info.guest_address != address) return;
        t450_gpu_dirty_marks.fetch_add(1, std::memory_order_relaxed);
        ++T8::Profile::t450_gpu_dirty_marks;
        // Ensure image is reuploaded when accessed again.
        image.flags |= ImageFlagBits::GpuDirty;
        touched = true;
    });
    if (touched) {
        BumpEpoch();
    }
}

void TextureCache::MarkUniformStencilFill(VAddr addr, u64 size, u8 value) {
    if (size == 0) {
        return;
    }
#if T8_TEXCACHE_OPT
    std::shared_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    bool touched = false;
    ForEachImageInRegion(addr, size, [&](ImageId, Image& image) {
#if T8_TEXCACHE_OPT
        std::scoped_lock img_lock{image.mutex};
#endif
        if (!GetAssociatedDepth(image)) {
            return;
        }
        const u64 img_size = image.info.guest_size;
        if (img_size > 0 && size >= img_size && addr <= image.info.guest_address &&
            (image.info.guest_address - addr) <= (size - img_size)) {
            image.pending_uniform_stencil = value;
            image.flags |= ImageFlagBits::GpuDirty;
            touched = true;
        } else {
            image.pending_uniform_stencil.reset();
        }
    });
    if (touched) {
        BumpEpoch();
    }
}

void TextureCache::ClearPendingUniformStencil(VAddr addr, u64 size) {
    if (size == 0) {
        return;
    }
#if T8_TEXCACHE_OPT
    std::shared_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    ForEachImageInRegion(addr, size, [&](ImageId, Image& image) {
#if T8_TEXCACHE_OPT
        std::scoped_lock img_lock{image.mutex};
#endif
        image.pending_uniform_stencil.reset();
    });
}

void TextureCache::UnmapMemory(VAddr cpu_addr, size_t size) {
#if T8_TEXCACHE_OPT
    std::unique_lock lk{page_table_mutex};
#else
    std::scoped_lock lk{mutex};
#endif

    ImageIdList deleted_images;
    ForEachImageInRegion(cpu_addr, size, [&](ImageId id, Image&) { deleted_images.push_back(id); });
    for (const ImageId id : deleted_images) {
        // TODO: Download image data back to host.
#if T8_TEXCACHE_OPT
        {
            std::scoped_lock img_lock{slot_images[id].mutex};
        }
#endif
        FreeImage(id);
    }
}

ImageId TextureCache::ResolveDepthOverlap(const ImageInfo& requested_info, BindingType binding,
                                          ImageId cache_image_id) {
    auto& cache_image = slot_images[cache_image_id];

    if (!cache_image.info.props.is_depth && !requested_info.props.is_depth) {
        return {};
    }

    const bool stencil_match =
        requested_info.props.has_stencil == cache_image.info.props.has_stencil;
    const bool bpp_match = requested_info.num_bits == cache_image.info.num_bits;

    // If an image in the cache has less slices we need to expand it
    bool recreate = cache_image.info.resources < requested_info.resources;

    switch (binding) {
    case BindingType::Texture:
        // The guest requires a depth sampled texture, but cache can offer only Rxf. Need to
        // recreate the image.
        recreate |= requested_info.props.is_depth && !cache_image.info.props.is_depth;
        break;
    case BindingType::Storage:
        // If the guest is going to use previously created depth as storage, the image needs to be
        // recreated. (TODO: Probably a case with linear rgba8 aliasing is legit)
        recreate |= cache_image.info.props.is_depth;
        break;
    case BindingType::RenderTarget:
        // Render target can have only Rxf format. If the cache contains only Dx[S8] we need to
        // re-create the image.
        ASSERT(!requested_info.props.is_depth);
        recreate |= cache_image.info.props.is_depth;
        break;
    case BindingType::DepthTarget:
        // The guest has requested previously allocated texture to be bound as a depth target.
        // In this case we need to convert Rx float to a Dx[S8] as requested
        recreate |= !cache_image.info.props.is_depth;

        // The guest is trying to bind a depth target and cache has it. Need to be sure that aspects
        // and bpp match
        recreate |= cache_image.info.props.is_depth && !(stencil_match && bpp_match);
        break;
    default:
        break;
    }

    if (recreate) {
        ImageId new_image_id{};
        auto new_info = requested_info;
        new_info.resources = std::max(requested_info.resources, cache_image.info.resources);
        {
            T3985::CauseScope cause_create{T3985::Causes::Instance().img_create};
            new_image_id =
                slot_images.insert(instance, scheduler, blit_helper, slot_image_views, new_info);
            RegisterImage(new_image_id);
        }

        // Inherit image usage
        auto& new_image = slot_images[new_image_id];
        new_image.usage = cache_image.usage;
        new_image.flags &= ~ImageFlagBits::Dirty;
        // When creating a depth buffer through overlap resolution don't clear it on first use.
        new_image.info.meta_info.htile_clear_mask = 0;

        if (cache_image.info.num_samples == 1 && new_info.num_samples == 1) {
            // Perform depth<->color copy using the intermediate copy buffer.
            if (instance.IsMaintenance8Supported()) {
                new_image.CopyImage(cache_image);
            } else {
                const auto& copy_buffer = buffer_cache.GetUtilityBuffer(MemoryUsage::DeviceLocal);
                new_image.CopyImageWithBuffer(cache_image, copy_buffer.Handle(), 0);
            }
        } else if (cache_image.info.num_samples == 1 && new_info.props.is_depth &&
                   new_info.num_samples > 1) {
            // Perform a rendering pass to transfer the channels of source as samples in dest.
            cache_image.Transit(vk::ImageLayout::eShaderReadOnlyOptimal,
                                vk::AccessFlagBits2::eShaderRead, {});
            new_image.Transit(vk::ImageLayout::eDepthAttachmentOptimal,
                              vk::AccessFlagBits2::eDepthStencilAttachmentWrite, {});
            new_image.flags |= ImageFlagBits::GpuContentWritten;
            if (True(cache_image.flags & ImageFlagBits::GpuModified)) new_image.flags |= ImageFlagBits::GpuModified;
            blit_helper.ReinterpretColorAsMsDepth(
                new_info.size.width, new_info.size.height, new_info.num_samples,
                cache_image.info.pixel_format, new_info.pixel_format, cache_image.GetImage(),
                new_image.GetImage());
        } else {
            LOG_WARNING(Render_Vulkan, "Unimplemented depth overlap copy");
        }

        // Free the cache image.
        FreeImage(cache_image_id);
        return new_image_id;
    }

    // Will be handled by view
    return cache_image_id;
}

std::tuple<ImageId, int, int> TextureCache::ResolveOverlap(const ImageInfo& image_info,
                                                           BindingType binding,
                                                           ImageId cache_image_id,
                                                           ImageId merged_image_id) {
    auto& cache_image = slot_images[cache_image_id];
    const bool safe_to_delete =
        scheduler.CurrentTick() - cache_image.tick_accessed_last > NumFramesBeforeRemoval;

    // Equal address
    if (image_info.guest_address == cache_image.info.guest_address) {
        const u32 lhs_block_size = image_info.num_bits * image_info.num_samples;
        const u32 rhs_block_size = cache_image.info.num_bits * cache_image.info.num_samples;
        if (image_info.BlockDim() != cache_image.info.BlockDim() ||
            lhs_block_size != rhs_block_size) {
            // Very likely this kind of overlap is caused by allocation from a pool.
            if (safe_to_delete) {
                FreeImage(cache_image_id);
            }
            return {merged_image_id, -1, -1};
        }

        if (const auto depth_image_id = ResolveDepthOverlap(image_info, binding, cache_image_id)) {
            return {depth_image_id, -1, -1};
        }

        // Compressed view of uncompressed image with same block size.
        if (image_info.props.is_block && !cache_image.info.props.is_block) {
            return {ExpandImage(image_info, cache_image_id), -1, -1};
        }

        if (image_info.guest_size == cache_image.info.guest_size &&
            (image_info.type == AmdGpu::ImageType::Color3D ||
             cache_image.info.type == AmdGpu::ImageType::Color3D)) {
            return {ExpandImage(image_info, cache_image_id), -1, -1};
        }

        // Size and resources are less than or equal, use image view.
        if (image_info.pixel_format != cache_image.info.pixel_format ||
            image_info.guest_size <= cache_image.info.guest_size) {
            auto result_id = merged_image_id ? merged_image_id : cache_image_id;
            const auto& result_image = slot_images[result_id];
            const bool is_compatible =
                IsVulkanFormatCompatible(result_image.info.pixel_format, image_info.pixel_format);
            return {is_compatible ? result_id : ImageId{}, -1, -1};
        }

        // Size and resources are greater, expand the image.
        if (image_info.type == cache_image.info.type &&
            image_info.resources > cache_image.info.resources) {
            return {ExpandImage(image_info, cache_image_id), -1, -1};
        }

        // Size is greater but resources are not, because the tiling mode is different.
        // Likely the address is reused for a image with a different tiling mode.
        if (image_info.tile_mode != cache_image.info.tile_mode) {
            if (safe_to_delete) {
                FreeImage(cache_image_id);
            }
            return {merged_image_id, -1, -1};
        }

        // Enhanced debug logging for unreachable case
        // Calculate expected size based on format and dimensions
        u64 expected_size =
            (static_cast<u64>(image_info.size.width) * static_cast<u64>(image_info.size.height) *
             static_cast<u64>(image_info.size.depth) * static_cast<u64>(image_info.num_bits) / 8);
        LOG_ERROR(Render_Vulkan,
                  "Unresolvable image overlap with equal memory address:\n"
                  "=== OLD IMAGE (cached) ===\n"
                  "  Address:        {:#x}\n"
                  "  Size:           {:#x} bytes\n"
                  "  Format:         {}\n"
                  "  Type:           {}\n"
                  "  Width:          {}\n"
                  "  Height:         {}\n"
                  "  Depth:          {}\n"
                  "  Pitch:          {}\n"
                  "  Mip levels:     {}\n"
                  "  Array layers:   {}\n"
                  "  Samples:        {}\n"
                  "  Tile mode:      {:#x}\n"
                  "  Block size:     {} bits\n"
                  "  Is block-comp:  {}\n"
                  "  Guest size:     {:#x}\n"
                  "  Last accessed:  tick {}\n"
                  "  Safe to delete: {}\n"
                  "\n"
                  "=== NEW IMAGE (requested) ===\n"
                  "  Address:        {:#x}\n"
                  "  Size:           {:#x} bytes\n"
                  "  Format:         {}\n"
                  "  Type:           {}\n"
                  "  Width:          {}\n"
                  "  Height:         {}\n"
                  "  Depth:          {}\n"
                  "  Pitch:          {}\n"
                  "  Mip levels:     {}\n"
                  "  Array layers:   {}\n"
                  "  Samples:        {}\n"
                  "  Tile mode:      {:#x}\n"
                  "  Block size:     {} bits\n"
                  "  Is block-comp:  {}\n"
                  "  Guest size:     {:#x}\n"
                  "\n"
                  "=== COMPARISON ===\n"
                  "  Same format:           {}\n"
                  "  Same type:             {}\n"
                  "  Same tile mode:        {}\n"
                  "  Same block size:       {}\n"
                  "  Same BlockDim:         {}\n"
                  "  Same pitch:            {}\n"
                  "  Old resources <= new:  {} (old: {}, new: {})\n"
                  "  Old size <= new size:  {}\n"
                  "  Expected size (calc):  {} bytes\n"
                  "  Size ratio (new/expected): {:.2f}x\n"
                  "  Size ratio (new/old):  {:.2f}x\n"
                  "  Old vs expected diff:  {} bytes ({:+.2f}%)\n"
                  "  New vs expected diff:  {} bytes ({:+.2f}%)\n"
                  "  Merged image ID:       {}\n"
                  "  Binding type:          {}\n"
                  "  Current tick:          {}\n"
                  "  Age (ticks since last access): {}",

                  // Old image details
                  cache_image.info.guest_address, cache_image.info.guest_size,
                  vk::to_string(cache_image.info.pixel_format),
                  static_cast<int>(cache_image.info.type), cache_image.info.size.width,
                  cache_image.info.size.height, cache_image.info.size.depth, cache_image.info.pitch,
                  cache_image.info.resources.levels, cache_image.info.resources.layers,
                  cache_image.info.num_samples, static_cast<u32>(cache_image.info.tile_mode),
                  cache_image.info.num_bits, +cache_image.info.props.is_block,
                  cache_image.info.guest_size, cache_image.tick_accessed_last, safe_to_delete,

                  // New image details
                  image_info.guest_address, image_info.guest_size,
                  vk::to_string(image_info.pixel_format), static_cast<int>(image_info.type),
                  image_info.size.width, image_info.size.height, image_info.size.depth,
                  image_info.pitch, image_info.resources.levels, image_info.resources.layers,
                  image_info.num_samples, static_cast<u32>(image_info.tile_mode),
                  image_info.num_bits, image_info.props.is_block, image_info.guest_size,

                  // Comparison
                  (image_info.pixel_format == cache_image.info.pixel_format),
                  (image_info.type == cache_image.info.type),
                  (image_info.tile_mode == cache_image.info.tile_mode),
                  (image_info.num_bits == cache_image.info.num_bits),
                  (image_info.BlockDim() == cache_image.info.BlockDim()),
                  (image_info.pitch == cache_image.info.pitch),
                  (cache_image.info.resources <= image_info.resources),
                  cache_image.info.resources.levels, image_info.resources.levels,
                  (cache_image.info.guest_size <= image_info.guest_size), expected_size,

                  // Size ratios
                  static_cast<double>(image_info.guest_size) / expected_size,
                  static_cast<double>(image_info.guest_size) / cache_image.info.guest_size,

                  // Difference between actual and expected sizes with percentages
                  static_cast<s64>(cache_image.info.guest_size) - static_cast<s64>(expected_size),
                  (static_cast<double>(cache_image.info.guest_size) / expected_size - 1.0) * 100.0,

                  static_cast<s64>(image_info.guest_size) - static_cast<s64>(expected_size),
                  (static_cast<double>(image_info.guest_size) / expected_size - 1.0) * 100.0,

                  merged_image_id.index, static_cast<int>(binding), scheduler.CurrentTick(),
                  scheduler.CurrentTick() - cache_image.tick_accessed_last);

        UNREACHABLE_MSG("Encountered unresolvable image overlap with equal memory address.");
    }

    // Right overlap, the image requested is a possible subresource of the image from cache.
    if (image_info.guest_address > cache_image.info.guest_address) {
        if (auto mip = image_info.MipOf(cache_image.info); mip >= 0) {
            if (auto slice = image_info.SliceOf(cache_image.info, mip); slice >= 0) {
                return {cache_image_id, mip, slice};
            }
        }

        // Image isn't a subresource but a chance overlap.
        if (safe_to_delete) {
            FreeImage(cache_image_id);
        }

        return {{}, -1, -1};
    } else {
        // Left overlap, the image from cache is a possible subresource of the image requested
        if (auto mip = cache_image.info.MipOf(image_info); mip >= 0) {
            if (auto slice = cache_image.info.SliceOf(image_info, mip); slice >= 0) {
                // We have a larger image created and a separate one, representing a subres of it
                // bound as render target. In this case we need to rebind render target.
                if (cache_image.binding.is_target) {
                    cache_image.binding.needs_rebind = 1u;
                    if (merged_image_id) {
                        GetImage(merged_image_id).binding.is_target = 1u;
                    }

                    FreeImage(cache_image_id);
                    return {merged_image_id, -1, -1};
                }

                // We need to have a larger, already allocated image to copy this one into
                if (merged_image_id) {
                    auto& merged_image = slot_images[merged_image_id];
                    merged_image.CopyMip(cache_image, mip, slice);
                    FreeImage(cache_image_id);
                }
            }
        }
    }

    return {merged_image_id, -1, -1};
}

ImageId TextureCache::ExpandImage(const ImageInfo& info, ImageId image_id) {
    ImageId new_image_id{};
    {
        T3985::CauseScope cause_create{T3985::Causes::Instance().img_create};
        new_image_id =
            slot_images.insert(instance, scheduler, blit_helper, slot_image_views, info);
        RegisterImage(new_image_id);
    }

    auto& src_image = slot_images[image_id];
    auto& new_image = slot_images[new_image_id];

    RefreshImage(new_image, false);
    new_image.CopyImage(src_image);

    if (src_image.binding.is_bound || src_image.binding.is_target) {
        src_image.binding.needs_rebind = 1u;
    }

    FreeImage(image_id);

    TrackImage(new_image_id);
    new_image.flags &= ~ImageFlagBits::Dirty;
    return new_image_id;
}

ImageId TextureCache::FindImage(ImageDesc& desc, bool exact_fmt) {
    T8_CP_PROF_SCOPE(TextureCache_FindImage);
    const auto& info = desc.info;
    ASSERT(info.guest_address != 0);

#if T8_TEXCACHE_OPT
    std::unique_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    ImageIdList image_ids;
    CP_UPSTREAM_REGION(RegionFind, false, info.guest_address, info.guest_size,
                       [&](ImageId image_id, Image& image) { image_ids.push_back(image_id); });

    ImageId image_id{};

    // Check for a perfect match first
    for (const auto& cache_id : image_ids) {
        auto& cache_image = slot_images[cache_id];
        if (cache_image.info.guest_address != info.guest_address) {
            continue;
        }
        if (cache_image.info.guest_size != info.guest_size) {
            continue;
        }
        if (cache_image.info.size != info.size) {
            continue;
        }
        if (!IsVulkanFormatCompatible(cache_image.info.pixel_format, info.pixel_format) ||
            (cache_image.info.type != info.type && info.size != Extent3D{1, 1, 1})) {
            continue;
        }
        if (exact_fmt && info.pixel_format != cache_image.info.pixel_format) {
            continue;
        }
        image_id = cache_id;
    }

    // Try to resolve overlaps (if any)
    int view_mip{-1};
    int view_slice{-1};
    if (!image_id) {
        for (const auto& cache_id : image_ids) {
            view_mip = -1;
            view_slice = -1;

            const auto& merged_info = image_id ? slot_images[image_id].info : info;
            auto [overlap_image_id, overlap_view_mip, overlap_view_slice] =
                ResolveOverlap(merged_info, desc.type, cache_id, image_id);
            if (overlap_image_id) {
                image_id = overlap_image_id;
                view_mip = overlap_view_mip;
                view_slice = overlap_view_slice;
            }
        }
    }

    if (image_id) {
        Image& image_resolved = slot_images[image_id];
        if (exact_fmt && info.pixel_format != image_resolved.info.pixel_format) {
            // Cannot reuse this image as we need the exact requested format.
            image_id = {};
        } else if (image_resolved.info.resources < info.resources) {
            // The image was clearly picked up wrong.
            FreeImage(image_id);
            image_id = {};
            LOG_WARNING(Render_Vulkan, "Image overlap resolve failed");
        }
    }
    // Create and register a new image
    if (!image_id) {
        T3985::CauseScope cause_create{T3985::Causes::Instance().img_create};
        image_id = slot_images.insert(instance, scheduler, blit_helper, slot_image_views, info);
        RegisterImage(image_id);
    }

    Image& image = slot_images[image_id];
    image.tick_accessed_last = scheduler.CurrentTick();
    TouchImage(image);

    // If the image requested is a subresource of the image from cache record its location.
    if (view_mip > 0) {
        desc.view_info.range.base.level = view_mip;
    }
    if (view_slice > 0) {
        desc.view_info.range.base.layer = view_slice;
    }

    return image_id;
}

ImageId TextureCache::FindImageFromRange(VAddr address, size_t size, bool ensure_valid) {
    ImageIdList image_ids;
    const auto collect = [&](ImageId image_id, Image& image) {
        if (ensure_valid && !image.SafeToDownload()) {
            return;
        }
        image_ids.push_back(image_id);
    };
    if (T8::Diag::Get(T8_DIAG_COMPUTE) == T8_COMPUTE_BASE_ADDR) {
        CP_UPSTREAM_REGION(RegionRange, true, address, size, collect);
    } else {
        CP_UPSTREAM_REGION(RegionRange, false, address, size, collect);
    }
    if (image_ids.size() == 1) {
        // Sometimes image size might not exactly match with requested buffer size
        // If we only found 1 candidate image use it without too many questions.
        return image_ids.back();
    }
    if (!image_ids.empty()) {
        for (s32 i = 0; i < image_ids.size(); ++i) {
            Image& image = slot_images[image_ids[i]];
            if (image.info.guest_size == size) {
                return image_ids[i];
            }
        }
        LOG_WARNING(Render_Vulkan,
                    "Failed to find exact image match for copy addr={:#x}, size={:#x}", address,
                    size);
    }
    return {};
}

ImageView& TextureCache::FindTexture(ImageId image_id, const ImageDesc& desc) {
    T8_CP_PROF_SCOPE(TextureCache_FindTexture);
    Image& image = slot_images[image_id];
    if (desc.type == BindingType::Storage) {
        image.flags |= ImageFlagBits::GpuModified;
        if (readback_linear_images && (!image.info.props.is_tiled || image.info.size.width <= 8) &&
            image.info.guest_address != 0) {
            std::unique_lock lk{download_images_mutex};
            download_images.emplace(image_id);
        }
    }
    UpdateImage(image_id);
    return image.FindView(desc.view_info);
}

ImageView& TextureCache::FindRenderTarget(ImageId image_id, const ImageDesc& desc) {
    T8_CP_PROF_SCOPE(TextureCache_FindRenderTarget);
    Image& image = slot_images[image_id];
    image.flags |= ImageFlagBits::GpuModified;
    if (readback_linear_images && (!image.info.props.is_tiled || image.info.size.width <= 8)) {
        std::unique_lock lk{download_images_mutex};
        download_images.emplace(image_id);
    }
    image.usage.render_target = 1u;
    UpdateImage(image_id);

    // Register meta data for this color buffer
    if (desc.info.meta_info.cmask_addr) {
        surface_metas.emplace(desc.info.meta_info.cmask_addr,
                              MetaDataInfo{.type = MetaType::CMask});
        image.info.meta_info.cmask_addr = desc.info.meta_info.cmask_addr;
    }

    if (desc.info.meta_info.fmask_addr) {
        surface_metas.emplace(desc.info.meta_info.fmask_addr,
                              MetaDataInfo{.type = MetaType::FMask});
        image.info.meta_info.fmask_addr = desc.info.meta_info.fmask_addr;
    }

    return image.FindView(desc.view_info, false);
}

ImageView& TextureCache::FindDepthTarget(ImageId image_id, const ImageDesc& desc) {
    T8_CP_PROF_SCOPE(TextureCache_FindDepthTarget);
    Image& image = slot_images[image_id];
    image.flags |= ImageFlagBits::GpuModified;
    image.usage.depth_target = 1u;
    UpdateImage(image_id);

    // Register meta data for this depth buffer
    if (desc.info.meta_info.htile_addr) {
        surface_metas.emplace(desc.info.meta_info.htile_addr,
                              MetaDataInfo{.type = MetaType::HTile,
                                           .clear_mask = image.info.meta_info.htile_clear_mask});
        image.info.meta_info.htile_addr = desc.info.meta_info.htile_addr;
    }

    // If there is a stencil attachment, link depth and stencil.
    if (desc.info.stencil_addr != 0) {
        ImageId stencil_id{};
#if T8_TEXCACHE_OPT
        std::unique_lock pt_lock{page_table_mutex};
#endif
        ForEachImageInRegion(desc.info.stencil_addr, desc.info.stencil_size,
                             [&](ImageId image_id, Image& image) {
                                 if (image.info.guest_address == desc.info.stencil_addr) {
                                     stencil_id = image_id;
                                 }
                             });
        if (!stencil_id) {
            T3985::CauseScope cause_create{T3985::Causes::Instance().img_create};
            ImageInfo info{};
            info.guest_address = desc.info.stencil_addr;
            info.guest_size = desc.info.stencil_size;
            info.size = desc.info.size;
            stencil_id =
                slot_images.insert(instance, scheduler, blit_helper, slot_image_views, info);
            RegisterImage(stencil_id);
        }
#if T8_TEXCACHE_OPT
        pt_lock.unlock();
#endif
        Image& stencil_image = slot_images[stencil_id];
        TouchImage(stencil_image);
        stencil_image.AssociateDepth(image_id, image.image_uid);
        RefreshImage(stencil_image);
    }

    return image.FindView(desc.view_info, false);
}

bool TextureCache::HasGpuModifiedImageInRegion(VAddr addr, size_t size) {
#if T8_TEXCACHE_OPT
    std::shared_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    bool found = false;
    ForEachImageInRegion(addr, size, [&](ImageId, Image& img) {
#if T8_TEXCACHE_OPT
        std::scoped_lock img_lock{img.mutex};
#endif
        if (True(img.flags & ImageFlagBits::GpuModified) &&
            True(img.flags & ImageFlagBits::GpuContentWritten) && img.Overlaps(addr, size)) {
            found = true;
            return true;
        }
        return false;
    });
    return found;
}

bool TextureCache::IsDirtyScanCurrent(const Image& image) const {
    if (!dirty_scanner || image.info.guest_size == 0) {
        return true;
    }
    const u32 flags = std::atomic_ref<u32>(
                          const_cast<u32&>(reinterpret_cast<const u32&>(image.flags)))
                          .load(std::memory_order_acquire);
    constexpr u32 GpuOwned = static_cast<u32>(ImageFlagBits::GpuModified) |
                             static_cast<u32>(ImageFlagBits::GpuContentWritten);
    if ((flags & GpuOwned) == GpuOwned) {
        return true;
    }
    return dirty_scanner->IsImageScanCurrent(image.last_scan_frame, image.last_scan_write_epoch);
}

void TextureCache::ScanImageIfNeeded(Image& image) {
    if (!dirty_scanner || image.depth_id || image.info.guest_size == 0) {
        return;
    }
    const u32 flags = std::atomic_ref<u32>(
                          const_cast<u32&>(reinterpret_cast<const u32&>(image.flags)))
                          .load(std::memory_order_acquire);
    constexpr u32 GpuOwned = static_cast<u32>(ImageFlagBits::GpuModified) |
                             static_cast<u32>(ImageFlagBits::GpuContentWritten);
    constexpr u32 GpuDirty = static_cast<u32>(ImageFlagBits::GpuDirty);
    if ((flags & GpuOwned) == GpuOwned || (flags & GpuDirty) != 0) {
        return;
    }
    dirty_scanner->ScanImage(image.info.guest_address, image.info.guest_size,
                             image.last_scan_frame, image.last_scan_write_epoch);
}

void TextureCache::RefreshImage(Image& image, bool allow_scan) {
    T8_CP_PROF_SCOPE(TextureCache_RefreshImage);
    // Stencil is tracked by a proxy image because guest depth and stencil have
    // separate allocations. Buffer writes must refresh only its associated aspect.
    if (image.depth_id) {
        if (False(image.flags & ImageFlagBits::GpuDirty)) {
            return;
        }
        Image& depth = slot_images[image.depth_id];
        if (depth.image_uid != image.depth_uid || depth.info.num_samples != 1) {
            return;
        }
        T3985::CauseScope cause_refresh{T3985::Causes::Instance().img_refresh};
        if (image.pending_uniform_stencil.has_value()) {
            T3157::Scope scope(T3157::Textures);
            T8::Profile::CpScope stencil_time{T8::Profile::cp_stencil_ns};
            scheduler.EndRendering();
            T487::BeginCategory(scheduler, T487::Category::Stencil);
            depth.Transit(vk::ImageLayout::eTransferDstOptimal,
                          vk::AccessFlagBits2::eTransferWrite, {});
            const vk::ClearDepthStencilValue clear_value{
                .depth = 0.0f,
                .stencil = *image.pending_uniform_stencil,
            };
            const vk::ImageSubresourceRange clear_range{
                .aspectMask = vk::ImageAspectFlagBits::eStencil,
                .baseMipLevel = 0,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = depth.info.resources.layers,
            };
            Blackbox116::Command(scheduler.CommandBuffer()).clearDepthStencilImage(
                depth.GetImage(), vk::ImageLayout::eTransferDstOptimal, clear_value, clear_range);
            depth.Transit(vk::ImageLayout::eGeneral,
                          vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                          vk::AccessFlagBits2::eDepthStencilAttachmentWrite, {});
            T487::EndCategory(scheduler);
            ++T8::Profile::stencil_refreshes;
            ++T8::Profile::stencil_clear_fast;
            image.flags &= ~ImageFlagBits::Dirty;
            image.pending_uniform_stencil.reset();
            return;
        }
        T3157::Scope scope(T3157::Textures);
        T8::Profile::CpScope stencil_time{T8::Profile::cp_stencil_ns};
        scheduler.EndRendering();
        T487::BeginCategory(scheduler, T487::Category::StencilFlush);
        const auto [source, source_offset] =
            buffer_cache.ObtainBufferForImage(image.info.guest_address, image.info.guest_size,
                False(image.flags & (ImageFlagBits::CpuDirty | ImageFlagBits::MaybeCpuDirty)));
        if (auto barrier = source->GetBarrier(vk::AccessFlagBits2::eTransferRead,
                                              vk::PipelineStageFlagBits2::eTransfer)) {
            Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{
                .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &*barrier});
        }
        // ObtainBufferForImage performs host cache maintenance for CPU writes.
        ImageInfo stencil_info = depth.info;
        stencil_info.guest_address = image.info.guest_address;
        stencil_info.guest_size = image.info.guest_size;
        stencil_info.num_bits = 8;
        stencil_info.pixel_format = vk::Format::eR8Uint;
        stencil_info.mips_layout[0].size = image.info.guest_size;
        stencil_info.mips_layout[0].offset = 0;
        T487::EndCategory(scheduler);
        const auto [buffer, offset] =
            [&] { T3157::Scope scope(T3157::Detile); T8::Profile::CpScope detile_time{T8::Profile::cp_detile_ns};
            return tile_manager.DetileImage(source->Handle(), source_offset, stencil_info, true); }();
        T487::BeginCategory(scheduler, T487::Category::StencilCopy);
        const vk::BufferMemoryBarrier2 barrier{
            .srcStageMask = vk::PipelineStageFlagBits2::eAllCommands,
            .srcAccessMask = vk::AccessFlagBits2::eMemoryWrite,
            .dstStageMask = vk::PipelineStageFlagBits2::eTransfer,
            .dstAccessMask = vk::AccessFlagBits2::eTransferRead,
            .buffer = buffer, .offset = offset, .size = image.info.guest_size};
        Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{
            .bufferMemoryBarrierCount = 1, .pBufferMemoryBarriers = &barrier});
        depth.Transit(vk::ImageLayout::eTransferDstOptimal,
                      vk::AccessFlagBits2::eTransferWrite, {});
        const vk::BufferImageCopy copy{
            .bufferOffset = offset,
            .bufferRowLength = stencil_info.pitch,
            .bufferImageHeight = stencil_info.mips_layout[0].height,
            .imageSubresource{.aspectMask = vk::ImageAspectFlagBits::eStencil,
                              .mipLevel = 0, .baseArrayLayer = 0,
                              .layerCount = stencil_info.resources.layers},
            .imageExtent = {stencil_info.size.width, stencil_info.size.height, 1}};
        ++T8::Profile::stencil_refreshes;
        ++T8::Profile::stencil_copy_fallback;
        T8::Profile::img_upload_bytes += image.info.guest_size;
        Blackbox116::Command(scheduler.CommandBuffer()).copyBufferToImage(buffer, depth.GetImage(),
            vk::ImageLayout::eTransferDstOptimal, copy);
        depth.Transit(vk::ImageLayout::eGeneral,
                      vk::AccessFlagBits2::eDepthStencilAttachmentRead |
                      vk::AccessFlagBits2::eDepthStencilAttachmentWrite, {});
        T487::EndCategory(scheduler);
        image.flags &= ~ImageFlagBits::Dirty;
        return;
    }

#ifdef T8_DIRTY_SCANNER_TEST
    if (t8_test_fresh_image_addr && t8_test_fresh_image_addr == image.info.guest_address) {
        ASSERT(True(image.flags & ImageFlagBits::GpuModified));
        ASSERT(False(image.flags & ImageFlagBits::GpuContentWritten));
        ASSERT(!HasGpuModifiedImageInRegion(image.info.guest_address, image.info.guest_size));
        ++t8_test_fresh_image_checks;
        t8_test_fresh_image_addr = 0;
    }
#endif
    // GpuModified is set at binding time, before the initial upload. Only actual
    // GPU content establishes ownership; GpuDirty then selects a newer GPU buffer
    // alias (including the stencil proxy handled above), never stale guest RAM.
    const bool gpu_owned = True(image.flags & ImageFlagBits::GpuModified) &&
                           True(image.flags & ImageFlagBits::GpuContentWritten);
    if (gpu_owned && False(image.flags & ImageFlagBits::GpuDirty) &&
        False(image.flags & ImageFlagBits::CpuDirty) &&
        False(image.flags & ImageFlagBits::MaybeCpuDirty)) {
        return;
    }
    if (allow_scan && dirty_scanner && !gpu_owned &&
        False(image.flags & ImageFlagBits::GpuDirty) && image.info.guest_size > 0) {
        dirty_scanner->ScanImage(image.info.guest_address, image.info.guest_size,
                                 image.last_scan_frame, image.last_scan_write_epoch);
    }
    if (False(image.flags & ImageFlagBits::Dirty) || image.info.num_samples > 1) {
        return;
    }

    T3985::CauseScope cause_refresh{T3985::Causes::Instance().img_refresh};
    T3157::Scope scope(T3157::Textures);
    RENDERER_TRACE;
    TRACE_HINT(fmt::format("{:x}:{:x}", image.info.guest_address, image.info.guest_size));

    if (True(image.flags & ImageFlagBits::MaybeCpuDirty) &&
        False(image.flags & ImageFlagBits::CpuDirty)) {
        // The image size should be less than page size to be considered MaybeCpuDirty
        // So this calculation should be very uncommon and reasonably fast
        // For now we'll just check up to 64 first pixels
        const auto addr = std::bit_cast<u8*>(image.info.guest_address);
        const u32 w = std::min(image.info.size.width, u32(8));
        const u32 h = std::min(image.info.size.height, u32(8));

        const u32 s_w = image.info.props.is_block ? Common::DivCeil(w, 4u) : w;
        const u32 s_h = image.info.props.is_block ? Common::DivCeil(h, 4u) : h;
        const u32 size = s_w * s_h * (image.info.num_bits / 8);
        const u64 hash = CP_UPSTREAM_MEASURE(HashReduced, XXH3_64bits(addr, size));
        if (image.hash == hash) {
            image.flags &= ~ImageFlagBits::MaybeCpuDirty;
            return;
        }
        image.hash = hash;
    }

    const u32 num_layers = image.info.resources.layers;
    const u32 num_mips = image.info.resources.levels;
    const bool is_gpu_modified = True(image.flags & ImageFlagBits::GpuModified);
    const bool is_gpu_dirty = True(image.flags & ImageFlagBits::GpuDirty);

    uint64_t uploaded_bytes = 0;
    boost::container::small_vector<vk::BufferImageCopy, 14> image_copies;
    for (u32 m = 0; m < num_mips; m++) {
        const u32 width = std::max(image.info.size.width >> m, 1u);
        const u32 height = std::max(image.info.size.height >> m, 1u);
        const u32 depth =
            image.info.props.is_volume ? std::max(image.info.size.depth >> m, 1u) : 1u;
        const auto [mip_size, mip_pitch, mip_height, mip_offset] = image.info.mips_layout[m];

        // Protect GPU modified resources from accidental CPU reuploads.
        if (is_gpu_modified && !is_gpu_dirty) {
            const u8* addr = std::bit_cast<u8*>(image.info.guest_address);
            const u64 hash = CP_UPSTREAM_MEASURE(HashMip, XXH3_64bits(addr + mip_offset, mip_size));
            if (image.mip_hashes[m] == hash) {
                continue;
            }
            image.mip_hashes[m] = hash;
        }

        const u32 extent_width = mip_pitch ? std::min(mip_pitch, width) : width;
        const u32 extent_height = mip_height ? std::min(mip_height, height) : height;
        uploaded_bytes += mip_size;
        image_copies.push_back({
            .bufferOffset = mip_offset,
            .bufferRowLength = mip_pitch,
            .bufferImageHeight = mip_height,
            .imageSubresource{
                .aspectMask = image.aspect_mask & ~vk::ImageAspectFlagBits::eStencil,
                .mipLevel = m,
                .baseArrayLayer = 0,
                .layerCount = num_layers,
            },
            .imageOffset = {0, 0, 0},
            .imageExtent = {extent_width, extent_height, depth},
        });
    }

    if (image_copies.empty()) {
        image.flags &= ~ImageFlagBits::Dirty;
        return;
    }

    T8::Profile::CpScope upload_time{T8::Profile::cp_upload_ns};
    T400::Upload(image.info.guest_address);
    T8::Profile::img_upload_bytes += uploaded_bytes;
    // Exclude initial loads and GPU buffer aliases from CPU RT refreshes.
    if (gpu_owned && !is_gpu_dirty) ++T8::Profile::rt_reuploads;
    scheduler.EndRendering();
    T487::BeginCategory(scheduler, T487::Category::UploadDetile);

    if (o2o_replace_texture_in_place &&
        image.info.props.is_block && !image.info.props.is_volume &&
        image.info.resources.layers == 1 && !is_gpu_modified && !is_gpu_dirty &&
        image.info.size.width == image.info.size.height &&
        (image.info.size.width == 128u || image.info.size.width == 256u)) {
        o2o_replace_texture_in_place(
            T8::GuestCast<u8*>(image.info.guest_address + image.info.mips_layout[0].offset),
            image.info.size.width, image.info.size.height, image.info.mips_layout[0].size);
    }

    const auto [in_buffer, in_offset] =
        buffer_cache.ObtainBufferForImage(image.info.guest_address, image.info.guest_size);
    if (auto barrier = in_buffer->GetBarrier(vk::AccessFlagBits2::eTransferRead,
                                             vk::PipelineStageFlagBits2::eTransfer)) {
        Blackbox116::Command(scheduler.CommandBuffer()).pipelineBarrier2(vk::DependencyInfo{
            .dependencyFlags = vk::DependencyFlagBits::eByRegion,
            .bufferMemoryBarrierCount = 1,
            .pBufferMemoryBarriers = &barrier.value(),
        });
    }

#if ME1_HOST_IMPORT_BUFFERS
    if (in_buffer->Handle() == vk::Buffer{T351::imported.buffer}) {
        ASSERT_MSG(T351::QueueFlush(in_offset,image.info.guest_size),"host image flush failed");
    }
#endif
    const auto [buffer, offset] =
        [&] { T3157::Scope scope(T3157::Detile); T8::Profile::CpScope detile_time{T8::Profile::cp_detile_ns};
            return tile_manager.DetileImage(in_buffer->Handle(), in_offset, image.info); }();
    for (auto& copy : image_copies) {
        copy.bufferOffset += offset;
    }

    static unsigned me2_tc_up = 0;
    const unsigned me2_tc_id = ++me2_tc_up;
    if (me2_tc_id <= 8 && me2_rlog_line) {
        char mb[80];
        std::snprintf(mb, sizeof mb, "ME2_TC #%u before_upload sz=%u", me2_tc_id, image.info.guest_size);
        me2_rlog_line(mb);
    }
    {T3157::Scope scope(T3157::Upload);image.Upload(image_copies, buffer, offset);}
    if (me2_tc_id <= 8 && me2_rlog_line) {
        char mb[80];
        std::snprintf(mb, sizeof mb, "ME2_TC #%u after_upload", me2_tc_id);
        me2_rlog_line(mb);
    }
    T487::EndCategory(scheduler);
}

vk::Sampler TextureCache::GetSampler(const AmdGpu::Sampler& sampler,
                                     AmdGpu::BorderColorBuffer border_color_base) {
    const u64 hash = XXH3_64bits(&sampler, sizeof(sampler));

#if !T8_TEXCACHE_OPT
    std::scoped_lock lock{samplers_mutex};
#endif
    const auto [it, new_sampler] = samplers.try_emplace(hash, instance, sampler, border_color_base);
    if (new_sampler) {
        samplers.at(hash).lru_id = sampler_lru_cache.Insert(hash, gc_tick);
    } else {
        sampler_lru_cache.Touch(it->second.lru_id, gc_tick);
    }

    return it->second.Handle();
}

void TextureCache::RegisterImage(ImageId image_id) {
    ++T31::registered;
    BumpEpoch();
    Image& image = slot_images[image_id];
    ASSERT_MSG(False(image.flags & ImageFlagBits::Registered),
               "Trying to register an already registered image");
    image.flags |= ImageFlagBits::Registered;
    total_used_memory += Common::AlignUp(image.info.guest_size, 1024);
    T32::image_bytes += Common::AlignUp(image.info.guest_size,1024);
    image.lru_id = lru_cache.Insert(image_id, gc_tick);
    image.lru_touched_tick = gc_tick;
#if T8_TEXCACHE_OPT
    ForEachPage(image.info.guest_address, image.info.guest_size,
                [this, image_id, addr = image.info.guest_address, size = image.info.guest_size](u64 page) {
                    page_table[page].push_back(PageTableEntry{image_id, addr, size});
                });
#else
    ForEachPage(image.info.guest_address, image.info.guest_size,
                [this, image_id](u64 page) { page_table[page].push_back(image_id); });
#endif
}

void TextureCache::UnregisterImage(ImageId image_id) {
    --T31::registered;
    BumpEpoch();
    Image& image = slot_images[image_id];
    ASSERT_MSG(True(image.flags & ImageFlagBits::Registered),
               "Trying to unregister an already unregistered image");
    image.flags &= ~ImageFlagBits::Registered;
    lru_cache.Free(image.lru_id);
    total_used_memory -= Common::AlignUp(image.info.guest_size, 1024);
    T32::image_bytes -= Common::AlignUp(image.info.guest_size,1024);
    ForEachPage(image.info.guest_address, image.info.guest_size, [this, image_id](u64 page) {
        const auto page_it = page_table.find(page);
        if (page_it == nullptr) {
            UNREACHABLE_MSG("Unregistering unregistered page=0x{:x}", page << PageShift);
            return;
        }
        auto& image_ids = *page_it;
#if T8_TEXCACHE_OPT
        const auto vector_it = std::ranges::find(image_ids, image_id, &PageTableEntry::image_id);
#else
        const auto vector_it = std::ranges::find(image_ids, image_id);
#endif
        if (vector_it == image_ids.end()) {
            ASSERT_MSG(false, "Unregistering unregistered image in page=0x{:x}", page << PageShift);
            return;
        }
        image_ids.erase(vector_it);
    });
}

void TextureCache::TrackImage(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_begin = image.info.guest_address;
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (image_begin == image.track_addr && image_end == image.track_addr_end) {
        return;
    }

    if (!image.IsTracked()) {
        // Re-track the whole image
        image.track_addr = image_begin;
        image.track_addr_end = image_end;
        tracker.UpdatePageWatchers<1>(image_begin, image.info.guest_size);
    } else {
        if (image_begin < image.track_addr) {
            TrackImageHead(image_id);
        }
        if (image.track_addr_end < image_end) {
            TrackImageTail(image_id);
        }
    }
}

void TextureCache::TrackImageHead(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_begin = image.info.guest_address;
    if (image_begin == image.track_addr) {
        return;
    }
    ASSERT(image.track_addr != 0 && image_begin < image.track_addr);
    const auto size = image.track_addr - image_begin;
    image.track_addr = image_begin;
    tracker.UpdatePageWatchers<1>(image_begin, size);
}

void TextureCache::TrackImageTail(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (image_end == image.track_addr_end) {
        return;
    }
    ASSERT(image.track_addr_end != 0 && image.track_addr_end < image_end);
    const auto addr = image.track_addr_end;
    const auto size = image_end - image.track_addr_end;
    image.track_addr_end = image_end;
    tracker.UpdatePageWatchers<1>(addr, size);
}

void TextureCache::UntrackImage(ImageId image_id) {
    auto& image = slot_images[image_id];
    if (!image.IsTracked()) {
        return;
    }
    const auto addr = image.track_addr;
    const auto size = image.track_addr_end - image.track_addr;
    image.track_addr = 0;
    image.track_addr_end = 0;
    if (size != 0) {
        tracker.UpdatePageWatchers<false>(addr, size);
    }
}

void TextureCache::UntrackImageHead(ImageId image_id) {
    auto& image = slot_images[image_id];
    const auto image_begin = image.info.guest_address;
    if (!image.IsTracked() || image_begin < image.track_addr) {
        return;
    }
    const auto addr = tracker.GetNextPageAddr(image_begin);
    const auto size = addr - image_begin;
    image.track_addr = addr;
    if (image.track_addr == image.track_addr_end) {
        // This image spans only 2 pages and both are modified,
        // but the image itself was not directly affected.
        // Cehck its hash later.
        MarkAsMaybeDirty(image_id, image);
    }
    tracker.UpdatePageWatchers<false>(image_begin, size);
}

void TextureCache::UntrackImageTail(ImageId image_id) {
    auto& image = slot_images[image_id];
    const auto image_end = image.info.guest_address + image.info.guest_size;
    if (!image.IsTracked() || image.track_addr_end < image_end) {
        return;
    }
    ASSERT(image.track_addr_end != 0);
    const auto addr = tracker.GetPageAddr(image_end);
    const auto size = image_end - addr;
    image.track_addr_end = addr;
    if (image.track_addr == image.track_addr_end) {
        // This image spans only 2 pages and both are modified,
        // but the image itself was not directly affected.
        // Cehck its hash later.
        MarkAsMaybeDirty(image_id, image);
    }
    tracker.UpdatePageWatchers<false>(addr, size);
}

void TextureCache::GarbageCollectImages() {
    total_used_memory = T292::BlockBytes(instance.GetAllocator());
    if (total_used_memory < trigger_gc_memory) {
        return;
    }
#if T8_TEXCACHE_OPT
    std::unique_lock lock{page_table_mutex};
#else
    std::scoped_lock lock{mutex};
#endif
    bool pressured = false;
    bool aggresive = false;
    u64 ticks_to_destroy = 0;
    size_t num_deletions = 0;

    const auto configure = [&](bool allow_aggressive) {
        pressured = total_used_memory >= pressure_gc_memory;
        aggresive = allow_aggressive && total_used_memory >= critical_gc_memory;
        ticks_to_destroy = aggresive ? 160 : pressured ? 80 : 16;
        ticks_to_destroy = std::min(ticks_to_destroy, gc_tick);
        num_deletions = aggresive ? 40 : pressured ? 20 : 10;
    };
    const auto clean_up = [&](ImageId image_id) {
        if (num_deletions == 0) {
            return true;
        }
        ++T31::visited;
        auto& image = slot_images[image_id];
        const bool download = image.SafeToDownload();
        const bool tiled = image.info.IsTiled();
        if (tiled && download) {
            ++T31::skipped;
            // This is a workaround for now. We can't handle non-linear image downloads.
            return false;
        }
        if (download && !pressured) {
            ++T31::skipped;
            return false;
        }
        if (download) {
            DownloadImageMemory(image_id);
        }
        --num_deletions;
        ++T31::evicted;
        FreeImage(image_id);
        if (total_used_memory < critical_gc_memory) {
            if (aggresive) {
                num_deletions >>= 2;
                aggresive = false;
                return false;
            }
            if (pressured && total_used_memory < pressure_gc_memory) {
                num_deletions >>= 1;
                pressured = false;
            }
        }
        return false;
    };

    // Try to remove anything old enough and not high priority.
    configure(false);
    lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);

    if (total_used_memory >= critical_gc_memory) {
        // If we are still over the critical limit, run an aggressive GC
        configure(true);
        lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);
    }
}

void TextureCache::GarbageCollectSamplers() {
    total_used_samplers = samplers.size();
    if (total_used_samplers < trigger_gc_samplers) {
        return;
    }
#if !T8_TEXCACHE_OPT
    std::scoped_lock lock{samplers_mutex};
#endif
    bool pressured = false;
    bool aggresive = false;
    u64 ticks_to_destroy = 0;
    size_t num_deletions = 0;

    const auto configure = [&](bool allow_aggressive) {
        pressured = total_used_samplers >= pressure_gc_samplers;
        aggresive = allow_aggressive && total_used_samplers >= critical_gc_samplers;
        ticks_to_destroy = aggresive ? 160 : pressured ? 80 : 16;
        ticks_to_destroy = std::min(ticks_to_destroy, gc_tick);
        num_deletions = aggresive ? 40 : pressured ? 20 : 10;
    };
    const auto clean_up = [&](u64 hash) {
        if (num_deletions == 0) {
            return true;
        }
        --num_deletions;
        const size_t lru_id = samplers.at(hash).lru_id;
        samplers.erase(hash);
        sampler_lru_cache.Free(lru_id);
        BumpEpoch();
        BumpSamplerEpoch();
        return false;
    };

    // Try to remove anything old enough and not high priority.
    configure(false);
    sampler_lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);

    if (total_used_samplers >= critical_gc_samplers) {
        // If we are still over the critical limit, run an aggressive GC
        configure(true);
        sampler_lru_cache.ForEachItemBelow(gc_tick - ticks_to_destroy, clean_up);
    }
}

void TextureCache::RunGarbageCollector() {
    T8_CP_PROF_SCOPE(TextureCache_RunGarbageCollector);
    SCOPE_EXIT {
        ++gc_tick;
    };

    GarbageCollectImages();
    GarbageCollectSamplers();
}

void TextureCache::TouchImage(Image& image) {
    if (False(image.flags & ImageFlagBits::Registered)) {
        return;
    }
    lru_cache.Touch(image.lru_id, gc_tick);
    image.lru_touched_tick = gc_tick;
}

void TextureCache::DeleteImage(ImageId image_id) {
    BumpEpoch();
    Image& image = slot_images[image_id];
    Blackbox116::Life(2,3,Blackbox116::Id(image.GetImage()),0,image.info.guest_size,scheduler.CurrentTick(),scheduler.GetMasterSemaphore()->KnownGpuTick());
    ASSERT_MSG(!image.IsTracked(), "Image was not untracked");
    ASSERT_MSG(False(image.flags & ImageFlagBits::Registered), "Image was not unregistered");

    // Remove any registered meta areas.
    const auto& meta_info = image.info.meta_info;
    if (meta_info.cmask_addr) {
        surface_metas.erase(meta_info.cmask_addr);
    }
    if (meta_info.fmask_addr) {
        surface_metas.erase(meta_info.fmask_addr);
    }
    if (meta_info.htile_addr) {
        surface_metas.erase(meta_info.htile_addr);
    }

    {
        std::unique_lock lk{download_images_mutex};
        if (download_images.contains(image_id)) {
            download_images.erase(image_id);
        }
    }

    // Reclaim image and any image views it references.
    Candidate115::Retire(scheduler,[this, image_id] {
        Image& image = slot_images[image_id];
        for (auto& backing : image.backing_images) {
            for (const ImageViewId image_view_id : backing.image_view_ids) {
                slot_image_views.erase(image_view_id);
            }
        }
        slot_images.erase(image_id);
    });
}

} // namespace VideoCore

#endif
