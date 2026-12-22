// Generic PS4 -> Switch 2 Native Pass Vulkan Resource Resolver (L1)
//
// Attribution & License Notice (Decision #849):
// - Integrates with shadPS4 TextureCache / BufferCache / GraphicsPipeline /
//   Vulkan::Instance (GPL-2.0-or-later, shadPS4 Emulator Project).
// - Pairs with native_pass_core.{h,cpp} command-stream pattern adapted from
//   droogie/bbhost (GPL-3.0).

#include "native_pass_vk_resolver.h"

#if NATIVE_PASS_CORE_ENABLED
#include <cstring>

#include "video_core/buffer_cache/buffer_cache.h"
#include "video_core/renderer_vulkan/vk_graphics_pipeline.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/texture_cache/texture_cache.h"
#endif

namespace native_pass {

NativePassVkResolver::NativePassVkResolver(const Vulkan::Instance& instance,
                                           VideoCore::TextureCache& texture_cache,
                                           VideoCore::BufferCache& buffer_cache) noexcept
    : instance_(instance),
      texture_cache_(texture_cache),
      buffer_cache_(buffer_cache) {
    ResetPassBindings();
}

void NativePassVkResolver::ResetPassBindings() noexcept {
#if NATIVE_PASS_CORE_ENABLED
    for (auto& entry : color_attachments_) {
        entry.id = 0;
        entry.image_id = {};
        std::memset(&entry.attachment, 0, sizeof(entry.attachment));
        entry.valid = false;
    }
    depth_stencil_attachment_.id = 0;
    depth_stencil_attachment_.image_id = {};
    std::memset(&depth_stencil_attachment_.attachment, 0,
                sizeof(depth_stencil_attachment_.attachment));
    depth_stencil_attachment_.valid = false;
    for (auto& entry : buffers_) {
        entry.id = 0;
        entry.handle = vk::Buffer{};
        entry.offset = 0;
        entry.size = 0;
        entry.valid = false;
    }
    next_buffer_slot_ = 0;
#endif
}

void NativePassVkResolver::RegisterColorAttachment(
    std::uint64_t rt_id,
    VideoCore::ImageId image_id,
    const Vulkan::RenderAttachment& attachment) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)rt_id;
    (void)image_id;
    (void)attachment;
#else
    if (rt_id == 0 || !image_id || !attachment.image_view ||
        attachment.image_layout == vk::ImageLayout::eUndefined) {
        return;
    }
    for (auto& entry : color_attachments_) {
        if (entry.valid && entry.id == rt_id) {
            entry.image_id = image_id;
            entry.attachment = attachment;
            return;
        }
    }
    for (auto& entry : color_attachments_) {
        if (!entry.valid) {
            entry.id = rt_id;
            entry.image_id = image_id;
            entry.attachment = attachment;
            entry.valid = true;
            return;
        }
    }
#endif
}

void NativePassVkResolver::RegisterDepthStencilAttachment(
    std::uint64_t ds_id,
    VideoCore::ImageId image_id,
    const Vulkan::RenderAttachment& attachment) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)ds_id;
    (void)image_id;
    (void)attachment;
#else
    if (ds_id == 0 || !image_id || !attachment.image_view ||
        attachment.image_layout == vk::ImageLayout::eUndefined ||
        (!attachment.has_depth && !attachment.has_stencil)) {
        depth_stencil_attachment_.valid = false;
        return;
    }
    depth_stencil_attachment_.id = ds_id;
    depth_stencil_attachment_.image_id = image_id;
    depth_stencil_attachment_.attachment = attachment;
    depth_stencil_attachment_.valid = true;
#endif
}

void NativePassVkResolver::RegisterPipeline(
    std::uint64_t pipeline_id,
    const Vulkan::GraphicsPipeline* pipeline) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)pipeline_id;
    (void)pipeline;
#else
    if (pipeline_id == 0 || pipeline == nullptr) {
        return;
    }
    const vk::Pipeline handle = pipeline->Handle();
    if (!handle) {
        return;
    }
    for (auto& entry : pipelines_) {
        if (entry.valid && entry.id == pipeline_id) {
            entry.handle = handle;
            return;
        }
    }
    auto& slot = pipelines_[next_pipeline_slot_ % kPipelineCacheSlots];
    next_pipeline_slot_ = (next_pipeline_slot_ + 1u) % kPipelineCacheSlots;
    slot.id = pipeline_id;
    slot.handle = handle;
    slot.valid = true;
#endif
}

void NativePassVkResolver::RegisterBuffer(
    std::uint64_t buffer_id,
    vk::Buffer handle,
    vk::DeviceSize offset,
    vk::DeviceSize size) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)buffer_id;
    (void)handle;
    (void)offset;
    (void)size;
#else
    if (buffer_id == 0 || !handle) {
        return;
    }
    for (auto& entry : buffers_) {
        if (entry.valid && entry.id == buffer_id) {
            entry.handle = handle;
            entry.offset = offset;
            entry.size = size;
            return;
        }
    }
    auto& slot = buffers_[next_buffer_slot_ % kBufferCacheSlots];
    next_buffer_slot_ = (next_buffer_slot_ + 1u) % kBufferCacheSlots;
    slot.id = buffer_id;
    slot.handle = handle;
    slot.offset = offset;
    slot.size = size;
    slot.valid = true;
#endif
}

