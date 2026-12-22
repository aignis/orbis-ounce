// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "common/recursive_lock.h"
#include "common/shared_first_mutex.h"
#include "t8_dirty_scanner.h"
#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/page_manager.h"
#include "video_core/renderer_vulkan/vk_pipeline_cache.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/texture_cache.h"
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
#include "video_core/renderer_vulkan/vk_occlusion.h"
#endif
#ifdef ME1_ISMAPPED_FLAT
#include <array>
#include <atomic>
#endif
#ifdef T8_DRAW_PIPE
#include <array>
#include <memory>
#include "video_core/amdgpu/cb_db_extent.h"
#include "video_core/amdgpu/regs.h"
#include "vk_draw_pipe.h"
#endif

namespace AmdGpu {
struct Liverpool;
}

namespace Core {
class MemoryManager;
}

namespace Vulkan {
inline vk::AccessFlags2 SelectForceGeneralAccessMask(bool is_target) {
    return vk::AccessFlagBits2::eShaderRead | (is_target ? vk::AccessFlagBits2::eColorAttachmentWrite | vk::AccessFlagBits2::eColorAttachmentRead : vk::AccessFlagBits2::eShaderWrite);
}


class Scheduler;
class RenderState;
class GraphicsPipeline;

class Rasterizer {
public:
    explicit Rasterizer(const Instance& instance, Scheduler& scheduler,
                        AmdGpu::Liverpool* liverpool);
    ~Rasterizer();

    [[nodiscard]] Scheduler& GetScheduler() noexcept {
        return scheduler;
    }

    [[nodiscard]] VideoCore::BufferCache& GetBufferCache() noexcept {
        return buffer_cache;
    }

    [[nodiscard]] VideoCore::TextureCache& GetTextureCache() noexcept {
        return texture_cache;
    }

    [[nodiscard]] VideoCore::DirtyScanner& GetDirtyScanner() noexcept {
        return dirty_scanner;
    }

    [[nodiscard]] const VideoCore::DirtyScanner& GetDirtyScanner() const noexcept {
        return dirty_scanner;
    }

    void Draw(bool is_indexed, u32 index_offset = 0);
    void DrawIndirect(bool is_indexed, VAddr arg_address, u32 offset, u32 size, u32 max_count,
                      VAddr count_address);

    void DispatchDirect();
    void DispatchIndirect(VAddr address, u32 offset, u32 size);

    void ScopeMarkerBegin(const std::string_view& str, bool from_guest = false);
    void ScopeMarkerEnd(bool from_guest = false);
    void ScopedMarkerInsert(const std::string_view& str, bool from_guest = false);
    void ScopedMarkerInsertColor(const std::string_view& str, const u32 color,
                                 bool from_guest = false);

    void FillBuffer(VAddr address, u32 num_bytes, u32 value, bool is_gds);
    void CopyBuffer(VAddr dst, VAddr src, u32 num_bytes, bool dst_gds, bool src_gds);
    u32 ReadDataFromGds(u32 gsd_offset);
    bool InvalidateMemory(VAddr addr, u64 size);
    bool ReadMemory(VAddr addr, u64 size);
    void ProcessDownloadImages();
    bool IsMapped(VAddr addr, u64 size);
    void MapMemory(VAddr addr, u64 size);
    void UnmapMemory(VAddr addr, u64 size);

    void CpSync();
    u64 Flush();
    void Finish();
    void OnSubmit();
#if defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM
    bool OcclusionDump(VAddr address, u32 num_dbs = 8, u32 stride = 16);
    void OnFence();
    OcclusionCounter::Stats TakeOcclusionStats();
#endif

    PipelineCache& GetPipelineCache() {
        return pipeline_cache;
    }

#ifdef T8_DRAW_PIPE
    const AmdGpu::Regs& Regs() const noexcept;
    void DrainDrawPipe(u32 reason = DrawPipe::ReasonRasterizer);
#if defined(T8_DRAW_PIPE) &&                                                                       \
    (defined(T8_DRAW_PIPE_EOS) || defined(T8_DRAW_PIPE_COHERENCE) || defined(T8_OCCLUSION_QUERY) || \
     (defined(T8_OCCL_UPSTREAM) && T8_OCCL_UPSTREAM))
    u64 RunInOrder(void (*fn)(void*), const void* arg, u32 arg_bytes);
    void WaitForPipePacket(u64 pkt, u32 reason);
    [[nodiscard]] bool ReachedPipePacket(u64 pkt) const;
#endif
    [[nodiscard]] const DrawPipe* GetDrawPipe() const noexcept {
        return draw_pipe.get();
    }
#endif

