// Generic PS4 -> Switch 2 Native Pass Command Core (L1)
//
// Attribution & License Notice (Decision #849):
// Recorded host command-list mode pattern (HOST_LISTS=0/1/2) and 8-byte-aligned
// tagged command-stream encoding adapted from droogie/bbhost
// (https://github.com/droogie/bbhost, GPL-3.0), single-threaded with atomic
// whole-pass PM4 fallback.

#include "native_pass_core.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <new>

namespace native_pass {

namespace {

inline std::uint32_t AlignUp8(std::uint32_t value) noexcept {
    return (value + 7u) & ~7u;
}

inline bool FloatNear(float a, float b, float eps) noexcept {
    return std::fabs(a - b) <= eps;
}

inline bool ViewportEqual(const Viewport& a, const Viewport& b, float eps) noexcept {
    return FloatNear(a.x, b.x, eps) && FloatNear(a.y, b.y, eps) &&
           FloatNear(a.width, b.width, eps) && FloatNear(a.height, b.height, eps) &&
           FloatNear(a.min_depth, b.min_depth, eps) && FloatNear(a.max_depth, b.max_depth, eps);
}

}  // namespace

DoubleBufferedArena::DoubleBufferedArena(std::uint32_t capacity_per_buffer_bytes)
#if NATIVE_PASS_CORE_ENABLED
    : capacity_(AlignUp8(capacity_per_buffer_bytes))
#else
    : capacity_(0)
#endif
{
#if NATIVE_PASS_CORE_ENABLED
    if (capacity_ > 0) {
        for (std::uint32_t i = 0; i < kArenaBufferCount; ++i) {
            buffers_[i] = new (std::align_val_t{8}) std::uint8_t[capacity_];
            write_offset_[i] = 0;
        }
    }
#else
    (void)capacity_per_buffer_bytes;
#endif
}

DoubleBufferedArena::~DoubleBufferedArena() {
    for (std::uint32_t i = 0; i < kArenaBufferCount; ++i) {
        if (buffers_[i] != nullptr) {
            operator delete[](buffers_[i], std::align_val_t{8});
            buffers_[i] = nullptr;
        }
    }
}

void DoubleBufferedArena::SwapBuffers() {
    current_buffer_ = static_cast<std::uint8_t>((current_buffer_ + 1u) % kArenaBufferCount);
    write_offset_[current_buffer_] = 0;
}

void DoubleBufferedArena::ResetCurrentBuffer() {
    write_offset_[current_buffer_] = 0;
}

void DoubleBufferedArena::RollbackTo(std::uint32_t mark) noexcept {
    if (mark <= write_offset_[current_buffer_]) {
        write_offset_[current_buffer_] = mark;
    }
}

bool DoubleBufferedArena::AppendRecord(Op op,
                                       const void* payload,
                                       std::uint32_t payload_bytes,
                                       std::uint16_t flags) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)op;
    (void)payload;
    (void)payload_bytes;
    (void)flags;
    return false;
#else
    if (buffers_[current_buffer_] == nullptr) {
        return false;
    }
    const std::uint32_t total_bytes = AlignUp8(static_cast<std::uint32_t>(sizeof(RecordHeader)) + payload_bytes);
    const std::uint32_t offset = write_offset_[current_buffer_];
    if (total_bytes > capacity_ || offset > capacity_ - total_bytes) {
        return false;
    }

    std::uint8_t* dst = buffers_[current_buffer_] + offset;
    RecordHeader hdr{};
    hdr.kind = op;
    hdr.flags = flags;
    hdr.bytes = total_bytes;
    std::memcpy(dst, &hdr, sizeof(RecordHeader));

    if (payload_bytes > 0 && payload != nullptr) {
        std::memcpy(dst + sizeof(RecordHeader), payload, payload_bytes);
    }
    const std::uint32_t used_end = static_cast<std::uint32_t>(sizeof(RecordHeader)) + payload_bytes;
    if (total_bytes > used_end) {
        std::memset(dst + used_end, 0, total_bytes - used_end);
    }

    write_offset_[current_buffer_] = offset + total_bytes;
    return true;
#endif
}

