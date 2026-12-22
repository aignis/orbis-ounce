// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <mutex>
#if T8_TEXCACHE_OPT
#include <shared_mutex>
#endif
#include <thread>
#include <unordered_set>
#include <boost/container/small_vector.hpp>
#include <queue>
#include <tsl/robin_map.h>

#include "common/lru_cache.h"
#include "common/slot_vector.h"
#include "shader_recompiler/resource.h"
#include "video_core/multi_level_page_table.h"
#include "video_core/texture_cache/blit_helper.h"
#include "video_core/texture_cache/image.h"
#include "video_core/texture_cache/image_view.h"
#include "video_core/texture_cache/sampler.h"
#include "video_core/texture_cache/tile_manager.h"

namespace AmdGpu {
struct Liverpool;
}

namespace VideoCore {

class BufferCache;
class PageManager;
class DirtyScanner;

class TextureCache {
    // Default values for garbage collection
    static constexpr s64 DEFAULT_PRESSURE_GC_MEMORY = 1_GB + 512_MB;
    static constexpr s64 DEFAULT_CRITICAL_GC_MEMORY = 3_GB;
    static constexpr s64 TARGET_GC_THRESHOLD = 8_GB;

#if T8_TEXCACHE_OPT
    // Attribution: shadps4-emu/shadPS4 PR #5219 (author: raphaelthegreat, GPL-2.0-or-later)
    struct PageTableEntry {
        ImageId image_id;
        VAddr cpu_addr;
        size_t size;

        bool operator==(const PageTableEntry& other) const noexcept {
            return image_id == other.image_id;
        }
    };
    using ImageIds = boost::container::small_vector<PageTableEntry, 16>;
    using ImageIdList = boost::container::small_vector<ImageId, 16>;
#else
    using ImageIds = boost::container::small_vector<ImageId, 16>;
    using ImageIdList = ImageIds;
#endif

    struct Traits {
        using Entry = ImageIds;
        static constexpr size_t AddressSpaceBits = 40;
        static constexpr size_t FirstLevelBits = 10;
        static constexpr size_t PageBits = 20;
    };
    using PageTable = MultiLevelPageTable<Traits>;

public:
    enum class BindingType : u32 {
        Texture,
        Storage,
        RenderTarget,
        DepthTarget,
        VideoOut,
    };

    struct ImageDesc {
        ImageInfo info;
        ImageViewInfo view_info;
        BindingType type{BindingType::Texture};

        ImageDesc() = default;
        ImageDesc(const AmdGpu::Image& image, const Shader::ImageResource& desc)
            : info{image, desc}, view_info{image, desc},
              type{desc.is_written ? BindingType::Storage : BindingType::Texture} {}
        ImageDesc(const AmdGpu::ColorBuffer& buffer, AmdGpu::CbDbExtent hint)
            : info{buffer, hint}, view_info{buffer}, type{BindingType::RenderTarget} {}
        ImageDesc(const AmdGpu::DepthBuffer& buffer, AmdGpu::DepthView view,
                  AmdGpu::DepthControl ctl, VAddr htile_address, AmdGpu::CbDbExtent hint,
                  bool write_buffer = false)
            : info{buffer, view.NumSlices(), htile_address, hint, write_buffer},
              view_info{buffer, view, ctl}, type{BindingType::DepthTarget} {}
        ImageDesc(const Libraries::VideoOut::BufferAttributeGroup& group, VAddr cpu_address)
            : info{group, cpu_address}, type{BindingType::VideoOut} {}
    };

public:
    TextureCache(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler,
                 AmdGpu::Liverpool* liverpool, BufferCache& buffer_cache, PageManager& tracker);
    ~TextureCache();

    TileManager& GetTileManager() noexcept {
        return tile_manager;
    }

    /// Invalidates any image in the logical page range.
    void InvalidateMemory(VAddr addr, size_t size);

    /// Marks an image as dirty if it exists at the provided address.
    void InvalidateMemoryFromGPU(VAddr address, size_t max_size);

