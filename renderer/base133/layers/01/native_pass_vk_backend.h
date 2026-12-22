// Generic PS4 -> Switch 2 Native Pass Vulkan Backend (L1)
//
// Implements native_pass::INativePassBackend on top of Vulkan::Scheduler
// (sole owner of current_cmdbuf, single-threaded, zero extra Vulkan threads,
// zero UE3/ME1 dependencies). Removable at compile time via
// -DNATIVE_PASS_CORE_ENABLED=0.
//
// Atomic Fallback Contract:
// OnBeginPass..OnDrawIndexed only validate commands, resolve handles via
// INativePassResourceResolver, and stage resolved descriptors in a reusable
// pass buffer. Zero Vulkan commands are emitted to Vulkan::Scheduler until
// OnEndPass succeeds. Any unresolved handle/pipeline or invalid state aborts
// the pass cleanly with zero Scheduler mutations so the caller falls back
// atomically to PM4.
//
// Attribution & License Notice (Decision #849):
// - Integrates with shadPS4 Vulkan::Scheduler / DynamicState / RenderState
//   (GPL-2.0-or-later, shadPS4 Emulator Project).
// - Pairs with native_pass_core.{h,cpp} command-stream pattern adapted from
//   droogie/bbhost (GPL-3.0).

#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "native_pass_core.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

#ifndef ME1_NATIVE_PASS_P1_ACTIVE
#define ME1_NATIVE_PASS_P1_ACTIVE 0
#endif

#ifndef ME1_NATIVE_PASS_P2_ACTIVE
#define ME1_NATIVE_PASS_P2_ACTIVE 0
#endif

namespace native_pass {

// Target Pass #1 specification (p247b-pass-map-l2 winner):
// VK_FORMAT_B10G11R11_UFLOAT_PACK32 (122) + VK_FORMAT_D32_SFLOAT_S8_UINT (130) @ 1920x1080.
inline constexpr std::uint32_t kPass1RtFormat = 122u;
inline constexpr std::uint32_t kPass1DsFormat = 130u;
inline constexpr std::uint32_t kPass1Width = 1920u;
inline constexpr std::uint32_t kPass1Height = 1080u;

#if ME1_NATIVE_PASS_P1_ACTIVE
struct Pass1TargetKey {
    std::uint32_t rt_format = 0;
    std::uint32_t ds_format = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::uint64_t rt0_id = 0;
    std::uint64_t ds_id = 0;
#if ME1_NATIVE_PASS_P2_ACTIVE
    std::uint32_t rt_count = 0;
#endif

    bool IsPass1Target() const noexcept {
        return rt_format == kPass1RtFormat && ds_format == kPass1DsFormat &&
               width == kPass1Width && height == kPass1Height &&
               rt0_id != 0 && ds_id != 0;
    }

#if ME1_NATIVE_PASS_P2_ACTIVE
    bool IsPass2Target() const noexcept {
        return rt_count == 0u && rt_format == 0u && rt0_id == 0u &&
               ds_format == kPass1DsFormat &&
               width == kPass1Width && height == kPass1Height &&
               ds_id != 0u;
    }
#endif

