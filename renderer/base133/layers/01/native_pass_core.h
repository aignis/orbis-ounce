// Generic PS4 -> Switch 2 Native Pass Command Core (L1)
//
// Independent of UE3/ME1 game-specific layers and removable at compile time
// via -DNATIVE_PASS_CORE_ENABLED=0 (no permanent layer in the active path).
//
// Attribution & License Notice (Decision #849):
// The recorded host command-list mode pattern (HOST_LISTS=0 Off / 1 Active /
// 2 Shadow-Compare) and 8-byte-aligned tagged command-stream encoding are
// adapted from droogie/bbhost (https://github.com/droogie/bbhost,
// docs/rendering.md, src/host/recorder.cpp, src/host/stream_ops.h),
// licensed under the GNU General Public License v3.0 (GPL-3.0).
// Adapted here as a single-threaded, double-buffered pass arena without extra
// recorder/submitter threads and with atomic whole-pass PM4 fallback.

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#ifndef NATIVE_PASS_CORE_ENABLED
#define NATIVE_PASS_CORE_ENABLED 1
#endif

namespace native_pass {

inline constexpr bool kCompiledEnabled = (NATIVE_PASS_CORE_ENABLED != 0);
inline constexpr std::uint32_t kArenaBufferCount = 2;  // Double-buffered (ping-pong)
inline constexpr std::uint32_t kMaxColorTargets = 8;
inline constexpr std::uint32_t kMaxVertexBuffers = 4;
inline constexpr std::uint32_t kMaxShadowDraws = 256;
inline constexpr std::uint32_t kDcbTokenMagic = 0x4E504153u;  // 'NPAS'
inline constexpr std::uint32_t kTokenFlagPing = 1u;
inline constexpr std::uint32_t kTokenFlagExec = 2u;
inline constexpr std::uint32_t kMaxRegisteredSlices = 64u;

enum class DcbTokenStatus : std::uint8_t {
    Ignored = 0,
    PingAck = 1,
    Executed = 2,
    BadSlice = 3,
    BackendRejected = 4,
    Disabled = 5,
};

struct DcbTokenStats {
    std::uint64_t tok_cons = 0;
    std::uint64_t tok_exec = 0;
    std::uint64_t tok_bad = 0;
};

// Mirrors bbhost HOST_LISTS modes without spawning background threads.
enum class HostListMode : std::uint8_t {
    Off = 0,            // Walk PM4 only
    Active = 1,         // Replay validated native pass directly to backend; fallback on abort
    ShadowCompare = 2,  // Record native pass and validate against PM4 snapshot (HOST_LISTS=2)
};

enum class IndexType : std::uint8_t {
    None = 0,
    UInt16 = 1,
    UInt32 = 2,
};

enum class PassState : std::uint8_t {
    Idle = 0,
    Recording = 1,
    Complete = 2,
    AbortedFallback = 3,
    ExecutedNative = 4,
};

enum class FallbackReason : std::uint8_t {
    None = 0,
    ModeOff = 1,
    UnsupportedOp = 2,
    ArenaOverflow = 3,
    ProtocolError = 4,
    BackendRejected = 5,
    ShadowMismatch = 6,
    CompileDisabled = 7,
    Count
};

enum class PassCommitStatus : std::uint8_t {
    ExecutedNative = 0,
    ShadowMatched = 1,
    ShadowMismatched = 2,
    FallbackToPm4 = 3,
};

// 8-byte aligned stream record header (pattern from bbhost src/host/stream_ops.h).
enum class Op : std::uint16_t {
    BeginPass = 1,
    SetPipeline = 2,
    SetViewport = 3,
    SetScissor = 4,
    SetBuffers = 5,
    DrawIndexed = 6,
    EndPass = 7,
    Draw = 8,
};

struct alignas(8) RecordHeader {
    Op kind;
    std::uint16_t flags;
    std::uint32_t bytes;  // Total record size including header, multiple of 8
};
static_assert(sizeof(RecordHeader) == 8, "RecordHeader must be 8 bytes");

struct Rect2D {
    std::int32_t x = 0;
    std::int32_t y = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

struct Viewport {
    float x = 0.0f;
    float y = 0.0f;
    float width = 0.0f;
    float height = 0.0f;
    float min_depth = 0.0f;
    float max_depth = 1.0f;
};

struct VertexBufferBinding {
    std::uint64_t buffer_id = 0;
    std::uint32_t offset = 0;
    std::uint32_t stride = 0;
};

struct IndexBufferBinding {
    std::uint64_t buffer_id = 0;
    std::uint32_t offset = 0;
    IndexType type = IndexType::None;
    std::uint8_t pad[3] = {0, 0, 0};
};

struct BeginPassCmd {
    std::uint64_t pass_id = 0;
    std::array<std::uint64_t, kMaxColorTargets> rt_ids{};
    std::uint64_t ds_id = 0;
    Rect2D render_area{};
    std::uint32_t rt_count = 0;
    std::uint32_t clear_mask = 0;
};

struct SetPipelineCmd {
    std::uint64_t pipeline_id = 0;
    std::uint32_t topology = 0;
    std::uint32_t state_flags = 0;
};

struct SetViewportCmd {
    Viewport viewport{};
};

struct SetScissorCmd {
    Rect2D scissor{};
};

struct SetBuffersCmd {
    std::array<VertexBufferBinding, kMaxVertexBuffers> vertex_buffers{};
    std::uint32_t vertex_buffer_count = 0;
    std::uint32_t reserved = 0;
    IndexBufferBinding index_buffer{};
};

struct DrawIndexedCmd {
    std::uint32_t index_count = 0;
    std::uint32_t instance_count = 1;
    std::uint32_t first_index = 0;
    std::int32_t vertex_offset = 0;
    std::uint32_t first_instance = 0;
    std::uint32_t reserved = 0;
};

struct DrawCmd {
    std::uint32_t vertex_count = 0;
    std::uint32_t instance_count = 1;
    std::uint32_t first_vertex = 0;
    std::uint32_t first_instance = 0;
};

struct EndPassCmd {
    std::uint64_t pass_id = 0;
};

// Contiguous slice inside one of the two arena buffers representing a complete pass.
struct PassSlice {
    const std::uint8_t* data = nullptr;
    std::uint32_t bytes = 0;
    std::uint32_t command_count = 0;
    std::uint32_t draw_count = 0;
    std::uint8_t buffer_index = 0;
    bool valid = false;
};

// Shadow comparison against PM4 pass observations.
enum ShadowMismatchBits : std::uint32_t {
    kMismatchNone = 0u,
    kMismatchDrawCount = 1u << 0,
    kMismatchRenderTarget = 1u << 1,
    kMismatchDepthStencil = 1u << 2,
    kMismatchViewport = 1u << 3,
    kMismatchIndexBuffer = 1u << 4,
    kMismatchIndexType = 1u << 5,
    kMismatchDrawArgs = 1u << 6,
};

struct DrawSignature {
    std::uint32_t index_count = 0;
    std::uint32_t instance_count = 0;
    std::uint32_t first_index = 0;
    std::int32_t vertex_offset = 0;
    std::uint32_t first_instance = 0;
    Viewport viewport{};
    IndexBufferBinding index_buffer{};
    bool is_indexed = true;
};

struct PassSnapshot {
    std::uint64_t pass_id = 0;
    std::array<std::uint64_t, kMaxColorTargets> rt_ids{};
    std::uint32_t rt_count = 0;
    std::uint64_t ds_id = 0;
    Viewport last_viewport{};
    bool has_viewport = false;
    IndexBufferBinding last_index_buffer{};
    std::uint32_t draw_count = 0;
    std::array<DrawSignature, kMaxShadowDraws> draws{};
};

struct ShadowCompareResult {
    bool matched = false;
    std::uint32_t mismatch_flags = kMismatchNone;
    std::uint32_t first_mismatch_draw = 0;
    std::uint32_t native_draws = 0;
    std::uint32_t pm4_draws = 0;
};

struct CoreStats {
    std::uint64_t passes_started = 0;
    std::uint64_t passes_executed_native = 0;
    std::uint64_t passes_fallback_pm4 = 0;
    std::uint64_t draws_executed_native = 0;
    std::uint64_t shadow_passes_matched = 0;
    std::uint64_t shadow_passes_mismatched = 0;
    std::uint64_t buffer_swaps = 0;
    std::array<std::uint64_t, static_cast<std::size_t>(FallbackReason::Count)> fallback_by_reason{};
};

// Backend interface for active replay (tests use a mock; Switch Vulkan adapter implements directly).
class INativePassBackend {
public:
    virtual ~INativePassBackend() = default;
    virtual bool OnBeginPass(const BeginPassCmd& cmd) = 0;
    virtual bool OnSetPipeline(const SetPipelineCmd& cmd) = 0;
    virtual bool OnSetViewport(const SetViewportCmd& cmd) = 0;
    virtual bool OnSetScissor(const SetScissorCmd& cmd) = 0;
    virtual bool OnSetBuffers(const SetBuffersCmd& cmd) = 0;
    virtual bool OnDrawIndexed(const DrawIndexedCmd& cmd) = 0;
    virtual bool OnDraw(const DrawCmd& cmd) = 0;
    virtual bool OnEndPass(const EndPassCmd& cmd) = 0;
};

// Double-buffered linear command arena (no per-pass heap allocation, no extra threads).
class DoubleBufferedArena {
public:
    explicit DoubleBufferedArena(std::uint32_t capacity_per_buffer_bytes = 64 * 1024);
    ~DoubleBufferedArena();