const std::uint8_t* DoubleBufferedArena::DataAt(std::uint8_t buffer_index, std::uint32_t offset) const noexcept {
    const std::uint8_t idx = static_cast<std::uint8_t>(buffer_index % kArenaBufferCount);
    if (buffers_[idx] == nullptr || offset > capacity_) {
        return nullptr;
    }
    return buffers_[idx] + offset;
}

NativePassCore::NativePassCore(HostListMode mode, std::uint32_t arena_bytes_per_buffer)
    : arena_(arena_bytes_per_buffer), mode_(mode) {}

void NativePassCore::SwapFrameBuffers() noexcept {
    if (state_ == PassState::Recording) {
        AbortPass(FallbackReason::ProtocolError, 1u);
    }
    arena_.SwapBuffers();
    last_slice_ = PassSlice{};
    state_ = PassState::Idle;
    ++stats_.buffer_swaps;
}

void NativePassCore::RecordFallback(FallbackReason reason, std::uint32_t detail_code) noexcept {
    last_fallback_reason_ = reason;
    last_fallback_detail_ = detail_code;
    ++stats_.passes_fallback_pm4;
    const auto idx = static_cast<std::size_t>(reason);
    if (idx < stats_.fallback_by_reason.size()) {
        ++stats_.fallback_by_reason[idx];
    }
}

void NativePassCore::AbortPass(FallbackReason reason, std::uint32_t detail_code) noexcept {
    if (state_ == PassState::AbortedFallback) {
        return;
    }
    if (state_ == PassState::Recording) {
        arena_.RollbackTo(pass_start_mark_);
    }
    last_slice_ = PassSlice{};
    pass_cmd_count_ = 0;
    pass_draw_count_ = 0;
    state_ = PassState::AbortedFallback;
    RecordFallback(reason, detail_code);
}

bool NativePassCore::RecordCommand(Op op, const void* payload, std::uint32_t payload_bytes) noexcept {
    if (state_ != PassState::Recording) {
        return false;
    }
    if (!arena_.AppendRecord(op, payload, payload_bytes)) {
        AbortPass(FallbackReason::ArenaOverflow, static_cast<std::uint32_t>(op));
        return false;
    }
    ++pass_cmd_count_;
    return true;
}

bool NativePassCore::BeginPass(const BeginPassCmd& cmd) noexcept {
    ++stats_.passes_started;
    last_slice_ = PassSlice{};
    last_fallback_reason_ = FallbackReason::None;
    last_fallback_detail_ = 0;

#if !NATIVE_PASS_CORE_ENABLED
    (void)cmd;
    state_ = PassState::Idle;
    AbortPass(FallbackReason::CompileDisabled, 0u);
    return false;
#else
    if (mode_ == HostListMode::Off) {
        state_ = PassState::Idle;
        AbortPass(FallbackReason::ModeOff, 0u);
        return false;
    }
    if (state_ == PassState::Recording) {
        AbortPass(FallbackReason::ProtocolError, 2u);
        return false;
    }
    if (cmd.rt_count > kMaxColorTargets) {
        state_ = PassState::Idle;
        AbortPass(FallbackReason::ProtocolError, 3u);
        return false;
    }

    active_pass_id_ = cmd.pass_id;
    pass_start_mark_ = arena_.Mark();
    pass_cmd_count_ = 0;
    pass_draw_count_ = 0;
    state_ = PassState::Recording;

    return RecordCommand(Op::BeginPass, &cmd, static_cast<std::uint32_t>(sizeof(BeginPassCmd)));
#endif
}

bool NativePassCore::SetPipeline(const SetPipelineCmd& cmd) noexcept {
    return RecordCommand(Op::SetPipeline, &cmd, static_cast<std::uint32_t>(sizeof(SetPipelineCmd)));
}

bool NativePassCore::SetViewport(const SetViewportCmd& cmd) noexcept {
    return RecordCommand(Op::SetViewport, &cmd, static_cast<std::uint32_t>(sizeof(SetViewportCmd)));
}

bool NativePassCore::SetScissor(const SetScissorCmd& cmd) noexcept {
    return RecordCommand(Op::SetScissor, &cmd, static_cast<std::uint32_t>(sizeof(SetScissorCmd)));
}

bool NativePassCore::SetBuffers(const SetBuffersCmd& cmd) noexcept {
    if (state_ != PassState::Recording) {
        return false;
    }
    if (cmd.vertex_buffer_count > kMaxVertexBuffers) {
        AbortPass(FallbackReason::ProtocolError, 4u);
        return false;
    }
    return RecordCommand(Op::SetBuffers, &cmd, static_cast<std::uint32_t>(sizeof(SetBuffersCmd)));
}

