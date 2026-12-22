// Generic PS4 -> Switch 2 Native Pass Vulkan Resource Resolver (L1)
//
// Implements native_pass::INativePassResourceResolver over shadPS4
// VideoCore::TextureCache, VideoCore::BufferCache, and Vulkan::GraphicsPipeline
// without UE3/ME1 dependencies and without mutating PM4 caches in shadow mode.
// Removable at compile time via -DNATIVE_PASS_CORE_ENABLED=0.
//
// Attribution & License Notice (Decision #849):
// - Integrates with shadPS4 TextureCache / BufferCache / GraphicsPipeline /
//   Vulkan::Instance (GPL-2.0-or-later, shadPS4 Emulator Project).
// - Pairs with native_pass_core.{h,cpp} command-stream pattern adapted from
//   droogie/bbhost (GPL-3.0).

#pragma once

#include <array>
#include <cstdint>

#include "native_pass_vk_backend.h"
#include "common/slot_vector.h"

#if NATIVE_PASS_CORE_ENABLED

namespace VideoCore {
class BufferCache;
class TextureCache;
using ImageId = Common::SlotId;
}  // namespace VideoCore

namespace Vulkan {
class GraphicsPipeline;
class Instance;
}  // namespace Vulkan

namespace native_pass {

class NativePassVkResolver final : public INativePassResourceResolver {
public:
    static constexpr std::uint32_t kPipelineCacheSlots = 64;
    static constexpr std::uint32_t kBufferCacheSlots = 32;

    NativePassVkResolver(const Vulkan::Instance& instance,
                         VideoCore::TextureCache& texture_cache,
                         VideoCore::BufferCache& buffer_cache) noexcept;
    ~NativePassVkResolver() override = default;

    NativePassVkResolver(const NativePassVkResolver&) = delete;
    NativePassVkResolver& operator=(const NativePassVkResolver&) = delete;

    // Resets per-pass attachment registrations (zero heap allocation).
    void ResetPassBindings() noexcept;

    // Registers active render target / depth-stencil / pipeline handles observed
    // during pass setup so Resolve* stays strictly read-only on caches.
    void RegisterColorAttachment(std::uint64_t rt_id,
                                 VideoCore::ImageId image_id,
                                 const Vulkan::RenderAttachment& attachment) noexcept;
    void RegisterDepthStencilAttachment(std::uint64_t ds_id,
                                        VideoCore::ImageId image_id,
                                        const Vulkan::RenderAttachment& attachment) noexcept;
    void RegisterPipeline(std::uint64_t pipeline_id,
                          const Vulkan::GraphicsPipeline* pipeline) noexcept;
    void RegisterBuffer(std::uint64_t buffer_id,
                        vk::Buffer handle,
                        vk::DeviceSize offset,
                        vk::DeviceSize size) noexcept;

    bool ResolveColorAttachment(std::uint64_t rt_id,
                                std::uint32_t rt_index,
                                bool clear_requested,
                                Vulkan::RenderAttachment& out_attachment) noexcept override;

    bool ResolveDepthStencilAttachment(std::uint64_t ds_id,
                                       bool depth_clear,
                                       bool stencil_clear,
                                       Vulkan::RenderAttachment& out_attachment) noexcept override;

    bool ResolvePipeline(const SetPipelineCmd& cmd,
                         ResolvedPipeline& out_pipeline) noexcept override;

    bool ResolveVertexBuffer(const VertexBufferBinding& binding,
                             ResolvedBuffer& out_buffer) noexcept override;

    bool ResolveIndexBuffer(const IndexBufferBinding& binding,
                            ResolvedBuffer& out_buffer) noexcept override;

private:
    struct RegisteredAttachment {
        std::uint64_t id = 0;
        VideoCore::ImageId image_id{};
        Vulkan::RenderAttachment attachment{};
        bool valid = false;
    };

    struct RegisteredPipeline {
        std::uint64_t id = 0;
        vk::Pipeline handle{};
        bool valid = false;
    };

    struct RegisteredBuffer {
        std::uint64_t id = 0;
        vk::Buffer handle{};
        vk::DeviceSize offset = 0;
        vk::DeviceSize size = 0;
        bool valid = false;
    };

    const Vulkan::Instance& instance_;
    VideoCore::TextureCache& texture_cache_;
    [[maybe_unused]] VideoCore::BufferCache& buffer_cache_;

    std::array<RegisteredAttachment, kMaxColorTargets> color_attachments_{};
    RegisteredAttachment depth_stencil_attachment_{};
    std::array<RegisteredPipeline, kPipelineCacheSlots> pipelines_{};
    std::uint32_t next_pipeline_slot_ = 0;
    std::array<RegisteredBuffer, kBufferCacheSlots> buffers_{};
    std::uint32_t next_buffer_slot_ = 0;
};

}  // namespace native_pass

#endif  // NATIVE_PASS_CORE_ENABLED