    DoubleBufferedArena(const DoubleBufferedArena&) = delete;
    DoubleBufferedArena& operator=(const DoubleBufferedArena&) = delete;

    void SwapBuffers();
    void ResetCurrentBuffer();

    std::uint8_t CurrentBufferIndex() const noexcept { return current_buffer_; }
    std::uint32_t CapacityBytes() const noexcept { return capacity_; }
    std::uint32_t UsedBytes() const noexcept { return write_offset_[current_buffer_]; }
    std::uint32_t UsedBytes(std::uint8_t idx) const noexcept { return write_offset_[idx & 1u]; }

    // Begins a transactional range; RollbackTo() restores cursor atomically on abort.
    std::uint32_t Mark() const noexcept { return write_offset_[current_buffer_]; }
    void RollbackTo(std::uint32_t mark) noexcept;

    bool AppendRecord(Op op, const void* payload, std::uint32_t payload_bytes, std::uint16_t flags = 0) noexcept;
    const std::uint8_t* DataAt(std::uint8_t buffer_index, std::uint32_t offset) const noexcept;

private:
    std::uint8_t* buffers_[kArenaBufferCount] = {nullptr, nullptr};
    std::uint32_t write_offset_[kArenaBufferCount] = {0, 0};
    std::uint32_t capacity_ = 0;
    std::uint8_t current_buffer_ = 0;
};

// Core recorder, shadow comparator, and atomic per-pass fallback state machine.
class NativePassCore {
public:
    explicit NativePassCore(HostListMode mode = HostListMode::Off,
                            std::uint32_t arena_bytes_per_buffer = 64 * 1024);