bool NativePassVkResolver::ResolveColorAttachment(
    std::uint64_t rt_id,
    std::uint32_t rt_index,
    bool clear_requested,
    Vulkan::RenderAttachment& out_attachment) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)rt_id;
    (void)rt_index;
    (void)clear_requested;
    (void)out_attachment;
    return false;
#else
    if (rt_id == 0 || rt_index >= kMaxColorTargets) {
        return false;
    }
    for (const auto& entry : color_attachments_) {
        if (!entry.valid || entry.id != rt_id) {
            continue;
        }
        if (!entry.image_id || !entry.attachment.image_view ||
            entry.attachment.image_layout == vk::ImageLayout::eUndefined) {
            return false;
        }
        const auto& image = texture_cache_.GetImage(entry.image_id);
        if (!image.backing) {
            return false;
        }
        out_attachment = entry.attachment;
        out_attachment.is_clear = clear_requested ? 1u : 0u;
        return true;
    }
    return false;
#endif
}

bool NativePassVkResolver::ResolveDepthStencilAttachment(
    std::uint64_t ds_id,
    bool depth_clear,
    bool stencil_clear,
    Vulkan::RenderAttachment& out_attachment) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)ds_id;
    (void)depth_clear;
    (void)stencil_clear;
    (void)out_attachment;
    return false;
#else
    if (ds_id == 0 || !depth_stencil_attachment_.valid ||
        depth_stencil_attachment_.id != ds_id) {
        return false;
    }
    if (!depth_stencil_attachment_.image_id ||
        !depth_stencil_attachment_.attachment.image_view ||
        depth_stencil_attachment_.attachment.image_layout == vk::ImageLayout::eUndefined ||
        (!depth_stencil_attachment_.attachment.has_depth &&
         !depth_stencil_attachment_.attachment.has_stencil)) {
        return false;
    }
    const auto& image = texture_cache_.GetImage(depth_stencil_attachment_.image_id);
    if (!image.backing) {
        return false;
    }
    out_attachment = depth_stencil_attachment_.attachment;
    out_attachment.depth_clear = depth_clear && out_attachment.has_depth;
    out_attachment.stencil_clear = stencil_clear && out_attachment.has_stencil;
    return true;
#endif
}

bool NativePassVkResolver::ResolvePipeline(const SetPipelineCmd& cmd,
                                           ResolvedPipeline& out_pipeline) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)cmd;
    (void)out_pipeline;
    return false;
#else
    if (cmd.pipeline_id == 0) {
        return false;
    }
    for (const auto& entry : pipelines_) {
        if (entry.valid && entry.id == cmd.pipeline_id) {
            if (!entry.handle) {
                return false;
            }
            out_pipeline.handle = entry.handle;
            out_pipeline.use_bind_vertex_buffers2 = instance_.IsVertexInputDynamicState();
            return true;
        }
    }
    return false;
#endif
}

bool NativePassVkResolver::ResolveVertexBuffer(const VertexBufferBinding& binding,
                                               ResolvedBuffer& out_buffer) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)binding;
    (void)out_buffer;
    return false;
#else
    if (binding.buffer_id == 0) {
        return false;
    }
    // Strictly read-only lookup from buffers already resolved in the PM4 path;
    // never calls BufferCache::FindBuffer (which mutates cache / asserts on 0).
    for (const auto& entry : buffers_) {
        if (!entry.valid || entry.id != binding.buffer_id) {
            continue;
        }
        if (!entry.handle) {
            return false;
        }
        const vk::DeviceSize extra_off = static_cast<vk::DeviceSize>(binding.offset);
        if (entry.size != VK_WHOLE_SIZE && entry.size != 0 && extra_off >= entry.size) {
            return false;
        }
        out_buffer.handle = entry.handle;
        out_buffer.offset = entry.offset + extra_off;
        out_buffer.size = (entry.size == VK_WHOLE_SIZE || entry.size == 0)
                              ? VK_WHOLE_SIZE
                              : (entry.size - extra_off);
        out_buffer.stride = static_cast<vk::DeviceSize>(binding.stride);
        return true;
    }
    return false;
#endif
}

bool NativePassVkResolver::ResolveIndexBuffer(const IndexBufferBinding& binding,
                                              ResolvedBuffer& out_buffer) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)binding;
    (void)out_buffer;
    return false;
#else
    if (binding.buffer_id == 0 ||
        (binding.type != IndexType::UInt16 && binding.type != IndexType::UInt32)) {
        return false;
    }
    // Strictly read-only lookup from buffers already resolved in the PM4 path;
    // never calls BufferCache::FindBuffer (which mutates cache / asserts on 0).
    for (const auto& entry : buffers_) {
        if (!entry.valid || entry.id != binding.buffer_id) {
            continue;
        }
        if (!entry.handle) {
            return false;
        }
        const vk::DeviceSize extra_off = static_cast<vk::DeviceSize>(binding.offset);
        if (entry.size != VK_WHOLE_SIZE && entry.size != 0 && extra_off >= entry.size) {
            return false;
        }
        out_buffer.handle = entry.handle;
        out_buffer.offset = entry.offset + extra_off;
        out_buffer.size = (entry.size == VK_WHOLE_SIZE || entry.size == 0)
                              ? VK_WHOLE_SIZE
                              : (entry.size - extra_off);
        out_buffer.stride = 0;
        return true;
    }
    return false;
#endif
}

}  // namespace native_pass
