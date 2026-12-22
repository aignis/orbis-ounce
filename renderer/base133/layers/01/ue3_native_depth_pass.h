// Self-contained Vulkan native depth pre-pass module for UE3 static meshes (L1 Fase C).
//
// Opt-in OFF by default (ME1_UE3_NATIVE_DEPTH_PASS=0); zero dependencies on
// renderer/ shared headers or Vulkan::Scheduler. Uses a single depth-only
// VkPipeline with an embedded SPIR-V vertex shader (in vec3 pos @ binding 0,
// stride 12, push constants mat4 view_proj [0..64) + mat4 local_to_world [64..128)).

#pragma once

#include <cstddef>
#include <cstdint>
#include <type_traits>

#include <vulkan/vulkan.h>

#ifndef ME1_UE3_NATIVE_DEPTH_PASS
#define ME1_UE3_NATIVE_DEPTH_PASS 0
#endif

namespace native_pass {

inline constexpr std::uint32_t kUe3DepthVertexStride = 12u;
inline constexpr std::uint32_t kUe3DepthPushViewProjOffset = 0u;
inline constexpr std::uint32_t kUe3DepthPushViewProjSize = 64u;
inline constexpr std::uint32_t kUe3DepthPushLocalToWorldOffset = 64u;
inline constexpr std::uint32_t kUe3DepthPushLocalToWorldSize = 64u;
inline constexpr std::uint32_t kUe3DepthPushTotalSize = 128u;

struct Ue3StaticDepthDraw {
    std::uint64_t ib_guest_addr = 0;
    std::uint64_t vb0_guest_addr = 0;
    std::uint32_t first_index = 0;
    std::uint32_t num_prims = 0;
    std::uint32_t min_vtx = 0;
    std::uint32_t max_vtx = 0;
    std::uint32_t vb0_size = 0;
    std::uint32_t vb0_stride = 0;
    float local_to_world[16] = {};
};

struct Ue3ResolvedBuffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceSize offset = 0;
    VkDeviceSize size = 0;
};

struct Ue3DepthBatchStats {
    std::uint32_t draws_issued = 0;
    std::uint32_t draws_skipped = 0;
    std::uint32_t ib_binds = 0;
    std::uint32_t vb_binds = 0;
};

// Lightweight non-owning callable wrapper (zero heap allocation) for resolving
// a guest GPU address into a VkBuffer + offset + size.
class ResolveBufferFn {
public:
    using PlainFn = bool (*)(std::uint64_t guest_addr, std::uint32_t min_bytes,
                             Ue3ResolvedBuffer& out_buf);

    union Ctx {
        void* obj;
        PlainFn fn;
        constexpr Ctx() noexcept : obj(nullptr) {}
        constexpr Ctx(void* p) noexcept : obj(p) {}
        constexpr Ctx(PlainFn f) noexcept : fn(f) {}
    };

    using Thunk = bool (*)(Ctx ctx, std::uint64_t guest_addr, std::uint32_t min_bytes,
                           Ue3ResolvedBuffer* out_buf);

    constexpr ResolveBufferFn() noexcept = default;
    constexpr ResolveBufferFn(std::nullptr_t) noexcept {}
    constexpr ResolveBufferFn(Thunk thunk, void* ctx) noexcept : thunk_(thunk), ctx_(ctx) {}

    constexpr ResolveBufferFn(PlainFn fn) noexcept
        : thunk_(fn ? &InvokePlain : nullptr), ctx_(fn) {}

    template <typename F,
              typename Decayed = std::decay_t<F>,
              typename = std::enable_if_t<
                  !std::is_same_v<Decayed, ResolveBufferFn> &&
                  !std::is_same_v<Decayed, PlainFn> &&
                  !std::is_same_v<Decayed, std::nullptr_t> &&
                  !std::is_function_v<std::remove_pointer_t<Decayed>> &&
                  std::is_invocable_r_v<bool, F&, std::uint64_t, std::uint32_t, Ue3ResolvedBuffer&>>>
    ResolveBufferFn(F&& fn) noexcept
        : thunk_(&InvokeCallable<std::remove_reference_t<F>>),
          ctx_(const_cast<void*>(static_cast<const void*>(&fn))) {}

    explicit constexpr operator bool() const noexcept { return thunk_ != nullptr; }

    bool operator()(std::uint64_t guest_addr, std::uint32_t min_bytes,
                    Ue3ResolvedBuffer& out_buf) const {
        return thunk_ ? thunk_(ctx_, guest_addr, min_bytes, &out_buf) : false;
    }

private:
    static bool InvokePlain(Ctx ctx, std::uint64_t guest_addr, std::uint32_t min_bytes,
                            Ue3ResolvedBuffer* out_buf) {
        return ctx.fn(guest_addr, min_bytes, *out_buf);
    }

    template <typename T>
    static bool InvokeCallable(Ctx ctx, std::uint64_t guest_addr, std::uint32_t min_bytes,
                               Ue3ResolvedBuffer* out_buf) {
        return (*static_cast<T*>(ctx.obj))(guest_addr, min_bytes, *out_buf);
    }