    void SetMode(HostListMode mode) noexcept { mode_ = mode; }
    HostListMode Mode() const noexcept { return mode_; }

    // Frame/submission boundary: swaps double-buffered arena (HOST_LISTS=2 ping-pong).
    void SwapFrameBuffers() noexcept;

    // Pass recording API (single-threaded, atomic per pass).
    bool BeginPass(const BeginPassCmd& cmd) noexcept;
    bool SetPipeline(const SetPipelineCmd& cmd) noexcept;
    bool SetViewport(const SetViewportCmd& cmd) noexcept;
    bool SetScissor(const SetScissorCmd& cmd) noexcept;
    bool SetBuffers(const SetBuffersCmd& cmd) noexcept;
    bool DrawIndexed(const DrawIndexedCmd& cmd) noexcept;
    bool Draw(const DrawCmd& cmd) noexcept;
    bool EndPass(const EndPassCmd& cmd) noexcept;

    // Marks current pass unsupported -> aborts entire pass atomically to PM4 fallback.
    void AbortPass(FallbackReason reason, std::uint32_t detail_code = 0) noexcept;

    // Executes a completed pass on the backend (Active mode) or returns fallback status.
    // Atomic guarantee: if state != Complete, zero backend calls are made.
    PassCommitStatus ExecutePass(INativePassBackend& backend) noexcept;

    // Shadow-compares the last completed pass against a PM4 observation snapshot.
    ShadowCompareResult CompareShadowWithPm4(const PassSnapshot& pm4_snapshot,
                                             float viewport_epsilon = 1e-4f) noexcept;

    // Extracts a PassSnapshot directly from any valid PassSlice.
    static bool ExtractSnapshot(const PassSlice& slice, PassSnapshot& out_snapshot) noexcept;

    // Pure comparator between two PassSnapshots (reusable offline or in ShadowCompare mode).
    static ShadowCompareResult CompareSnapshots(const PassSnapshot& native_snap,
                                                const PassSnapshot& pm4_snap,
                                                float viewport_epsilon = 1e-4f) noexcept;