    /// Marks a stencil proxy image for fast uniform stencil clear when [addr, addr + size)
    /// covers a stencil proxy with a valid depth_id.
    void MarkUniformStencilFill(VAddr addr, u64 size, u8 value);

    /// Clears pending uniform stencil clear state on overlapping stencil proxies.
    void ClearPendingUniformStencil(VAddr addr, u64 size);

    /// Evicts any images that overlap the unmapped range.
    void UnmapMemory(VAddr cpu_addr, size_t size);

    void SetDirtyScanner(DirtyScanner* scanner) noexcept {
        dirty_scanner = scanner;
    }

    [[nodiscard]] bool HasGpuModifiedImageInRegion(VAddr addr, size_t size);
#ifdef T8_DIRTY_SCANNER_TEST
    ImageId TestExpandImage(const ImageInfo& info, ImageId id) { return ExpandImage(info, id); }
#endif

    /// Schedules a copy of pending images for download back to CPU memory.
    void ProcessDownloadImages();

    /// Retrieves the image handle of the image with the provided attributes.
    [[nodiscard]] ImageId FindImage(ImageDesc& desc, bool exact_fmt = false);

    /// Retrieves image whose address matches provided
    [[nodiscard]] ImageId FindImageFromRange(VAddr address, size_t size, bool ensure_valid = true);

    /// Retrieves an image view with the properties of the specified image id.
    [[nodiscard]] ImageView& FindTexture(ImageId image_id, const ImageDesc& desc);

    /// Retrieves the render target with specified properties
    [[nodiscard]] ImageView& FindRenderTarget(ImageId image_id, const ImageDesc& desc);

    /// Retrieves the depth target with specified properties
    [[nodiscard]] ImageView& FindDepthTarget(ImageId image_id, const ImageDesc& desc);

    /// Attribution: UpdateImageFastPath / IsUpToDate ported from
    /// cpypwn/bloodborne-ounce@5e5806cd (GPLv2) and shadPS4 (#849).
    /// Returns whether UpdateImage has nothing to do for this image (its fast path).
    [[nodiscard]] bool IsUpToDate(ImageId image_id) const {
        const Image& image = slot_images[image_id];
        const u32 flags = std::atomic_ref<u32>(
                              const_cast<u32&>(reinterpret_cast<const u32&>(image.flags)))
                              .load(std::memory_order_acquire);
        constexpr u32 Dirty = static_cast<u32>(ImageFlagBits::Dirty);
        constexpr u32 GpuDirty = static_cast<u32>(ImageFlagBits::GpuDirty);
        constexpr u32 Registered = static_cast<u32>(ImageFlagBits::Registered);
        return (flags & (Dirty | GpuDirty | Registered)) == Registered && !image.depth_id &&
               image.track_addr == image.info.guest_address &&
               image.track_addr_end == image.info.guest_address + image.info.guest_size &&
               image.lru_touched_tick == gc_tick && IsDirtyScanCurrent(image);
    }

    /// Updates image contents if it was modified by CPU.
    void UpdateImage(ImageId image_id) {
        // Ported from cpypwn/bloodborne-ounce@5e5806cd (GPLv2) and shadPS4 (#849):
        // a clean image already tracked, touched in this GC period, and current in
        // DirtyScanner needs nothing, avoiding the mutex shared with fault handlers.
        if (IsUpToDate(image_id)) {
            return;
        }
#if T8_TEXCACHE_OPT
        // Attribution: shadps4-emu/shadPS4 PR #5219 (author: raphaelthegreat, GPL-2.0-or-later)
        Image& image = slot_images[image_id];
        // Scan before acquiring image.mutex: DirtyScanner::ScanImage may re-enter
        // HasGpuModifiedImageInRegion / InvalidateMemory and lock image.mutex.
        ScanImageIfNeeded(image);
        std::scoped_lock lock{image.mutex};
        if (False(image.flags & ImageFlagBits::Registered)) {
            return;
        }
        TrackImage(image_id);
        TouchImage(image);
#ifdef T8_DIRTY_SCANNER_TEST
        RefreshImage(image, false);
#else
        if (image.depth_id ? True(image.flags & ImageFlagBits::GpuDirty)
                           : (True(image.flags & ImageFlagBits::Dirty) &&
                              image.info.num_samples <= 1)) {
            RefreshImage(image, false);
        }
#endif
#else
        std::scoped_lock lock{mutex};
        Image& image = slot_images[image_id];
        if (False(image.flags & ImageFlagBits::Registered)) {
            return;
        }
        TrackImage(image_id);
        TouchImage(image);
#ifdef T8_DIRTY_SCANNER_TEST
        RefreshImage(image);
#else
        const bool can_skip_refresh =
            IsDirtyScanCurrent(image) &&
            (image.depth_id ? False(image.flags & ImageFlagBits::GpuDirty)
                            : (False(image.flags & ImageFlagBits::Dirty) ||
                               image.info.num_samples > 1));
        if (!can_skip_refresh) {
            RefreshImage(image);
        }
#endif
#endif
    }