bool NativePassCore::DrawIndexed(const DrawIndexedCmd& cmd) noexcept {
    if (!RecordCommand(Op::DrawIndexed, &cmd, static_cast<std::uint32_t>(sizeof(DrawIndexedCmd)))) {
        return false;
    }
    ++pass_draw_count_;
    return true;
}

bool NativePassCore::Draw(const DrawCmd& cmd) noexcept {
    if (!RecordCommand(Op::Draw, &cmd, static_cast<std::uint32_t>(sizeof(DrawCmd)))) {
        return false;
    }
    ++pass_draw_count_;
    return true;
}

bool NativePassCore::EndPass(const EndPassCmd& cmd) noexcept {
    if (state_ == PassState::AbortedFallback) {
        return false;
    }
    if (state_ != PassState::Recording || cmd.pass_id != active_pass_id_) {
        AbortPass(FallbackReason::ProtocolError, 5u);
        return false;
    }
    if (!RecordCommand(Op::EndPass, &cmd, static_cast<std::uint32_t>(sizeof(EndPassCmd)))) {
        return false;
    }

    const std::uint8_t buf_idx = arena_.CurrentBufferIndex();
    const std::uint32_t end_offset = arena_.UsedBytes();
    last_slice_.data = arena_.DataAt(buf_idx, pass_start_mark_);
    last_slice_.bytes = end_offset - pass_start_mark_;
    last_slice_.command_count = pass_cmd_count_;
    last_slice_.draw_count = pass_draw_count_;
    last_slice_.buffer_index = buf_idx;
    last_slice_.valid = (last_slice_.data != nullptr && last_slice_.bytes > 0);
    state_ = PassState::Complete;
    return true;
}

PassCommitStatus NativePassCore::ExecutePass(INativePassBackend& backend) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)backend;
    return PassCommitStatus::FallbackToPm4;
#else
    if (state_ == PassState::Recording) {
        AbortPass(FallbackReason::ProtocolError, 6u);
        return PassCommitStatus::FallbackToPm4;
    }
    if (mode_ != HostListMode::Active) {
        return PassCommitStatus::FallbackToPm4;
    }
    if (state_ != PassState::Complete || !last_slice_.valid) {
        return PassCommitStatus::FallbackToPm4;
    }

    if (!ReplaySlice(last_slice_, backend)) {
        AbortPass(FallbackReason::BackendRejected, 0u);
        return PassCommitStatus::FallbackToPm4;
    }

    state_ = PassState::ExecutedNative;
    ++stats_.passes_executed_native;
    stats_.draws_executed_native += last_slice_.draw_count;
    return PassCommitStatus::ExecutedNative;
#endif
}