    bool SameAttachments(const Pass1TargetKey& other) const noexcept {
        return
#if ME1_NATIVE_PASS_P2_ACTIVE
               rt_count == other.rt_count &&
#endif
               rt0_id == other.rt0_id && ds_id == other.ds_id &&
               width == other.width && height == other.height;
    }
};

struct VkPass1ActiveStats {
    std::uint64_t p1_passes_executed = 0;
    std::uint64_t p1_passes_coalesced = 0;
    std::uint64_t p1_passes_fallback = 0;
    std::uint64_t p1_draws_submitted = 0;
    std::uint64_t fast_draws = 0;
    std::uint64_t full_draws = 0;
    std::uint64_t skip_pipe = 0;
    std::uint64_t skip_vb = 0;
    std::uint64_t skip_ib = 0;
};

#if ME1_NATIVE_PASS_P2_ACTIVE
struct VkPass2ActiveStats {
    std::uint64_t p2_passes_executed = 0;
    std::uint64_t p2_passes_coalesced = 0;
    std::uint64_t p2_passes_fallback = 0;
    std::uint64_t p2_draws_submitted = 0;
};
#endif
#endif

// Clear mask bit contract for BeginPassCmd::clear_mask.
inline constexpr std::uint32_t kClearColorBitBase = 0u;  // bits [0..7]: color RT i
inline constexpr std::uint32_t kClearDepthBit = 1u << 8;
inline constexpr std::uint32_t kClearStencilBit = 1u << 9;

struct ResolvedPipeline {
    vk::Pipeline handle{};
    bool use_bind_vertex_buffers2 = false;
};

struct ResolvedBuffer {
    vk::Buffer handle{};
    vk::DeviceSize offset = 0;
    vk::DeviceSize size = VK_WHOLE_SIZE;
    vk::DeviceSize stride = 0;
};

// Generic handle-resolution contract implemented by the resource catalog / RHI adapter.
// Returning false on any method triggers atomic whole-pass fallback to PM4.
class INativePassResourceResolver {
public:
    virtual ~INativePassResourceResolver() = default;

    // Resolves a color render target ID (non-zero) into a Vulkan::RenderAttachment.
    // Must populate non-null image_view, valid image_layout (!= eUndefined),
    // clear_value, and is_clear.
    virtual bool ResolveColorAttachment(std::uint64_t rt_id,
                                        std::uint32_t rt_index,
                                        bool clear_requested,
                                        Vulkan::RenderAttachment& out_attachment) noexcept = 0;

    // Resolves a depth/stencil attachment ID (non-zero) into a Vulkan::RenderAttachment.
    // Must populate non-null image_view, valid image_layout (!= eUndefined),
    // clear_value, and has_depth/depth_clear/has_stencil/stencil_clear.
    virtual bool ResolveDepthStencilAttachment(std::uint64_t ds_id,
                                               bool depth_clear,
                                               bool stencil_clear,
                                               Vulkan::RenderAttachment& out_attachment) noexcept = 0;

    // Resolves pipeline_id into a compiled vk::Pipeline handle.
    virtual bool ResolvePipeline(const SetPipelineCmd& cmd,
                                 ResolvedPipeline& out_pipeline) noexcept = 0;

    // Resolves a vertex buffer binding into a vk::Buffer + byte offset/size/stride.
    virtual bool ResolveVertexBuffer(const VertexBufferBinding& binding,
                                     ResolvedBuffer& out_buffer) noexcept = 0;

    // Resolves an index buffer binding into a vk::Buffer + byte offset.
    virtual bool ResolveIndexBuffer(const IndexBufferBinding& binding,
                                    ResolvedBuffer& out_buffer) noexcept = 0;
};

enum class VkRejectReason : std::uint8_t {
    None = 0,
    CompileDisabled = 1,
    NullCommandBuffer = 2,
    InvalidRenderArea = 3,
    InvalidAttachmentCount = 4,
    UnresolvedColorAttachment = 5,
    UnresolvedDepthStencil = 6,
    UnresolvedPipeline = 7,
    InvalidViewport = 8,
    InvalidScissor = 9,
    UnresolvedVertexBuffer = 10,
    UnresolvedIndexBuffer = 11,
    InvalidIndexType = 12,
    MissingPipelineForDraw = 13,
    MissingIndexBufferForDraw = 14,
    InvalidDrawArgs = 15,
    ProtocolError = 16,
    OpLimitExceeded = 17,
};

struct VkBackendStats {
    std::uint64_t passes_committed = 0;
    std::uint64_t passes_rejected = 0;
    std::uint64_t draws_submitted = 0;
};

class NativePassVkBackend final : public INativePassBackend {
public:
    static constexpr std::uint32_t kDefaultMaxStagedOps = 4096;

    NativePassVkBackend(const Vulkan::Instance& instance,
                        Vulkan::Scheduler& scheduler,
                        INativePassResourceResolver& resolver,
                        std::uint32_t max_staged_ops = kDefaultMaxStagedOps);
    ~NativePassVkBackend() override = default;

