// Generic PS4 -> Switch 2 Native Pass Vulkan Backend (L1)
//
// Attribution & License Notice (Decision #849):
// - Integrates with shadPS4 Vulkan::Scheduler / DynamicState / RenderState
//   (GPL-2.0-or-later, shadPS4 Emulator Project).
// - Pairs with native_pass_core.{h,cpp} command-stream pattern adapted from
//   droogie/bbhost (GPL-3.0).

#include "native_pass_vk_backend.h"

#include <cmath>
#include <cstring>

#ifndef ME1_NATIVE_PASS_TOKEN_EXEC_P2
#define ME1_NATIVE_PASS_TOKEN_EXEC_P2 0
#endif

#ifndef ME1_NATIVE_PASS_TOKEN_EXEC_P1
#define ME1_NATIVE_PASS_TOKEN_EXEC_P1 0
#endif

namespace native_pass {

namespace {

inline bool IsFiniteViewport(const Viewport& vp) noexcept {
    return std::isfinite(vp.x) && std::isfinite(vp.y) &&
           std::isfinite(vp.width) && std::isfinite(vp.height) &&
           std::isfinite(vp.min_depth) && std::isfinite(vp.max_depth) &&
           vp.width > 0.0f && vp.height != 0.0f &&
           vp.min_depth >= 0.0f && vp.min_depth <= 1.0f &&
           vp.max_depth >= 0.0f && vp.max_depth <= 1.0f;
}

inline bool ConvertIndexType(IndexType type, vk::IndexType& out_type) noexcept {
    switch (type) {
        case IndexType::UInt16:
            out_type = vk::IndexType::eUint16;
            return true;
        case IndexType::UInt32:
            out_type = vk::IndexType::eUint32;
            return true;
        case IndexType::None:
        default:
            return false;
    }
}

}  // namespace

NativePassVkBackend::NativePassVkBackend(const Vulkan::Instance& instance,
                                         Vulkan::Scheduler& scheduler,
                                         INativePassResourceResolver& resolver,
                                         std::uint32_t max_staged_ops)
    : instance_(instance),
      scheduler_(scheduler),
      resolver_(resolver),
      max_staged_ops_(max_staged_ops) {
#if NATIVE_PASS_CORE_ENABLED
    staged_ops_.reserve(64);
#endif
    std::memset(&staged_render_state_, 0, sizeof(staged_render_state_));
}

void NativePassVkBackend::ResetStaging() noexcept {
    staging_active_ = false;
    has_pipeline_ = false;
    has_index_buffer_ = false;
    active_pass_id_ = 0;
    std::memset(&staged_render_state_, 0, sizeof(staged_render_state_));
    staged_ops_.clear();
}

bool NativePassVkBackend::Reject(VkRejectReason reason, std::uint64_t handle) noexcept {
    ResetStaging();
#if ME1_NATIVE_PASS_P1_ACTIVE
    FlushCoalescedPass1Rendering();
#if ME1_NATIVE_PASS_P2_ACTIVE
    if (p1_pending_key_.IsPass2Target()) {
        ++p2_stats_.p2_passes_fallback;
    } else {
        ++p1_stats_.p1_passes_fallback;
    }
#else
    ++p1_stats_.p1_passes_fallback;
#endif
#endif
    last_reject_reason_ = reason;
    last_reject_handle_ = handle;
    ++stats_.passes_rejected;
    return false;
}

#if ME1_NATIVE_PASS_P1_ACTIVE
void NativePassVkBackend::FlushCoalescedPass1Rendering() noexcept {
    InvalidateBoundStateCache();
    if (!p1_rendering_open_) {
        return;
    }
    if (scheduler_.IsRendering() && scheduler_.GetRenderPassGen() == p1_open_rp_gen_) {
        scheduler_.EndRendering();
    }
    p1_rendering_open_ = false;
    p1_open_rp_gen_ = 0u;
    p1_open_key_ = Pass1TargetKey{};
}

void NativePassVkBackend::EmitBindPipelineDedup(const ResolvedPipeline& pipe) noexcept {
    if (bound_cache_.has_pipeline && bound_cache_.pipeline == pipe.handle) {
        ++p1_stats_.skip_pipe;
        return;
    }
    scheduler_.BindGraphicsPipeline(pipe.handle);
    bound_cache_.pipeline = pipe.handle;
    bound_cache_.has_pipeline = true;
}

void NativePassVkBackend::EmitBindVertexBuffersDedup(vk::CommandBuffer cmdbuf,
                                                     const vk::Buffer* handles,
                                                     const vk::DeviceSize* offsets,
                                                     const vk::DeviceSize* sizes,
                                                     const vk::DeviceSize* strides,
                                                     std::uint32_t count,
                                                     bool use_vb2) noexcept {
    if (count == 0u) {
        return;
    }
    bool same = bound_cache_.has_vb && bound_cache_.vb_count == count &&
                bound_cache_.use_vb2 == use_vb2;
    if (same) {
        for (std::uint32_t i = 0; i < count; ++i) {
            if (bound_cache_.vb_handles[i] != handles[i] ||
                bound_cache_.vb_offsets[i] != offsets[i] ||
                (use_vb2 && (bound_cache_.vb_sizes[i] != sizes[i] ||
                             bound_cache_.vb_strides[i] != strides[i]))) {
                same = false;
                break;
            }
        }
    }
    if (same) {
        ++p1_stats_.skip_vb;
        return;
    }
    if (use_vb2) {
        cmdbuf.bindVertexBuffers2(0, count, handles, offsets, sizes, strides);
    } else {
        cmdbuf.bindVertexBuffers(0, count, handles, offsets);
    }
    bound_cache_.has_vb = true;
    bound_cache_.use_vb2 = use_vb2;
    bound_cache_.vb_count = count;
    for (std::uint32_t i = 0; i < count; ++i) {
        bound_cache_.vb_handles[i] = handles[i];
        bound_cache_.vb_offsets[i] = offsets[i];
        bound_cache_.vb_sizes[i] = sizes[i];
        bound_cache_.vb_strides[i] = strides[i];
    }
}

void NativePassVkBackend::EmitBindIndexBufferDedup(vk::CommandBuffer cmdbuf,
                                                   vk::Buffer handle,
                                                   vk::DeviceSize offset,
                                                   vk::IndexType type) noexcept {
    if (bound_cache_.has_ib && bound_cache_.ib_handle == handle &&
        bound_cache_.ib_offset == offset && bound_cache_.ib_type == type) {
        ++p1_stats_.skip_ib;
        return;
    }
    cmdbuf.bindIndexBuffer(handle, offset, type);
    bound_cache_.has_ib = true;
    bound_cache_.ib_handle = handle;
    bound_cache_.ib_offset = offset;
    bound_cache_.ib_type = type;
}

bool NativePassVkBackend::CanExecuteCoalescedFast(
    const Pass1TargetKey& key,
    const Vulkan::RenderState& state) const noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)key;
    (void)state;
    return false;