bool NativePassCore::ReplaySlice(const PassSlice& slice, INativePassBackend& backend) noexcept {
    if (!slice.valid || slice.data == nullptr || slice.bytes == 0) {
        return false;
    }

    std::uint32_t offset = 0;
    while (offset < slice.bytes) {
        if (slice.bytes - offset < sizeof(RecordHeader)) {
            return false;
        }
        RecordHeader hdr{};
        std::memcpy(&hdr, slice.data + offset, sizeof(RecordHeader));
        if (hdr.bytes < sizeof(RecordHeader) || (hdr.bytes & 7u) != 0 || hdr.bytes > slice.bytes - offset) {
            return false;
        }

        const std::uint8_t* payload = slice.data + offset + sizeof(RecordHeader);
        const std::uint32_t payload_avail = hdr.bytes - static_cast<std::uint32_t>(sizeof(RecordHeader));
        bool ok = false;

        switch (hdr.kind) {
            case Op::BeginPass: {
                if (payload_avail < sizeof(BeginPassCmd)) return false;
                BeginPassCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(BeginPassCmd));
                ok = backend.OnBeginPass(cmd);
                break;
            }
            case Op::SetPipeline: {
                if (payload_avail < sizeof(SetPipelineCmd)) return false;
                SetPipelineCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(SetPipelineCmd));
                ok = backend.OnSetPipeline(cmd);
                break;
            }
            case Op::SetViewport: {
                if (payload_avail < sizeof(SetViewportCmd)) return false;
                SetViewportCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(SetViewportCmd));
                ok = backend.OnSetViewport(cmd);
                break;
            }
            case Op::SetScissor: {
                if (payload_avail < sizeof(SetScissorCmd)) return false;
                SetScissorCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(SetScissorCmd));
                ok = backend.OnSetScissor(cmd);
                break;
            }
            case Op::SetBuffers: {
                if (payload_avail < sizeof(SetBuffersCmd)) return false;
                SetBuffersCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(SetBuffersCmd));
                ok = backend.OnSetBuffers(cmd);
                break;
            }
            case Op::DrawIndexed: {
                if (payload_avail < sizeof(DrawIndexedCmd)) return false;
                DrawIndexedCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(DrawIndexedCmd));
                ok = backend.OnDrawIndexed(cmd);
                break;
            }
            case Op::Draw: {
                if (payload_avail < sizeof(DrawCmd)) return false;
                DrawCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(DrawCmd));
                ok = backend.OnDraw(cmd);
                break;
            }
            case Op::EndPass: {
                if (payload_avail < sizeof(EndPassCmd)) return false;
                EndPassCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(EndPassCmd));
                ok = backend.OnEndPass(cmd);
                break;
            }
            default:
                return false;
        }

        if (!ok) {
            return false;
        }
        offset += hdr.bytes;
    }

    return true;
}

bool NativePassCore::ExtractSnapshot(const PassSlice& slice, PassSnapshot& out_snapshot) noexcept {
    out_snapshot = PassSnapshot{};
    if (!slice.valid || slice.data == nullptr || slice.bytes == 0) {
        return false;
    }

    std::uint32_t offset = 0;
    while (offset < slice.bytes) {
        if (slice.bytes - offset < sizeof(RecordHeader)) {
            return false;
        }
        RecordHeader hdr{};
        std::memcpy(&hdr, slice.data + offset, sizeof(RecordHeader));
        if (hdr.bytes < sizeof(RecordHeader) || (hdr.bytes & 7u) != 0 || hdr.bytes > slice.bytes - offset) {
            return false;
        }

        const std::uint8_t* payload = slice.data + offset + sizeof(RecordHeader);
        const std::uint32_t payload_avail = hdr.bytes - static_cast<std::uint32_t>(sizeof(RecordHeader));

        switch (hdr.kind) {
            case Op::BeginPass: {
                if (payload_avail < sizeof(BeginPassCmd)) return false;
                BeginPassCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(BeginPassCmd));
                out_snapshot.pass_id = cmd.pass_id;
                out_snapshot.rt_count = std::min(cmd.rt_count, kMaxColorTargets);
                out_snapshot.rt_ids = cmd.rt_ids;
                out_snapshot.ds_id = cmd.ds_id;
                break;
            }
            case Op::SetViewport: {
                if (payload_avail < sizeof(SetViewportCmd)) return false;
                SetViewportCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(SetViewportCmd));
                out_snapshot.last_viewport = cmd.viewport;
                out_snapshot.has_viewport = true;
                break;
            }
            case Op::SetBuffers: {
                if (payload_avail < sizeof(SetBuffersCmd)) return false;
                SetBuffersCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(SetBuffersCmd));
                out_snapshot.last_index_buffer = cmd.index_buffer;
                break;
            }
            case Op::DrawIndexed: {
                if (payload_avail < sizeof(DrawIndexedCmd)) return false;
                DrawIndexedCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(DrawIndexedCmd));
                if (out_snapshot.draw_count < kMaxShadowDraws) {
                    DrawSignature& sig = out_snapshot.draws[out_snapshot.draw_count];
                    sig.index_count = cmd.index_count;
                    sig.instance_count = cmd.instance_count;
                    sig.first_index = cmd.first_index;
                    sig.vertex_offset = cmd.vertex_offset;
                    sig.first_instance = cmd.first_instance;
                    sig.viewport = out_snapshot.last_viewport;
                    sig.index_buffer = out_snapshot.last_index_buffer;
                    sig.is_indexed = true;
                }
                ++out_snapshot.draw_count;
                break;
            }
            case Op::Draw: {
                if (payload_avail < sizeof(DrawCmd)) return false;
                DrawCmd cmd{};
                std::memcpy(&cmd, payload, sizeof(DrawCmd));
                if (out_snapshot.draw_count < kMaxShadowDraws) {
                    DrawSignature& sig = out_snapshot.draws[out_snapshot.draw_count];
                    sig.index_count = cmd.vertex_count;
                    sig.instance_count = cmd.instance_count;
                    sig.first_index = 0u;
                    sig.vertex_offset = static_cast<std::int32_t>(cmd.first_vertex);
                    sig.first_instance = cmd.first_instance;
                    sig.viewport = out_snapshot.last_viewport;
                    sig.index_buffer = IndexBufferBinding{};
                    sig.is_indexed = false;
                }
                ++out_snapshot.draw_count;
                break;
            }
            case Op::SetPipeline:
            case Op::SetScissor:
            case Op::EndPass:
                break;
            default:
                return false;
        }
        offset += hdr.bytes;
    }

    return true;
}