    NativePassVkBackend(const NativePassVkBackend&) = delete;
    NativePassVkBackend& operator=(const NativePassVkBackend&) = delete;

    bool OnBeginPass(const BeginPassCmd& cmd) override;
    bool OnSetPipeline(const SetPipelineCmd& cmd) override;
    bool OnSetViewport(const SetViewportCmd& cmd) override;
    bool OnSetScissor(const SetScissorCmd& cmd) override;
    bool OnSetBuffers(const SetBuffersCmd& cmd) override;
    bool OnDrawIndexed(const DrawIndexedCmd& cmd) override;
    bool OnDraw(const DrawCmd& cmd) override;
    bool OnEndPass(const EndPassCmd& cmd) override;

    VkRejectReason LastRejectReason() const noexcept { return last_reject_reason_; }
    std::uint64_t LastRejectHandle() const noexcept { return last_reject_handle_; }
    const VkBackendStats& Stats() const noexcept { return stats_; }
    void ResetStats() noexcept { stats_ = VkBackendStats{}; }

#if ME1_NATIVE_PASS_P1_ACTIVE
    struct CoalescedDrawFastDesc {
        Pass1TargetKey target_key{};
        ResolvedPipeline pipeline{};
        std::array<vk::Buffer, kMaxVertexBuffers> vb_handles{};
        std::array<vk::DeviceSize, kMaxVertexBuffers> vb_offsets{};
        std::array<vk::DeviceSize, kMaxVertexBuffers> vb_sizes{};
        std::array<vk::DeviceSize, kMaxVertexBuffers> vb_strides{};
        std::uint32_t vb_count = 0;
        vk::Buffer ib_handle{};
        vk::DeviceSize ib_offset = 0;
        vk::IndexType ib_type = vk::IndexType::eUint16;
        bool is_indexed = false;
        std::uint32_t count = 0;
        std::uint32_t instance_count = 0;
        std::uint32_t first_index = 0;
        std::int32_t vertex_offset = 0;
        std::uint32_t first_instance = 0;
    };

    using BeforeDrawHookFn = void (*)(void*) noexcept;

    // Active HOST_LISTS=1 skeleton restricted exclusively to Pass #1
    // (rt=122, ds=130, 1920x1080) with BeginRendering/EndRendering coalescing
    // when RT/DS remain unchanged and atomic PM4 fallback on any unsupported state.
    void SetPass1TargetContext(const Pass1TargetKey& key) noexcept { p1_pending_key_ = key; }
    void SetBeforeDrawHook(BeforeDrawHookFn fn, void* ctx) noexcept {
        before_draw_hook_ = fn;
        before_draw_ctx_ = ctx;
    }
    void FlushCoalescedPass1Rendering() noexcept;
    bool HasOpenCoalescedPass1() const noexcept { return p1_rendering_open_; }
    const Pass1TargetKey& OpenPass1TargetKey() const noexcept { return p1_open_key_; }
    std::uint64_t OpenRenderPassGen() const noexcept { return p1_open_rp_gen_; }
    bool CanExecuteCoalescedFast(const Pass1TargetKey& key,
                                 const Vulkan::RenderState& state) const noexcept;
    bool ExecuteCoalescedDrawFast(const CoalescedDrawFastDesc& desc,
                                  const Vulkan::RenderState& state) noexcept;
    const VkPass1ActiveStats& Pass1ActiveStats() const noexcept { return p1_stats_; }
    void ResetPass1ActiveStats() noexcept { p1_stats_ = VkPass1ActiveStats{}; }
#if ME1_NATIVE_PASS_P2_ACTIVE
    bool HasOpenCoalescedPass2() const noexcept {
        return p1_rendering_open_ && p1_open_key_.IsPass2Target();
    }
    const VkPass2ActiveStats& Pass2ActiveStats() const noexcept { return p2_stats_; }
    void ResetPass2ActiveStats() noexcept { p2_stats_ = VkPass2ActiveStats{}; }
#endif
#endif

private:
    enum class StagedOpKind : std::uint8_t {
        BindPipeline = 0,
        SetViewport = 1,
        SetScissor = 2,
        BindBuffers = 3,
        DrawIndexed = 4,
        Draw = 5,
    };