    // Replays a validated PassSlice to any backend without retaining state.
    static bool ReplaySlice(const PassSlice& slice, INativePassBackend& backend) noexcept;

    // Slice registry and PM4 IT_NOP escape token dispatcher.
    std::uint32_t AllocateSliceId() noexcept;
    bool RegisterSlice(std::uint32_t slice_id, const PassSlice& slice) noexcept;
    void UnregisterSlice(std::uint32_t slice_id) noexcept;
    void ClearRegisteredSlices() noexcept;
    const PassSlice* FindRegisteredSlice(std::uint32_t slice_id) const noexcept;
    DcbTokenStatus DispatchDcbToken(std::uint32_t slice_id,
                                    std::uint32_t flags,
                                    INativePassBackend* backend) noexcept;
    const DcbTokenStats& TokenStats() const noexcept { return token_stats_; }
    void ResetTokenStats() noexcept { token_stats_ = DcbTokenStats{}; }

    PassState State() const noexcept { return state_; }
    FallbackReason LastFallbackReason() const noexcept { return last_fallback_reason_; }
    std::uint32_t LastFallbackDetail() const noexcept { return last_fallback_detail_; }
    const PassSlice& LastPassSlice() const noexcept { return last_slice_; }
    const DoubleBufferedArena& Arena() const noexcept { return arena_; }
    const CoreStats& Stats() const noexcept { return stats_; }
    void ResetStats() noexcept { stats_ = CoreStats{}; }

private:
    bool RecordCommand(Op op, const void* payload, std::uint32_t payload_bytes) noexcept;
    void RecordFallback(FallbackReason reason, std::uint32_t detail_code) noexcept;

    DoubleBufferedArena arena_;
    HostListMode mode_ = HostListMode::Off;
    PassState state_ = PassState::Idle;
    FallbackReason last_fallback_reason_ = FallbackReason::None;
    std::uint32_t last_fallback_detail_ = 0;

    std::uint64_t active_pass_id_ = 0;
    std::uint32_t pass_start_mark_ = 0;
    std::uint32_t pass_cmd_count_ = 0;
    std::uint32_t pass_draw_count_ = 0;
    PassSlice last_slice_{};
    CoreStats stats_{};

    struct RegisteredSliceEntry {
        std::uint32_t slice_id = 0;
        bool occupied = false;
        PassSlice slice{};
    };
    std::array<RegisteredSliceEntry, kMaxRegisteredSlices> registered_slices_{};
    std::uint32_t next_auto_slice_id_ = 1u;
    DcbTokenStats token_stats_{};
};

}  // namespace native_pass

// Pure-C ABI for recording a multi-draw Pass #2 (depth-only) slice into
// NativePassCore's slice registry.
extern "C" {

typedef struct NativePassP2DrawC {
    std::uint64_t pipeline_id;
    std::uint64_t vb0_id;
    std::uint32_t vb0_offset;
    std::uint32_t vb0_stride;
    std::uint64_t ib_id;
    std::uint32_t ib_offset;
    std::uint32_t index_type;      // 1 = UInt16, 2 = UInt32
    std::uint32_t index_count;
    std::uint32_t instance_count;
    std::uint32_t first_index;
    std::int32_t vertex_offset;
    std::uint32_t first_instance;
} NativePassP2DrawC;

typedef struct NativePassP2SliceDescC {
    std::uint64_t pass_id;
    std::uint64_t ds_id;
    std::uint32_t width;
    std::uint32_t height;
    std::uint32_t clear_mask;
    std::uint32_t draw_count;
    const NativePassP2DrawC* draws;
} NativePassP2SliceDescC;

// Records BeginPass (rt_count=0, ds_id!=0) + N DrawIndexed + EndPass into
// core_handle and registers the slice under requested_slice_id (or an
// auto-allocated non-zero ID when requested_slice_id == 0).
// Returns 1 on success, 0 on any validation/arena/registry failure (atomic rollback).
int native_pass_core_record_p2_slice(void* core_handle,
                                     std::uint32_t requested_slice_id,
                                     const NativePassP2SliceDescC* desc,
                                     std::uint32_t* out_slice_id,
                                     std::uint32_t* out_draws_ok,
                                     std::uint32_t* out_draws_rej) noexcept;

}  // extern "C"