ShadowCompareResult NativePassCore::CompareSnapshots(const PassSnapshot& native_snap,
                                                     const PassSnapshot& pm4_snap,
                                                     float viewport_epsilon) noexcept {
    ShadowCompareResult res{};
    res.native_draws = native_snap.draw_count;
    res.pm4_draws = pm4_snap.draw_count;

    // 1. Render targets
    if (native_snap.rt_count != pm4_snap.rt_count) {
        res.mismatch_flags |= kMismatchRenderTarget;
    } else {
        const std::uint32_t count = std::min(native_snap.rt_count, kMaxColorTargets);
        for (std::uint32_t i = 0; i < count; ++i) {
            if (native_snap.rt_ids[i] != pm4_snap.rt_ids[i]) {
                res.mismatch_flags |= kMismatchRenderTarget;
                break;
            }
        }
    }

    // 2. Depth-stencil target
    if (native_snap.ds_id != pm4_snap.ds_id) {
        res.mismatch_flags |= kMismatchDepthStencil;
    }

    // 3. Pass-level viewport
    if (native_snap.has_viewport != pm4_snap.has_viewport ||
        (native_snap.has_viewport &&
         !ViewportEqual(native_snap.last_viewport, pm4_snap.last_viewport, viewport_epsilon))) {
        res.mismatch_flags |= kMismatchViewport;
    }

    // 4. Draw count
    if (native_snap.draw_count != pm4_snap.draw_count) {
        res.mismatch_flags |= kMismatchDrawCount;
    }

    // 5. Per-draw arguments, viewport, and index buffer/type
    const std::uint32_t compare_draws =
        std::min({native_snap.draw_count, pm4_snap.draw_count, kMaxShadowDraws});
    bool recorded_first_draw = false;
    for (std::uint32_t i = 0; i < compare_draws; ++i) {
        const DrawSignature& a = native_snap.draws[i];
        const DrawSignature& b = pm4_snap.draws[i];
        std::uint32_t draw_diff = kMismatchNone;

        if (a.is_indexed != b.is_indexed ||
            a.index_count != b.index_count || a.instance_count != b.instance_count ||
            a.first_index != b.first_index || a.vertex_offset != b.vertex_offset ||
            a.first_instance != b.first_instance) {
            draw_diff |= kMismatchDrawArgs;
        }
        if (!ViewportEqual(a.viewport, b.viewport, viewport_epsilon)) {
            draw_diff |= kMismatchViewport;
        }
        if (a.is_indexed && b.is_indexed) {
            if (a.index_buffer.buffer_id != b.index_buffer.buffer_id ||
                a.index_buffer.offset != b.index_buffer.offset) {
                draw_diff |= kMismatchIndexBuffer;
            }
            if (a.index_buffer.type != b.index_buffer.type) {
                draw_diff |= kMismatchIndexType;
            }
        }

        if (draw_diff != kMismatchNone) {
            if (!recorded_first_draw) {
                res.first_mismatch_draw = i;
                recorded_first_draw = true;
            }
            res.mismatch_flags |= draw_diff;
        }
    }

    if (compare_draws == 0) {
        if (native_snap.last_index_buffer.buffer_id != pm4_snap.last_index_buffer.buffer_id ||
            native_snap.last_index_buffer.offset != pm4_snap.last_index_buffer.offset) {
            res.mismatch_flags |= kMismatchIndexBuffer;
        }
        if (native_snap.last_index_buffer.type != pm4_snap.last_index_buffer.type) {
            res.mismatch_flags |= kMismatchIndexType;
        }
    }

    res.matched = (res.mismatch_flags == kMismatchNone);
    return res;
}