    struct StagedBuffers {
        std::array<vk::Buffer, kMaxVertexBuffers> vb_handles{};
        std::array<vk::DeviceSize, kMaxVertexBuffers> vb_offsets{};
        std::array<vk::DeviceSize, kMaxVertexBuffers> vb_sizes{};
        std::array<vk::DeviceSize, kMaxVertexBuffers> vb_strides{};
        std::uint32_t vb_count = 0;
        vk::Buffer ib_handle{};
        vk::DeviceSize ib_offset = 0;
        vk::IndexType ib_type = vk::IndexType::eUint16;
        bool has_ib = false;
    };

    struct StagedOp {
        StagedOpKind kind = StagedOpKind::BindPipeline;
        ResolvedPipeline pipeline{};
        vk::Viewport viewport{};
        vk::Rect2D scissor{};
        StagedBuffers buffers{};
        DrawIndexedCmd draw{};
        DrawCmd draw_non_indexed{};
    };

    bool Reject(VkRejectReason reason, std::uint64_t handle = 0) noexcept;
    void ResetStaging() noexcept;

    const Vulkan::Instance& instance_;
    Vulkan::Scheduler& scheduler_;
    INativePassResourceResolver& resolver_;
    std::uint32_t max_staged_ops_ = kDefaultMaxStagedOps;

    bool staging_active_ = false;
    bool has_pipeline_ = false;
    bool has_index_buffer_ = false;
    std::uint64_t active_pass_id_ = 0;
    Vulkan::RenderState staged_render_state_{};
    std::vector<StagedOp> staged_ops_;

    VkRejectReason last_reject_reason_ = VkRejectReason::None;
    std::uint64_t last_reject_handle_ = 0;
    VkBackendStats stats_{};
#if ME1_NATIVE_PASS_P1_ACTIVE
    struct BoundStateCache {
        vk::Pipeline pipeline{};
        bool has_pipeline = false;
        bool use_vb2 = false;
        std::array<vk::Buffer, kMaxVertexBuffers> vb_handles{};
        std::array<vk::DeviceSize, kMaxVertexBuffers> vb_offsets{};
        std::array<vk::DeviceSize, kMaxVertexBuffers> vb_sizes{};
        std::array<vk::DeviceSize, kMaxVertexBuffers> vb_strides{};
        std::uint32_t vb_count = 0;
        bool has_vb = false;
        vk::Buffer ib_handle{};
        vk::DeviceSize ib_offset = 0;
        vk::IndexType ib_type = vk::IndexType::eUint16;
        bool has_ib = false;
    };

    void InvalidateBoundStateCache() noexcept { bound_cache_ = BoundStateCache{}; }
    void EmitBindPipelineDedup(const ResolvedPipeline& pipe) noexcept;
    void EmitBindVertexBuffersDedup(vk::CommandBuffer cmdbuf,
                                    const vk::Buffer* handles,
                                    const vk::DeviceSize* offsets,
                                    const vk::DeviceSize* sizes,
                                    const vk::DeviceSize* strides,
                                    std::uint32_t count,
                                    bool use_vb2) noexcept;
    void EmitBindIndexBufferDedup(vk::CommandBuffer cmdbuf,
                                  vk::Buffer handle,
                                  vk::DeviceSize offset,
                                  vk::IndexType type) noexcept;

    Pass1TargetKey p1_pending_key_{};
    Pass1TargetKey p1_open_key_{};
    std::uint64_t p1_open_rp_gen_ = 0;
    bool p1_rendering_open_ = false;
    BoundStateCache bound_cache_{};
    BeforeDrawHookFn before_draw_hook_ = nullptr;
    void* before_draw_ctx_ = nullptr;
    VkPass1ActiveStats p1_stats_{};
#if ME1_NATIVE_PASS_P2_ACTIVE
    VkPass2ActiveStats p2_stats_{};
#endif
#endif
};

}  // namespace native_pass