#else
    if (!p1_rendering_open_ || !scheduler_.IsRendering() ||
        scheduler_.GetRenderPassGen() != p1_open_rp_gen_) {
        return false;
    }
    const bool valid_p1 = key.IsPass1Target();
#if ME1_NATIVE_PASS_P2_ACTIVE
    const bool valid_target = valid_p1 || key.IsPass2Target();
#else
    const bool valid_target = valid_p1;
#endif
    if (!valid_target || !p1_open_key_.SameAttachments(key)) {
        return false;
    }
    return scheduler_.GetRenderState() == state;
#endif
}

bool NativePassVkBackend::ExecuteCoalescedDrawFast(
    const CoalescedDrawFastDesc& desc,
    const Vulkan::RenderState& state) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)desc;
    (void)state;
    return false;
#else
    if (!CanExecuteCoalescedFast(desc.target_key, state)) {
        return false;
    }
    if (!desc.pipeline.handle || desc.count == 0u || desc.instance_count == 0u ||
        desc.vb_count > kMaxVertexBuffers || (desc.is_indexed && !desc.ib_handle)) {
        return false;
    }
    const vk::CommandBuffer cmdbuf = scheduler_.CommandBuffer();
    if (!cmdbuf) {
        return false;
    }

    EmitBindPipelineDedup(desc.pipeline);
    if (desc.vb_count > 0u) {
        EmitBindVertexBuffersDedup(cmdbuf, desc.vb_handles.data(), desc.vb_offsets.data(),
                                   desc.vb_sizes.data(), desc.vb_strides.data(),
                                   desc.vb_count, desc.pipeline.use_bind_vertex_buffers2);
    }
    if (desc.is_indexed) {
        EmitBindIndexBufferDedup(cmdbuf, desc.ib_handle, desc.ib_offset, desc.ib_type);
    }

    auto& dyn = scheduler_.GetDynamicState();
    if (dyn.viewports.empty()) {
        Vulkan::Viewports vps;
        vps.push_back(vk::Viewport{
            .x = 0.0f,
            .y = 0.0f,
            .width = static_cast<float>(state.width),
            .height = static_cast<float>(state.height),
            .minDepth = 0.0f,
            .maxDepth = 1.0f,
        });
        dyn.SetViewports(vps);
    }
    if (dyn.scissors.empty()) {
        Vulkan::Scissors scs;
        scs.push_back(vk::Rect2D{
            .offset = {0, 0},
            .extent = {state.width, state.height},
        });
        dyn.SetScissors(scs);
    }
    dyn.Commit(instance_, cmdbuf);

    if (before_draw_hook_) {
        before_draw_hook_(before_draw_ctx_);
    }

    if (desc.is_indexed) {
        cmdbuf.drawIndexed(desc.count, desc.instance_count, desc.first_index,
                           desc.vertex_offset, desc.first_instance);
    } else {
        cmdbuf.draw(desc.count, desc.instance_count,
                    static_cast<std::uint32_t>(desc.vertex_offset), desc.first_instance);
    }