ShadowCompareResult NativePassCore::CompareShadowWithPm4(const PassSnapshot& pm4_snapshot,
                                                         float viewport_epsilon) noexcept {
    ShadowCompareResult res{};
    if (state_ != PassState::Complete || !last_slice_.valid) {
        res.matched = false;
        res.pm4_draws = pm4_snapshot.draw_count;
        res.mismatch_flags = kMismatchDrawCount;
        ++stats_.shadow_passes_mismatched;
        return res;
    }

    PassSnapshot native_snap{};
    if (!ExtractSnapshot(last_slice_, native_snap)) {
        res.matched = false;
        res.pm4_draws = pm4_snapshot.draw_count;
        res.mismatch_flags = kMismatchDrawCount;
        ++stats_.shadow_passes_mismatched;
        return res;
    }

    res = CompareSnapshots(native_snap, pm4_snapshot, viewport_epsilon);
    if (res.matched) {
        ++stats_.shadow_passes_matched;
    } else {
        ++stats_.shadow_passes_mismatched;
    }
    return res;
}

std::uint32_t NativePassCore::AllocateSliceId() noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    return 0u;
#else
    std::uint32_t id = next_auto_slice_id_++;
    if (id == 0u) {
        id = next_auto_slice_id_++;
    }
    return id;
#endif
}

bool NativePassCore::RegisterSlice(std::uint32_t slice_id, const PassSlice& slice) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)slice_id;
    (void)slice;
    return false;
#else
    if (!slice.valid || slice.data == nullptr || slice.bytes == 0) {
        return false;
    }
    RegisteredSliceEntry* free_slot = nullptr;
    for (auto& entry : registered_slices_) {
        if (entry.occupied && entry.slice_id == slice_id) {
            entry.slice = slice;
            return true;
        }
        if (!entry.occupied && free_slot == nullptr) {
            free_slot = &entry;
        }
    }
    if (free_slot == nullptr) {
        return false;
    }
    free_slot->slice_id = slice_id;
    free_slot->slice = slice;
    free_slot->occupied = true;
    return true;
#endif
}

void NativePassCore::UnregisterSlice(std::uint32_t slice_id) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)slice_id;
#else
    for (auto& entry : registered_slices_) {
        if (entry.occupied && entry.slice_id == slice_id) {
            entry.occupied = false;
            entry.slice_id = 0;
            entry.slice = PassSlice{};
            return;
        }
    }
#endif
}

void NativePassCore::ClearRegisteredSlices() noexcept {
#if NATIVE_PASS_CORE_ENABLED
    for (auto& entry : registered_slices_) {
        entry.occupied = false;
        entry.slice_id = 0;
        entry.slice = PassSlice{};
    }
#endif
}

const PassSlice* NativePassCore::FindRegisteredSlice(std::uint32_t slice_id) const noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)slice_id;
    return nullptr;
#else
    for (const auto& entry : registered_slices_) {
        if (entry.occupied && entry.slice_id == slice_id && entry.slice.valid) {
            return &entry.slice;
        }
    }
    return nullptr;
#endif
}

DcbTokenStatus NativePassCore::DispatchDcbToken(std::uint32_t slice_id,
                                                std::uint32_t flags,
                                                INativePassBackend* backend) noexcept {
#if !NATIVE_PASS_CORE_ENABLED
    (void)slice_id;
    (void)flags;
    (void)backend;
    return DcbTokenStatus::Disabled;
#else
    const bool is_ping = (flags & kTokenFlagPing) != 0u;
    const bool is_exec = (flags & kTokenFlagExec) != 0u;
    if (!is_ping && !is_exec) {
        ++token_stats_.tok_bad;
        return DcbTokenStatus::Ignored;
    }
    if (is_ping && !is_exec) {
        ++token_stats_.tok_cons;
        return DcbTokenStatus::PingAck;
    }

    const PassSlice* slice = FindRegisteredSlice(slice_id);
    if (slice == nullptr || !slice->valid || backend == nullptr) {
        ++token_stats_.tok_bad;
        RecordFallback(FallbackReason::ProtocolError, slice_id);
        return DcbTokenStatus::BadSlice;
    }

    if (mode_ != HostListMode::Active) {
        ++token_stats_.tok_bad;
        RecordFallback(FallbackReason::ModeOff, slice_id);
        return DcbTokenStatus::BadSlice;
    }

    last_slice_ = *slice;
    state_ = PassState::Complete;
    const PassCommitStatus status = ExecutePass(*backend);
    if (status != PassCommitStatus::ExecutedNative) {
        ++token_stats_.tok_bad;
        return DcbTokenStatus::BackendRejected;
    }

    ++token_stats_.tok_cons;
    ++token_stats_.tok_exec;
    return DcbTokenStatus::Executed;
#endif
}

}  // namespace native_pass