    /// Resolves overlap between existing cache image and pending merged image
    [[nodiscard]] std::tuple<ImageId, int, int> ResolveOverlap(const ImageInfo& info,
                                                               BindingType binding,
                                                               ImageId cache_img_id,
                                                               ImageId merged_image_id);

    /// Resolves depth overlap and either re-creates the image or returns existing one
    [[nodiscard]] ImageId ResolveDepthOverlap(const ImageInfo& requested_info, BindingType binding,
                                              ImageId cache_img_id);

    /// Creates a new image with provided image info and copies subresources from image_id
    [[nodiscard]] ImageId ExpandImage(const ImageInfo& info, ImageId image_id);

    /// Reuploads image contents.
    void RefreshImage(Image& image, bool allow_scan = true);

    /// Retrieves the sampler that matches the provided S# descriptor.
    [[nodiscard]] vk::Sampler GetSampler(const AmdGpu::Sampler& sampler,
                                         AmdGpu::BorderColorBuffer border_color_base);

    /// Returns whether the image slot is currently allocated and still registered (no LRU touch).
    [[nodiscard]] bool IsImageRegistered(ImageId image_id) const noexcept {
        if (!static_cast<bool>(image_id) || !slot_images.is_allocated(image_id)) {
            return false;
        }
        const Image& image = slot_images[image_id];
        const u32 flags = std::atomic_ref<u32>(
                              const_cast<u32&>(reinterpret_cast<const u32&>(image.flags)))
                              .load(std::memory_order_acquire);
        return (flags & static_cast<u32>(ImageFlagBits::Registered)) != 0u;
    }

    /// Returns whether the image slot is currently allocated without dereferencing erased slots.
    [[nodiscard]] bool IsImageAllocated(ImageId image_id) const noexcept {
        return static_cast<bool>(image_id) && slot_images.is_allocated(image_id);
    }

    /// Retrieves a live, registered image without touching the LRU cache, or nullptr if retired.
    [[nodiscard]] Image* TryGetRegisteredImageNoTouch(ImageId image_id) noexcept {
        if (!IsImageRegistered(image_id)) {
            return nullptr;
        }
        return &slot_images[image_id];
    }

    /// Retrieves the image with the specified id.
    [[nodiscard]] Image& GetImage(ImageId id) {
        auto& image = slot_images[id];
        TouchImage(image);
        return image;
    }

    /// Retrieves the image view with the specified id.
    [[nodiscard]] ImageView& GetImageView(ImageId id) {
        return slot_image_views[id];
    }

    /// Get the associated depth stencil image if it is still valid.
    ImageId GetAssociatedDepth(Image& image) {
        if (!image.depth_id) {
            return {};
        }
        if (slot_images.is_allocated(image.depth_id)) {
            auto& depth_image = slot_images[image.depth_id];
            if (depth_image.image_uid == image.depth_uid &&
                depth_image.flags & ImageFlagBits::Registered) {
                return image.depth_id;
            }
        }
        // The linked depth image is no longer valid, disassociate it.
        image.DisassociateDepth();
        return {};
    }

    enum class MetaType {
        CMask,
        FMask,
        HTile,
    };