#if ME1_NATIVE_PASS_P2_ACTIVE
    if (desc.target_key.IsPass2Target()) {
        ++p2_stats_.p2_passes_coalesced;
        ++p2_stats_.p2_passes_executed;
        ++p2_stats_.p2_draws_submitted;
    } else {
        ++p1_stats_.p1_passes_coalesced;
        ++p1_stats_.p1_passes_executed;
        ++p1_stats_.p1_draws_submitted;
    }
#else
    ++p1_stats_.p1_passes_coalesced;
    ++p1_stats_.p1_passes_executed;
    ++p1_stats_.p1_draws_submitted;
#endif
    ++p1_stats_.fast_draws;
    ++stats_.passes_committed;
    ++stats_.draws_submitted;
    return true;
#endif
}
#endif

bool NativePassVkBackend::OnBeginPass(const BeginPassCmd& cmd) {
#if !NATIVE_PASS_CORE_ENABLED
    (void)cmd;
    return Reject(VkRejectReason::CompileDisabled, 0u);
#else
    ResetStaging();
    last_reject_reason_ = VkRejectReason::None;
    last_reject_handle_ = 0u;

    if (cmd.render_area.x != 0 || cmd.render_area.y != 0 ||
        cmd.render_area.width == 0 || cmd.render_area.height == 0 ||
        cmd.render_area.width > 0xFFFFu || cmd.render_area.height > 0xFFFFu) {
        return Reject(VkRejectReason::InvalidRenderArea, cmd.pass_id);
    }

    if (cmd.rt_count > kMaxColorTargets || (cmd.rt_count == 0 && cmd.ds_id == 0)) {
        return Reject(VkRejectReason::InvalidAttachmentCount, cmd.pass_id);
    }

#if ME1_NATIVE_PASS_P1_ACTIVE
    // Active HOST_LISTS=1 path is strictly gated to Pass #1
    // (rt=122, ds=130, 1920x1080) and, when ME1_NATIVE_PASS_P2_ACTIVE=1,
    // Pass #2 (depth-only color_count=0, ds=130, 1920x1080), no unsupported clears.
    const bool valid_p1 =
        p1_pending_key_.IsPass1Target() && cmd.rt_count == 1u &&
        cmd.rt_ids[0] == p1_pending_key_.rt0_id && cmd.ds_id == p1_pending_key_.ds_id;
#if ME1_NATIVE_PASS_P2_ACTIVE
    const bool valid_p2 =
        p1_pending_key_.IsPass2Target() && cmd.rt_count == 0u &&
        cmd.ds_id == p1_pending_key_.ds_id;
    const bool valid_target = valid_p1 || valid_p2;
#else
    const bool valid_target = valid_p1;
#endif
    if (!valid_target ||
        cmd.render_area.width != kPass1Width || cmd.render_area.height != kPass1Height ||
        cmd.clear_mask != 0u) {
        return Reject(VkRejectReason::ProtocolError, cmd.pass_id);
    }
#endif

    std::memset(&staged_render_state_, 0, sizeof(staged_render_state_));

    for (std::uint32_t i = 0; i < cmd.rt_count; ++i) {
        const std::uint64_t rt_id = cmd.rt_ids[i];
        if (rt_id == 0) {
            return Reject(VkRejectReason::UnresolvedColorAttachment, 0u);
        }
        Vulkan::RenderAttachment att{};
        std::memset(&att, 0, sizeof(att));
        const bool clear_req = (cmd.clear_mask & (1u << (kClearColorBitBase + i))) != 0u;
        if (!resolver_.ResolveColorAttachment(rt_id, i, clear_req, att) ||
            !att.image_view || att.image_layout == vk::ImageLayout::eUndefined) {
            return Reject(VkRejectReason::UnresolvedColorAttachment, rt_id);
        }
        staged_render_state_.color_attachments[i] = att;
    }

    if (cmd.ds_id != 0) {
        Vulkan::RenderAttachment ds{};
        std::memset(&ds, 0, sizeof(ds));
        const bool depth_clear = (cmd.clear_mask & kClearDepthBit) != 0u;
        const bool stencil_clear = (cmd.clear_mask & kClearStencilBit) != 0u;
        if (!resolver_.ResolveDepthStencilAttachment(cmd.ds_id, depth_clear, stencil_clear, ds) ||
            !ds.image_view || ds.image_layout == vk::ImageLayout::eUndefined ||
            (!ds.has_depth && !ds.has_stencil)) {
            return Reject(VkRejectReason::UnresolvedDepthStencil, cmd.ds_id);
        }
        staged_render_state_.depth_stencil_attachment = ds;
    }

    staged_render_state_.width = static_cast<u16>(cmd.render_area.width);
    staged_render_state_.height = static_cast<u16>(cmd.render_area.height);
    staged_render_state_.num_layers = 1u;
    staged_render_state_.num_color_attachments = static_cast<u16>(cmd.rt_count);

    active_pass_id_ = cmd.pass_id;
    staging_active_ = true;
    return true;
#endif
}