extern "C" int native_pass_core_record_p2_slice(void* core_handle,
                                                std::uint32_t requested_slice_id,
                                                const NativePassP2SliceDescC* desc,
                                                std::uint32_t* out_slice_id,
                                                std::uint32_t* out_draws_ok,
                                                std::uint32_t* out_draws_rej) noexcept {
    if (out_slice_id != nullptr) {
        *out_slice_id = 0u;
    }
    if (out_draws_ok != nullptr) {
        *out_draws_ok = 0u;
    }
    if (out_draws_rej != nullptr) {
        *out_draws_rej = 0u;
    }
#if !NATIVE_PASS_CORE_ENABLED
    (void)core_handle;
    (void)requested_slice_id;
    if (out_draws_rej != nullptr && desc != nullptr) {
        *out_draws_rej = desc->draw_count;
    }
    return 0;
#else
    if (core_handle == nullptr || desc == nullptr) {
        if (out_draws_rej != nullptr && desc != nullptr) {
            *out_draws_rej = desc->draw_count;
        }
        return 0;
    }
    if (desc->ds_id == 0u || desc->width == 0u || desc->height == 0u ||
        desc->draw_count == 0u || desc->draws == nullptr) {
        if (out_draws_rej != nullptr) {
            *out_draws_rej = (desc->draw_count > 0u) ? desc->draw_count : 1u;
        }
        return 0;
    }

    auto* core = static_cast<native_pass::NativePassCore*>(core_handle);
    native_pass::BeginPassCmd bp{};
    bp.pass_id = desc->pass_id;
    bp.rt_count = 0u;
    bp.ds_id = desc->ds_id;
    bp.render_area = native_pass::Rect2D{0, 0, desc->width, desc->height};
    bp.clear_mask = desc->clear_mask;

    if (!core->BeginPass(bp)) {
        if (out_draws_rej != nullptr) {
            *out_draws_rej = desc->draw_count;
        }
        return 0;
    }

    native_pass::SetViewportCmd vp{};
    vp.viewport = native_pass::Viewport{
        0.0f, 0.0f, static_cast<float>(desc->width), static_cast<float>(desc->height), 0.0f, 1.0f};
    native_pass::SetScissorCmd sc{};
    sc.scissor = native_pass::Rect2D{0, 0, desc->width, desc->height};
    if (!core->SetViewport(vp) || !core->SetScissor(sc)) {
        core->AbortPass(native_pass::FallbackReason::ArenaOverflow, 0u);
        if (out_draws_rej != nullptr) {
            *out_draws_rej = desc->draw_count;
        }
        return 0;
    }

    std::uint32_t draws_ok = 0u;
    std::uint32_t draws_rej = 0u;
    std::uint64_t last_pipe = 0u;
    bool has_pipe = false;
    std::uint64_t last_vb0 = 0u;
    std::uint32_t last_vb0_off = 0u;
    std::uint32_t last_vb0_stride = 0u;
    std::uint64_t last_ib = 0u;
    std::uint32_t last_ib_off = 0u;
    std::uint32_t last_itype = 0u;
    bool has_bufs = false;

    for (std::uint32_t i = 0u; i < desc->draw_count; ++i) {
        const NativePassP2DrawC& d = desc->draws[i];
        if (d.index_count == 0u || d.instance_count == 0u || d.ib_id == 0u ||
            (d.index_type != 1u && d.index_type != 2u)) {
            ++draws_rej;
            core->AbortPass(native_pass::FallbackReason::ProtocolError, i);
            if (out_draws_ok != nullptr) {
                *out_draws_ok = draws_ok;
            }
            if (out_draws_rej != nullptr) {
                *out_draws_rej = draws_rej;
            }
            return 0;
        }

        if (d.pipeline_id != 0u && (!has_pipe || d.pipeline_id != last_pipe)) {
            native_pass::SetPipelineCmd pcmd{};
            pcmd.pipeline_id = d.pipeline_id;
            pcmd.topology = 3u;  // TriangleList
            pcmd.state_flags = 0u;
            if (!core->SetPipeline(pcmd)) {
                ++draws_rej;
                if (out_draws_ok != nullptr) {
                    *out_draws_ok = draws_ok;
                }
                if (out_draws_rej != nullptr) {
                    *out_draws_rej = draws_rej;
                }
                return 0;
            }
            last_pipe = d.pipeline_id;
            has_pipe = true;
        }

        if (!has_bufs || d.vb0_id != last_vb0 || d.vb0_offset != last_vb0_off ||
            d.vb0_stride != last_vb0_stride || d.ib_id != last_ib ||
            d.ib_offset != last_ib_off || d.index_type != last_itype) {
            native_pass::SetBuffersCmd bcmd{};
            if (d.vb0_id != 0u) {
                bcmd.vertex_buffer_count = 1u;
                bcmd.vertex_buffers[0].buffer_id = d.vb0_id;
                bcmd.vertex_buffers[0].offset = d.vb0_offset;
                bcmd.vertex_buffers[0].stride = d.vb0_stride;
            } else {
                bcmd.vertex_buffer_count = 0u;
            }
            bcmd.index_buffer.buffer_id = d.ib_id;
            bcmd.index_buffer.offset = d.ib_offset;
            bcmd.index_buffer.type = (d.index_type == 1u)
                ? native_pass::IndexType::UInt16
                : native_pass::IndexType::UInt32;
            if (!core->SetBuffers(bcmd)) {
                ++draws_rej;
                if (out_draws_ok != nullptr) {
                    *out_draws_ok = draws_ok;
                }
                if (out_draws_rej != nullptr) {
                    *out_draws_rej = draws_rej;
                }
                return 0;
            }
            last_vb0 = d.vb0_id;
            last_vb0_off = d.vb0_offset;
            last_vb0_stride = d.vb0_stride;
            last_ib = d.ib_id;
            last_ib_off = d.ib_offset;
            last_itype = d.index_type;
            has_bufs = true;
        }

        native_pass::DrawIndexedCmd dcmd{};
        dcmd.index_count = d.index_count;
        dcmd.instance_count = d.instance_count;
        dcmd.first_index = d.first_index;
        dcmd.vertex_offset = d.vertex_offset;
        dcmd.first_instance = d.first_instance;
        dcmd.reserved = 0u;
        if (!core->DrawIndexed(dcmd)) {
            ++draws_rej;
            if (out_draws_ok != nullptr) {
                *out_draws_ok = draws_ok;
            }
            if (out_draws_rej != nullptr) {
                *out_draws_rej = draws_rej;
            }
            return 0;
        }
        ++draws_ok;
    }

    native_pass::EndPassCmd ep{};
    ep.pass_id = desc->pass_id;
    if (!core->EndPass(ep)) {
        if (out_draws_ok != nullptr) {
            *out_draws_ok = draws_ok;
        }
        if (out_draws_rej != nullptr) {
            *out_draws_rej = 1u;
        }
        return 0;
    }

    const std::uint32_t slice_id =
        (requested_slice_id != 0u) ? requested_slice_id : core->AllocateSliceId();
    if (!core->RegisterSlice(slice_id, core->LastPassSlice())) {
        core->AbortPass(native_pass::FallbackReason::ArenaOverflow, slice_id);
        if (out_draws_ok != nullptr) {
            *out_draws_ok = draws_ok;
        }
        if (out_draws_rej != nullptr) {
            *out_draws_rej = 1u;
        }
        return 0;
    }

    if (out_slice_id != nullptr) {
        *out_slice_id = slice_id;
    }
    if (out_draws_ok != nullptr) {
        *out_draws_ok = draws_ok;
    }
    if (out_draws_rej != nullptr) {
        *out_draws_rej = 0u;
    }
    return 1;
#endif
}