    Thunk thunk_ = nullptr;
    Ctx ctx_{};
};

// Minimal Vulkan C dispatch table used by Ue3NativeDepthPass.
struct Ue3DepthVkDispatch {
    PFN_vkCreateShaderModule create_shader_module = nullptr;
    PFN_vkDestroyShaderModule destroy_shader_module = nullptr;
    PFN_vkCreatePipelineLayout create_pipeline_layout = nullptr;
    PFN_vkDestroyPipelineLayout destroy_pipeline_layout = nullptr;
    PFN_vkCreateGraphicsPipelines create_graphics_pipelines = nullptr;
    PFN_vkDestroyPipeline destroy_pipeline = nullptr;
    PFN_vkCmdBindPipeline cmd_bind_pipeline = nullptr;
    PFN_vkCmdSetViewport cmd_set_viewport = nullptr;
    PFN_vkCmdSetScissor cmd_set_scissor = nullptr;
    PFN_vkCmdBindIndexBuffer cmd_bind_index_buffer = nullptr;
    PFN_vkCmdBindVertexBuffers cmd_bind_vertex_buffers = nullptr;
    PFN_vkCmdPushConstants cmd_push_constants = nullptr;
    PFN_vkCmdDrawIndexed cmd_draw_indexed = nullptr;
    PFN_vkCmdSetDepthBias cmd_set_depth_bias = nullptr;

    bool IsComplete() const noexcept {
        return create_shader_module && destroy_shader_module &&
               create_pipeline_layout && destroy_pipeline_layout &&
               create_graphics_pipelines && destroy_pipeline &&
               cmd_bind_pipeline && cmd_set_viewport && cmd_set_scissor &&
               cmd_bind_index_buffer && cmd_bind_vertex_buffers &&
               cmd_push_constants && cmd_draw_indexed;
    }
};

class Ue3NativeDepthPass {
public:
    Ue3NativeDepthPass() noexcept;
    explicit Ue3NativeDepthPass(const Ue3DepthVkDispatch& dispatch) noexcept;
    ~Ue3NativeDepthPass() noexcept;

    Ue3NativeDepthPass(const Ue3NativeDepthPass&) = delete;
    Ue3NativeDepthPass& operator=(const Ue3NativeDepthPass&) = delete;
    Ue3NativeDepthPass(Ue3NativeDepthPass&& other) noexcept;
    Ue3NativeDepthPass& operator=(Ue3NativeDepthPass&& other) noexcept;

    static Ue3DepthVkDispatch DefaultDispatch() noexcept;
    static Ue3DepthVkDispatch LoadDispatch(VkDevice device,
                                           PFN_vkGetDeviceProcAddr get_proc) noexcept;

    static const std::uint32_t* VertexShaderSpirv() noexcept;
    static std::size_t VertexShaderSpirvWordCount() noexcept;

    bool EnsurePipeline(VkDevice device,
                        VkFormat depth_format,
                        VkSampleCountFlagBits samples = VK_SAMPLE_COUNT_1_BIT,
                        VkCompareOp depth_compare_op = VK_COMPARE_OP_GREATER_OR_EQUAL,
                        VkCullModeFlags cull_mode = VK_CULL_MODE_NONE,
                        VkRenderPass render_pass = VK_NULL_HANDLE) noexcept;

    void Destroy() noexcept;

    Ue3DepthBatchStats RecordBatch(VkCommandBuffer cmdbuf,
                                   const Ue3StaticDepthDraw* draws,
                                   std::uint32_t count,
                                   const float view_proj[16],
                                   const VkViewport& vp,
                                   const VkRect2D& scissor,
                                   ResolveBufferFn resolve_buf,
                                   const float pre_view_translation[3] = nullptr) const noexcept;

    bool IsReady() const noexcept {
        return pipeline_ != VK_NULL_HANDLE && pipeline_layout_ != VK_NULL_HANDLE;
    }
    VkPipeline Pipeline() const noexcept { return pipeline_; }
    VkPipelineLayout PipelineLayout() const noexcept { return pipeline_layout_; }
    VkFormat DepthFormat() const noexcept { return depth_format_; }
    VkSampleCountFlagBits Samples() const noexcept { return samples_; }
    VkCompareOp DepthCompareOp() const noexcept { return depth_compare_op_; }
    VkCullModeFlags CullMode() const noexcept { return cull_mode_; }

private:
    Ue3DepthVkDispatch dispatch_{};
    VkDevice device_ = VK_NULL_HANDLE;
    VkPipelineLayout pipeline_layout_ = VK_NULL_HANDLE;
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    VkFormat depth_format_ = VK_FORMAT_UNDEFINED;
    VkSampleCountFlagBits samples_ = VK_SAMPLE_COUNT_1_BIT;
    VkCompareOp depth_compare_op_ = VK_COMPARE_OP_GREATER_OR_EQUAL;
    VkCullModeFlags cull_mode_ = VK_CULL_MODE_NONE;
    VkRenderPass render_pass_ = VK_NULL_HANDLE;
};

}  // namespace native_pass