bool NativePassVkBackend::OnSetPipeline(const SetPipelineCmd& cmd) {
#if !NATIVE_PASS_CORE_ENABLED
    (void)cmd;
    return Reject(VkRejectReason::CompileDisabled, 0u);
#else
    if (!staging_active_) {
        return Reject(VkRejectReason::ProtocolError, cmd.pipeline_id);
    }
    if (staged_ops_.size() >= max_staged_ops_) {
        return Reject(VkRejectReason::OpLimitExceeded, cmd.pipeline_id);
    }
    if (cmd.pipeline_id == 0) {
        return Reject(VkRejectReason::UnresolvedPipeline, 0u);
    }

    ResolvedPipeline resolved{};
    if (!resolver_.ResolvePipeline(cmd, resolved) || !resolved.handle) {
        return Reject(VkRejectReason::UnresolvedPipeline, cmd.pipeline_id);
    }

    StagedOp op{};
    op.kind = StagedOpKind::BindPipeline;
    op.pipeline = resolved;
    staged_ops_.push_back(op);
    has_pipeline_ = true;
    return true;
#endif
}

bool NativePassVkBackend::OnSetViewport(const SetViewportCmd& cmd) {
#if !NATIVE_PASS_CORE_ENABLED
    (void)cmd;
    return Reject(VkRejectReason::CompileDisabled, 0u);
#else
    if (!staging_active_) {
        return Reject(VkRejectReason::ProtocolError, 0u);
    }
    if (staged_ops_.size() >= max_staged_ops_) {
        return Reject(VkRejectReason::OpLimitExceeded, 0u);
    }
    if (!IsFiniteViewport(cmd.viewport)) {
        return Reject(VkRejectReason::InvalidViewport, active_pass_id_);
    }

    StagedOp op{};
    op.kind = StagedOpKind::SetViewport;
    op.viewport = vk::Viewport{
        .x = cmd.viewport.x,
        .y = cmd.viewport.y,
        .width = cmd.viewport.width,
        .height = cmd.viewport.height,
        .minDepth = cmd.viewport.min_depth,
        .maxDepth = cmd.viewport.max_depth,
    };
    staged_ops_.push_back(op);
    return true;
#endif
}