    template <typename Func>
    void ForEachMappedRangeInRange(VAddr addr, u64 size, Func&& func) {
        // Preserve empty-query behavior: Boost ICL equal_range requires a nonempty interval.
        if (size == 0) {
            return;
        }
        const auto range = decltype(mapped_ranges)::interval_type::right_open(addr, addr + size);
        Common::RecursiveSharedLock lock{mapped_ranges_mutex};
        const auto [begin, end] = mapped_ranges.equal_range(range);
        for (auto it = begin; it != end; ++it) {
            func(*it & range);
        }
    }

private:
    void PrepareRenderState(const GraphicsPipeline* pipeline);
    RenderState BeginRendering(const GraphicsPipeline* pipeline);
    void Resolve();
    void DepthStencilCopy(bool is_depth, bool is_stencil);
    void EliminateFastClear();

    void UpdateDynamicState(const GraphicsPipeline* pipeline, bool is_indexed) const;
    void UpdateViewportScissorState() const;
    void UpdateDepthStencilState() const;
    void UpdatePrimitiveState(bool is_indexed) const;
    void UpdateRasterizationState() const;
    void UpdateColorBlendingState(const GraphicsPipeline* pipeline) const;

    bool FilterDraw();
    void FlushPeriodically();
#ifdef T8_DRAW_PIPE
    void RecordDraw(bool is_indexed, u32 index_offset, const GraphicsPipeline* pipeline);
    bool PostDraw(bool is_indexed, u32 index_offset, const GraphicsPipeline* pipeline);
    static void RunDrawPacket(void* user, const u8* payload, u32 bytes);
    void ExecDrawPacket(const u8* payload, u32 bytes);
    const AmdGpu::CbDbExtent& LastCbExtent(u32 cb) const noexcept;
    const AmdGpu::CbDbExtent& LastDbExtent() const noexcept;
    u64 RenderTargetGen() const noexcept;
#endif

    void BindBuffers(const Shader::Info& stage, Shader::Backend::Bindings& binding,
                     Shader::PushData& push_data);
    void BindTextures(const Shader::Info& stage, Shader::Backend::Bindings& binding);
    bool BindResources(const Pipeline* pipeline);

    void ResetBindings() {
        for (auto& image_id : bound_images) {
            auto& image = texture_cache.GetImage(image_id);
            if (True(image.flags & VideoCore::ImageFlagBits::GpuModified)) image.flags |= VideoCore::ImageFlagBits::GpuContentWritten;
            image.binding = {};
        }
        bound_images.clear();
    }

    bool IsComputeMetaClear(const Pipeline* pipeline);
    bool IsComputeImageCopy(const Pipeline* pipeline);
    bool IsComputeImageClear(const Pipeline* pipeline);

private:
    friend class VideoCore::BufferCache;

    const Instance& instance;
    Scheduler& scheduler;
    VideoCore::DirtyScanner dirty_scanner;
    VideoCore::PageManager page_manager;
    VideoCore::BufferCache buffer_cache;
    VideoCore::TextureCache texture_cache;
    AmdGpu::Liverpool* liverpool;
    Core::MemoryManager* memory;
    boost::icl::interval_set<VAddr> mapped_ranges;
    Common::SharedFirstMutex mapped_ranges_mutex;
#ifdef ME1_ISMAPPED_FLAT
    static constexpr size_t kMappedFlatCap = 16;
    struct MappedFlatRange {
        std::atomic<VAddr> begin{0};
        std::atomic<VAddr> end{0};
    };
    std::atomic<u64> mapped_gen{0};
    std::atomic<u32> mapped_flat_count{0};
    std::atomic<bool> mapped_flat_overflow{false};
    std::array<MappedFlatRange, kMappedFlatCap> mapped_flat{};
    mutable std::atomic<u64> ismapped_fast_hits{0};
    mutable std::atomic<u64> ismapped_slow_hits{0};
    void RebuildMappedFlatLocked();
#endif
    PipelineCache pipeline_cache;
    const u32 submit_draw_interval;
    u64 last_submit_tick{};
    u32 draws_since_submit{};