    /// Returns meta type if the specified address is a metadata surface.
    std::optional<MetaType> IsMeta(VAddr address) const {
        auto it = surface_metas.find(address);
        if (it != surface_metas.end()) {
            return it->second.type;
        }
        return std::nullopt;
    }

    /// Returns true if a slice of the specified metadata surface has been cleared.
    bool IsMetaCleared(VAddr address, u32 slice) const {
        const auto& it = surface_metas.find(address);
        if (it != surface_metas.end()) {
            return it.value().clear_mask & (1u << slice);
        }
        return false;
    }

    [[nodiscard]] u64 GetEpoch() const noexcept {
        return epoch.load(std::memory_order_acquire);
    }

    void BumpEpoch() noexcept {
        epoch.fetch_add(1, std::memory_order_release);
    }

    [[nodiscard]] u64 GetSamplerEpoch() const noexcept {
        return sampler_epoch.load(std::memory_order_acquire);
    }

    void BumpSamplerEpoch() noexcept {
        sampler_epoch.fetch_add(1, std::memory_order_release);
    }

    /// Clears all slices of the specified metadata surface.
    bool ClearMeta(VAddr address) {
        auto it = surface_metas.find(address);
        if (it != surface_metas.end()) {
            it.value().clear_mask = u32(-1);
            BumpEpoch();
            return true;
        }
        return false;
    }

    /// Updates the state of a slice of the specified metadata surface.
    bool TouchMeta(VAddr address, u32 slice, bool is_clear) {
        auto it = surface_metas.find(address);
        if (it != surface_metas.end()) {
            const s32 prev = it.value().clear_mask;
            if (is_clear) {
                it.value().clear_mask |= 1u << slice;
            } else {
                it.value().clear_mask &= ~(1u << slice);
            }
            if (it.value().clear_mask != prev) {
                BumpEpoch();
            }
            return true;
        }
        return false;
    }

    /// Runs the garbage collector.
    void RunGarbageCollector();