bool NativePassVkBackend::OnSetScissor(const SetScissorCmd& cmd) {
#if !NATIVE_PASS_CORE_ENABLED
    (void)cmd;
    return Reject(VkRejectReason::CompileDisabled, 0u);
#else
    if (!staging_active_) {
        return Reject(VkRejectReason::ProtocolError, 0u);
    }
    if (staged_ops_.size() >= max_staged_ops_) {
        return Reject(VkRejectReason::OpLimitExceeded, 0u);
    }
    if (cmd.scissor.x < 0 || cmd.scissor.y < 0) {
        return Reject(VkRejectReason::InvalidScissor, active_pass_id_);
    }

    StagedOp op{};
    op.kind = StagedOpKind::SetScissor;
    op.scissor = vk::Rect2D{
        .offset = {cmd.scissor.x, cmd.scissor.y},
        .extent = {cmd.scissor.width, cmd.scissor.height},
    };
    staged_ops_.push_back(op);
    return true;
#endif
}

bool NativePassVkBackend::OnSetBuffers(const SetBuffersCmd& cmd) {
#if !NATIVE_PASS_CORE_ENABLED
    (void)cmd;
    return Reject(VkRejectReason::CompileDisabled, 0u);
#else
    if (!staging_active_) {
        return Reject(VkRejectReason::ProtocolError, 0u);
    }
    if (staged_ops_.size() >= max_staged_ops_) {
        return Reject(VkRejectReason::OpLimitExceeded, 0u);
    }
    if (cmd.vertex_buffer_count > kMaxVertexBuffers) {
        return Reject(VkRejectReason::ProtocolError, cmd.vertex_buffer_count);
    }

    StagedOp op{};
    op.kind = StagedOpKind::BindBuffers;
    op.buffers.vb_count = cmd.vertex_buffer_count;

    for (std::uint32_t i = 0; i < cmd.vertex_buffer_count; ++i) {
        const auto& vb = cmd.vertex_buffers[i];
        if (vb.buffer_id == 0) {
            return Reject(VkRejectReason::UnresolvedVertexBuffer, 0u);
        }
        ResolvedBuffer resolved{};
        if (!resolver_.ResolveVertexBuffer(vb, resolved) || !resolved.handle) {
            return Reject(VkRejectReason::UnresolvedVertexBuffer, vb.buffer_id);
        }
        op.buffers.vb_handles[i] = resolved.handle;
        op.buffers.vb_offsets[i] = resolved.offset;
        op.buffers.vb_sizes[i] = resolved.size;
        op.buffers.vb_strides[i] = (resolved.stride != 0) ? resolved.stride : static_cast<vk::DeviceSize>(vb.stride);
    }

    if (cmd.index_buffer.buffer_id != 0 || cmd.index_buffer.type != IndexType::None) {
        vk::IndexType vk_itype = vk::IndexType::eUint16;
        if (!ConvertIndexType(cmd.index_buffer.type, vk_itype)) {
            return Reject(VkRejectReason::InvalidIndexType, cmd.index_buffer.buffer_id);
        }
        if (cmd.index_buffer.buffer_id == 0) {
            return Reject(VkRejectReason::UnresolvedIndexBuffer, 0u);
        }
        ResolvedBuffer resolved{};
        if (!resolver_.ResolveIndexBuffer(cmd.index_buffer, resolved) || !resolved.handle) {
            return Reject(VkRejectReason::UnresolvedIndexBuffer, cmd.index_buffer.buffer_id);
        }
        op.buffers.ib_handle = resolved.handle;
        op.buffers.ib_offset = resolved.offset;
        op.buffers.ib_type = vk_itype;
        op.buffers.has_ib = true;
        has_index_buffer_ = true;
    }

    staged_ops_.push_back(op);
    return true;
#endif
}