    using RenderTargetInfo = std::pair<VideoCore::ImageId, VideoCore::TextureCache::ImageDesc>;
    std::array<RenderTargetInfo, AmdGpu::NUM_COLOR_BUFFERS> cb_descs;
    std::pair<VideoCore::ImageId, VideoCore::TextureCache::ImageDesc> db_desc;
    boost::container::static_vector<vk::DescriptorImageInfo, Shader::NUM_IMAGES> image_infos;
    boost::container::static_vector<vk::DescriptorBufferInfo, Shader::NUM_BUFFERS> buffer_infos;
    boost::container::static_vector<VideoCore::ImageId, Shader::NUM_IMAGES> bound_images;

    u32 set_write_index{};
    Pipeline::DescriptorWrites set_writes;
    Pipeline::BufferBarriers buffer_barriers;
    Shader::PushData push_data;

    using BufferBindingInfo = std::tuple<VideoCore::BufferId, AmdGpu::Buffer, u64>;
    boost::container::static_vector<BufferBindingInfo, Shader::NUM_BUFFERS> buffer_bindings;
    struct ImageBindingInfo {
        VideoCore::ImageId image_id{};
        VideoCore::TextureCache::ImageDesc desc{};
        vk::ImageView vk_view{VK_NULL_HANDLE};
        VideoCore::SubresourceRange range{};
        std::array<u64, 4> tsharp_words{};
        AmdGpu::Image tsharp{};
        Shader::ImageResource image_desc{};
        bool is_storage{};
        bool has_desc{};
        bool view_info_mutated{};
    };
    boost::container::static_vector<ImageBindingInfo, Shader::NUM_IMAGES> image_bindings;

    struct TexL1Entry {
        u64 epoch{};
        std::array<u64, 4> tsharp_words{};
        VideoCore::ImageViewInfo view_info{};
        VideoCore::ImageId image_id{};
        vk::ImageView vk_image_view{VK_NULL_HANDLE};
    };
    static constexpr size_t TEX_L1_SETS = 128;
    static constexpr size_t TEX_L1_WAYS = 2;
    std::array<std::array<TexL1Entry, TEX_L1_WAYS>, TEX_L1_SETS> tex_l1_cache{};
    std::array<u8, TEX_L1_SETS> tex_l1_next_way{};

    struct SamplerL1Entry {
        u64 epoch{};
        std::array<u64, 2> ssharp_words{};
        VAddr ta_bc_addr{};
        vk::Sampler vk_sampler{VK_NULL_HANDLE};
    };
    static constexpr size_t SAMPLER_L1_SETS = 32;
    static constexpr size_t SAMPLER_L1_WAYS = 2;
    std::array<std::array<SamplerL1Entry, SAMPLER_L1_WAYS>, SAMPLER_L1_SETS> sampler_l1_cache{};
    std::array<u8, SAMPLER_L1_SETS> sampler_l1_next_way{};
    void InvalidateRenderStateCache() noexcept {
        rs_cache.valid = false;
    }

    struct RenderStateCache {
        bool valid{false};
        u64 rt_gen{};
        u64 tc_epoch{};
        u64 rp_gen{};
        u32 mrt_mask{};
        std::array<u8, AmdGpu::NUM_COLOR_BUFFERS> color_samples{};
        std::array<VideoCore::ImageId, AmdGpu::NUM_COLOR_BUFFERS> cb_ids{};
        VideoCore::ImageId db_id{};
        RenderState state{};
    } rs_cache;

    bool fault_process_pending{};
    bool attachment_feedback_loop{};
#ifdef T8_DRAW_PIPE
    AmdGpu::Regs pipe_regs{};
    std::array<AmdGpu::CbDbExtent, AmdGpu::NUM_COLOR_BUFFERS> pipe_last_cb_extent{};
    AmdGpu::CbDbExtent pipe_last_db_extent{};
    u64 pipe_rt_gen{1};
    std::unique_ptr<DrawPipe> draw_pipe{};
#endif
};

} // namespace Vulkan