    // MatchAddress implements shadPS4 #5240 for our page-indexed ID vectors.
    // Equal base addresses must occur in the first page; other queries need every page.
    template <bool MatchAddress = false, typename Func>
    void ForEachImageInRegion(VAddr cpu_addr, size_t size, Func&& func) {
        using FuncReturn = typename std::invoke_result<Func, ImageId, Image&>::type;
        static constexpr bool BOOL_BREAK = std::is_same_v<FuncReturn, bool>;
        // #5219: each registered image occurs once per covered page. Visit it only
        // in its first queried bucket, without shared per-image traversal state.
        const u64 first_page = cpu_addr >> Traits::PageBits;
        ForEachPage(cpu_addr, MatchAddress ? 1 : size, [this, first_page, cpu_addr, size, func](u64 page) {
            const auto it = page_table.find(page);
            if (it == nullptr) {
                if constexpr (BOOL_BREAK) {
                    return false;
                } else {
                    return;
                }
            }
#if T8_TEXCACHE_OPT
            for (const auto& entry : *it) {
                const ImageId image_id = entry.image_id;
                const u64 base_page = entry.cpu_addr >> Traits::PageBits;
                if (page != std::max(first_page, base_page)) {
                    continue;
                }
                if constexpr (MatchAddress) {
                    if (entry.cpu_addr != cpu_addr) {
                        continue;
                    }
                }
                if (!(entry.cpu_addr < cpu_addr + size && cpu_addr < entry.cpu_addr + entry.size)) {
                    continue;
                }
                Image& image = slot_images[image_id];
#else
            for (const ImageId image_id : *it) {
                Image& image = slot_images[image_id];
                const u64 base_page = image.info.guest_address >> Traits::PageBits;
                if (page != std::max(first_page, base_page)) {
                    continue;
                }
                if constexpr (MatchAddress) {
                    if (image.info.guest_address != cpu_addr) {
                        continue;
                    }
                }
                if (!image.Overlaps(cpu_addr, size)) {
                    continue;
                }
#endif
                if constexpr (BOOL_BREAK) {
                    if (func(image_id, image)) {
                        return true;
                    }
                } else {
                    func(image_id, image);
                }
            }
            if constexpr (BOOL_BREAK) {
                return false;
            }
        });
    }

private:
    /// Iterate over all page indices in a range
    template <typename Func>
    static void ForEachPage(PAddr addr, size_t size, Func&& func) {
        static constexpr bool RETURNS_BOOL = std::is_same_v<std::invoke_result_t<Func, u64>, bool>;
        const u64 page_end = (addr + size - 1) >> Traits::PageBits;
        for (u64 page = addr >> Traits::PageBits; page <= page_end; ++page) {
            if constexpr (RETURNS_BOOL) {
                if (func(page)) {
                    break;
                }
            } else {
                func(page);
            }
        }
    }

    /// Copies image memory back to CPU.
    void DownloadImageMemory(ImageId image_id, bool sync = false);

    /// Thread function for copying downloaded images out to CPU memory.
    void DownloadedImagesThread(const std::stop_token& token);

    /// Create an image from the given parameters
    [[nodiscard]] ImageId InsertImage(const ImageInfo& info, VAddr cpu_addr);

    /// Register image in the page table
    void RegisterImage(ImageId image);

    /// Unregister image from the page table
    void UnregisterImage(ImageId image);

    /// Track CPU reads and writes for image
    void TrackImage(ImageId image_id);
    void TrackImageHead(ImageId image_id);
    void TrackImageTail(ImageId image_id);

    /// Stop tracking CPU reads and writes for image
    void UntrackImage(ImageId image_id);
    void UntrackImageHead(ImageId image_id);
    void UntrackImageTail(ImageId image_id);

    void MarkAsMaybeDirty(ImageId image_id, Image& image);

    /// Removes the image and any views/surface metas that reference it.
    void DeleteImage(ImageId image_id);

    /// Returns whether dirty tracking has already verified this image for the current frame.
    [[nodiscard]] bool IsDirtyScanCurrent(const Image& image) const;

    /// Scans guest pages with DirtyScanner before locking image.mutex if eligible.
    void ScanImageIfNeeded(Image& image);

    /// Touch the image in the LRU cache.
    void TouchImage(Image& image);

    void FreeImage(ImageId image_id) {
        UntrackImage(image_id);
        UnregisterImage(image_id);
        DeleteImage(image_id);
    }

    void GarbageCollectImages();
    void GarbageCollectSamplers();

private:
    const Vulkan::Instance& instance;
    Vulkan::Scheduler& scheduler;
    AmdGpu::Liverpool* liverpool;
    BufferCache& buffer_cache;
    PageManager& tracker;
    BlitHelper blit_helper;
    TileManager tile_manager;
    Common::SlotVector<Image> slot_images;
    Common::SlotVector<ImageView> slot_image_views;
    tsl::robin_map<u64, Sampler> samplers;
    std::unordered_set<ImageId> download_images;
    u64 total_used_memory = 0;
    u64 trigger_gc_memory = 0;
    u64 pressure_gc_memory = 0;
    u64 critical_gc_memory = 0;
    u64 total_used_samplers = 0;
    u64 trigger_gc_samplers = 0;
    u64 pressure_gc_samplers = 0;
    u64 critical_gc_samplers = 0;
    u64 gc_tick = 0;
    Common::LeastRecentlyUsedCache<ImageId, u64> lru_cache;
    Common::LeastRecentlyUsedCache<u64, u64> sampler_lru_cache;
    bool readback_linear_images;
    PageTable page_table;
#if T8_TEXCACHE_OPT
    // Attribution: shadps4-emu/shadPS4 PR #5219 (author: raphaelthegreat, GPL-2.0-or-later)
    std::shared_mutex page_table_mutex;
#else
    std::recursive_mutex mutex;
    std::mutex samplers_mutex;
#endif
    std::mutex download_images_mutex;
    struct MetaDataInfo {
        MetaType type;
        s32 clear_mask = -1;
    };
    tsl::robin_map<VAddr, MetaDataInfo> surface_metas;
    DirtyScanner* dirty_scanner{};
    std::atomic<u64> epoch{1};
    std::atomic<u64> sampler_epoch{1};
};

} // namespace VideoCore