bool NativePassVkBackend::OnDrawIndexed(const DrawIndexedCmd& cmd) {
#if !NATIVE_PASS_CORE_ENABLED
    (void)cmd;
    return Reject(VkRejectReason::CompileDisabled, 0u);
#else
    if (!staging_active_) {
        return Reject(VkRejectReason::ProtocolError, 0u);
    }
    if (staged_ops_.size() >= max_staged_ops_) {
        return Reject(VkRejectReason::OpLimitExceeded, 0u);
    }
    if (!has_pipeline_) {
        return Reject(VkRejectReason::MissingPipelineForDraw, active_pass_id_);
    }
    if (!has_index_buffer_) {
        return Reject(VkRejectReason::MissingIndexBufferForDraw, active_pass_id_);
    }
    if (cmd.index_count == 0 || cmd.instance_count == 0) {
        return Reject(VkRejectReason::InvalidDrawArgs, active_pass_id_);
    }

    StagedOp op{};
    op.kind = StagedOpKind::DrawIndexed;
    op.draw = cmd;
    staged_ops_.push_back(op);
    return true;
#endif
}

bool NativePassVkBackend::OnDraw(const DrawCmd& cmd) {
#if !NATIVE_PASS_CORE_ENABLED
    (void)cmd;
    return Reject(VkRejectReason::CompileDisabled, 0u);
#else
    if (!staging_active_) {
        return Reject(VkRejectReason::ProtocolError, 0u);
    }
    if (staged_ops_.size() >= max_staged_ops_) {
        return Reject(VkRejectReason::OpLimitExceeded, 0u);
    }
    if (!has_pipeline_) {
        return Reject(VkRejectReason::MissingPipelineForDraw, active_pass_id_);
    }
    if (cmd.vertex_count == 0 || cmd.instance_count == 0) {
        return Reject(VkRejectReason::InvalidDrawArgs, active_pass_id_);
    }

    StagedOp op{};
    op.kind = StagedOpKind::Draw;
    op.draw_non_indexed = cmd;
    staged_ops_.push_back(op);
    return true;
#endif
}

bool NativePassVkBackend::OnEndPass(const EndPassCmd& cmd) {
#if !NATIVE_PASS_CORE_ENABLED
    (void)cmd;
    return Reject(VkRejectReason::CompileDisabled, 0u);
#else
    if (!staging_active_ || cmd.pass_id != active_pass_id_) {
        return Reject(VkRejectReason::ProtocolError, cmd.pass_id);
    }

    const vk::CommandBuffer cmdbuf = scheduler_.CommandBuffer();
    if (!cmdbuf) {
        return Reject(VkRejectReason::NullCommandBuffer, cmd.pass_id);
    }

    // Atomic commit point: every attachment, pipeline, buffer, and draw in the
    // entire pass is already validated and resolved. Emit directly through
    // Vulkan::Scheduler (sole owner of current_cmdbuf).
#if ME1_NATIVE_PASS_P1_ACTIVE
    const bool coalesce_rendering =
        p1_rendering_open_ &&
        scheduler_.IsRendering() &&
        scheduler_.GetRenderPassGen() == p1_open_rp_gen_ &&
        p1_open_key_.SameAttachments(p1_pending_key_) &&
        scheduler_.GetRenderState() == staged_render_state_;
    if (coalesce_rendering) {
#if ME1_NATIVE_PASS_P2_ACTIVE
        if (p1_pending_key_.IsPass2Target()) {
            ++p2_stats_.p2_passes_coalesced;
        } else {
            ++p1_stats_.p1_passes_coalesced;
        }
#else
        ++p1_stats_.p1_passes_coalesced;
#endif
    } else {
        FlushCoalescedPass1Rendering();
        scheduler_.BeginRendering(staged_render_state_);
        p1_rendering_open_ = scheduler_.IsRendering();
        p1_open_key_ = p1_rendering_open_ ? p1_pending_key_ : Pass1TargetKey{};
        p1_open_rp_gen_ = p1_rendering_open_ ? scheduler_.GetRenderPassGen() : 0u;
    }
#else
    scheduler_.BeginRendering(staged_render_state_);
#endif
    auto& dyn = scheduler_.GetDynamicState();

    bool current_use_vb2 = false;
#if ME1_NATIVE_PASS_P1_ACTIVE || ME1_NATIVE_PASS_TOKEN_EXEC_P2 || ME1_NATIVE_PASS_TOKEN_EXEC_P1
    bool dyn_dirty = true;
#else
    bool dyn_dirty = false;
#endif
    std::uint64_t draws_in_pass = 0;

    for (const auto& op : staged_ops_) {
        switch (op.kind) {
            case StagedOpKind::BindPipeline:
#if ME1_NATIVE_PASS_P1_ACTIVE
                EmitBindPipelineDedup(op.pipeline);
#else
                scheduler_.BindGraphicsPipeline(op.pipeline.handle);
#endif
                current_use_vb2 = op.pipeline.use_bind_vertex_buffers2;
                break;

            case StagedOpKind::SetViewport: {
#if ME1_NATIVE_PASS_P1_ACTIVE
                if (dyn.viewports.size() <= 1u) {
                    Vulkan::Viewports vps;
                    vps.push_back(op.viewport);
                    dyn.SetViewports(vps);
                }
#elif ME1_NATIVE_PASS_TOKEN_EXEC_P2 || ME1_NATIVE_PASS_TOKEN_EXEC_P1
                if (dyn.viewports.empty()) {
                    Vulkan::Viewports vps;
                    vps.push_back(op.viewport);
                    dyn.SetViewports(vps);
                }
#else
                Vulkan::Viewports vps;
                vps.push_back(op.viewport);
                dyn.SetViewports(vps);
#endif
                dyn_dirty = true;
                break;
            }

            case StagedOpKind::SetScissor: {
#if ME1_NATIVE_PASS_P1_ACTIVE
                if (dyn.scissors.size() <= 1u) {
                    Vulkan::Scissors scs;
                    scs.push_back(op.scissor);
                    dyn.SetScissors(scs);
                }
#elif ME1_NATIVE_PASS_TOKEN_EXEC_P2 || ME1_NATIVE_PASS_TOKEN_EXEC_P1
                if (dyn.scissors.empty()) {
                    Vulkan::Scissors scs;
                    scs.push_back(op.scissor);
                    dyn.SetScissors(scs);
                }
#else
                Vulkan::Scissors scs;
                scs.push_back(op.scissor);
                dyn.SetScissors(scs);
#endif
                dyn_dirty = true;
                break;
            }

            case StagedOpKind::BindBuffers:
#if ME1_NATIVE_PASS_P1_ACTIVE
                if (op.buffers.vb_count > 0) {
                    EmitBindVertexBuffersDedup(cmdbuf,
                                               op.buffers.vb_handles.data(),
                                               op.buffers.vb_offsets.data(),
                                               op.buffers.vb_sizes.data(),
                                               op.buffers.vb_strides.data(),
                                               op.buffers.vb_count,
                                               current_use_vb2);
                }
                if (op.buffers.has_ib) {
                    EmitBindIndexBufferDedup(cmdbuf, op.buffers.ib_handle,
                                             op.buffers.ib_offset, op.buffers.ib_type);
                }
#else
                if (op.buffers.vb_count > 0) {
                    if (current_use_vb2) {
                        cmdbuf.bindVertexBuffers2(0, op.buffers.vb_count,
                                                  op.buffers.vb_handles.data(),
                                                  op.buffers.vb_offsets.data(),
                                                  op.buffers.vb_sizes.data(),
                                                  op.buffers.vb_strides.data());
                    } else {
                        cmdbuf.bindVertexBuffers(0, op.buffers.vb_count,
                                                 op.buffers.vb_handles.data(),
                                                 op.buffers.vb_offsets.data());
                    }
                }
                if (op.buffers.has_ib) {
                    cmdbuf.bindIndexBuffer(op.buffers.ib_handle, op.buffers.ib_offset,
                                           op.buffers.ib_type);
                }
#endif
                break;

            case StagedOpKind::DrawIndexed:
                if (dyn_dirty) {
                    dyn.Commit(instance_, cmdbuf);
                    dyn_dirty = false;
                }
#if ME1_NATIVE_PASS_P1_ACTIVE
                if (before_draw_hook_) {
                    before_draw_hook_(before_draw_ctx_);
                }
#endif
                cmdbuf.drawIndexed(op.draw.index_count, op.draw.instance_count,
                                   op.draw.first_index, op.draw.vertex_offset,
                                   op.draw.first_instance);
                ++draws_in_pass;
                break;

            case StagedOpKind::Draw:
                if (dyn_dirty) {
                    dyn.Commit(instance_, cmdbuf);
                    dyn_dirty = false;
                }
#if ME1_NATIVE_PASS_P1_ACTIVE
                if (before_draw_hook_) {
                    before_draw_hook_(before_draw_ctx_);
                }
#endif
                cmdbuf.draw(op.draw_non_indexed.vertex_count,
                            op.draw_non_indexed.instance_count,
                            op.draw_non_indexed.first_vertex,
                            op.draw_non_indexed.first_instance);
                ++draws_in_pass;
                break;
        }
    }

#if ME1_NATIVE_PASS_P1_ACTIVE
    // Keep rendering open across consecutive Pass #1/#2 slices with identical RT/DS;
    // callers invoke FlushCoalescedPass1Rendering() on barriers, RT/DS changes,
    // PM4 fallbacks, or frame boundaries.
    p1_stats_.full_draws += draws_in_pass;
#if ME1_NATIVE_PASS_P2_ACTIVE
    if (p1_pending_key_.IsPass2Target()) {
        ++p2_stats_.p2_passes_executed;
        p2_stats_.p2_draws_submitted += draws_in_pass;
    } else {
        ++p1_stats_.p1_passes_executed;
        p1_stats_.p1_draws_submitted += draws_in_pass;
    }
#else
    ++p1_stats_.p1_passes_executed;
    p1_stats_.p1_draws_submitted += draws_in_pass;
#endif
#elif ME1_NATIVE_PASS_TOKEN_EXEC_P2 || ME1_NATIVE_PASS_TOKEN_EXEC_P1
    // Keep rendering open in Scheduler for coalesced consecutive Pass #1/#2 draws
    // (Scheduler::BeginRendering reuses identical RenderState and closes
    // automatically on barriers, RT/DS changes, or submit).
#else
    scheduler_.EndRendering();
#endif
    ++stats_.passes_committed;
    stats_.draws_submitted += draws_in_pass;
    ResetStaging();
    return true;
#endif
}

}  // namespace native_pass
