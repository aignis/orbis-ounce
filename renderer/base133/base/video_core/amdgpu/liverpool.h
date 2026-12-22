// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <condition_variable>
#include <coroutine>
#include <exception>
#include <functional>
#include <mutex>
#include <semaphore>
#include <span>
#include <thread>
#include <vector>
#include <utility>
#include <queue>
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
#include <array>
#include <type_traits>
#endif

#include "common/assert.h"
#include "common/slot_vector.h"
#include "common/types.h"
#include "common/unique_function.h"
#include "video_core/amdgpu/cb_db_extent.h"
#include "video_core/amdgpu/regs.h"

namespace Vulkan {
class Rasterizer;
}

namespace Libraries::VideoOut {
struct VideoOutPort;
}

namespace AmdGpu {

struct Liverpool {
    static constexpr u32 GfxQueueId = 0u;
    static constexpr u32 NumGfxRings = 1u;     // actually 2, but HP is reserved by system software
    static constexpr u32 NumComputePipes = 7u; // actually 8, but #7 is reserved by system software
    static constexpr u32 NumQueuesPerPipe = 8u;
    static constexpr u32 NumComputeRings = NumComputePipes * NumQueuesPerPipe;
    static constexpr u32 NumTotalQueues = NumGfxRings + NumComputeRings;
    static_assert(NumTotalQueues < 64u); // need to fit into u64 bitmap for ffs

    enum ContextRegs : u32 {
        DbZInfo = 0xA010,
        CbColor0Base = 0xA318,
        CbColor1Base = 0xA327,
        CbColor2Base = 0xA336,
        CbColor3Base = 0xA345,
        CbColor4Base = 0xA354,
        CbColor5Base = 0xA363,
        CbColor6Base = 0xA372,
        CbColor7Base = 0xA381,
        CbColor0Cmask = 0xA31F,
        CbColor1Cmask = 0xA32E,
        CbColor2Cmask = 0xA33D,
        CbColor3Cmask = 0xA34C,
        CbColor4Cmask = 0xA35B,
        CbColor5Cmask = 0xA36A,
        CbColor6Cmask = 0xA379,
        CbColor7Cmask = 0xA388,
    };

    Regs regs{};
    std::array<CbDbExtent, NUM_COLOR_BUFFERS> last_cb_extent{};
    CbDbExtent last_db_extent{};

public:
    explicit Liverpool();
    ~Liverpool();

    bool IsOnGpuThread() const noexcept { return std::this_thread::get_id() == process_thread.get_id(); }
    void SubmitGfx(std::span<const u32> dcb, std::span<const u32> ccb);
    void SubmitAsc(u32 gnm_vqid, std::span<const u32> acb);

    using CmdBuffer = std::pair<std::span<const u32>, std::span<const u32>>;
    // All spans are caller-owned through the returned FIFO CP ticket. No PM4 copy.
    // published is set before any consumer can run; exceptions after it becomes true
    // require retaining the entire owner until CP teardown (no rollback of live tasks).
    u64 SubmitOwnedGfx(std::span<const CmdBuffer> buffers, bool& published);
    u64 SubmitDone();
    u64 SubmitFifoTask(std::function<void()> fn);
    // FIFO work without a CP ticket: it runs on the CP thread before anything submitted later and
    // does not end a submission (no flush, no completion to wait for). The caller never blocks.
    void SubmitFifoPrologue(std::function<void()> fn);
    bool IsSubmitComplete(u64 ticket) const noexcept {
        std::scoped_lock lk{submit_mutex};
        return cp_submit_completed >= ticket;
    }
    bool WaitSubmitTicket(u64 ticket) noexcept {
        std::unique_lock lk{submit_mutex};
        submit_cv.wait(lk, [this, ticket] { return cp_stopped || cp_submit_completed >= ticket; });
        return cp_submit_completed >= ticket;
    }
    void WaitGpuIdle() noexcept {
        std::unique_lock lk{submit_mutex};
#ifdef T8_DRAIN_LEGACY_WAIT
        submit_cv.wait(lk, [this] { return num_submits == 0; });
#else
        submit_cv.wait(lk, [this] { return cp_stopped || (num_submits == 0 && num_commands == 0 && !submit_done && !cp_processing); });
#endif
    }

    bool IsGpuIdle() const {
        std::scoped_lock lk{submit_mutex};
        return num_submits == 0 && num_commands == 0 && !submit_done && !cp_processing;
    }
    void DrainCommands() {
        if (num_commands != 0) {
            ProcessCommands();
        }
    }
#ifdef T8_DRAIN_TEST
    void CancelAndWaitForTest() {
        SubmitDone();
        process_thread.request_stop();
        submit_cv.notify_all();
        WaitGpuIdle();
        std::unique_lock lk{submit_mutex};
        submit_cv.wait(lk,[this]{return cp_stopped;});
    }
    bool DrainEarlyForTest() const {
        std::scoped_lock lk{submit_mutex};
        return cp_processing || submit_done || num_submits != 0 || num_commands != 0;
    }
#endif

    void SetVoPort(Libraries::VideoOut::VideoOutPort* port) {
        vo_port = port;
    }

    void BindRasterizer(Vulkan::Rasterizer* rasterizer_) {
        rasterizer = rasterizer_;
    }

    Vulkan::Rasterizer* GetRasterizer() const noexcept {
        return rasterizer;
    }

    RegDirty& PipeDirty() noexcept {
        return pipe_dirty;
    }

    bool IsCpThread() const { return std::this_thread::get_id() == gpu_id; }
    template <bool wait_done = false>
    void SendCommand(auto&& func) {
        if (std::this_thread::get_id() == gpu_id) {
            return func();
        }
        if constexpr (wait_done) {
            std::binary_semaphore sem{0};
            {
                std::scoped_lock lk{submit_mutex};
                command_queue.emplace([&sem, &func] {
                    func();
                    sem.release();
                });
                ++num_commands;
                submit_cv.notify_all();
            }
            sem.acquire();
        } else {
            std::scoped_lock lk{submit_mutex};
            command_queue.emplace(std::move(func));
            ++num_commands;
            submit_cv.notify_all();
        }
    }

    void ReserveCopyBufferSpace() {
        GpuQueue& gfx_queue = mapped_queues[GfxQueueId];
        std::scoped_lock lk(gfx_queue.m_access);
        constexpr size_t GfxReservedSize = 2_MB >> 2;
        gfx_queue.ccb_buffer.reserve(GfxReservedSize);
        gfx_queue.dcb_buffer.reserve(GfxReservedSize);
    }

    inline ComputeProgram& GetCsRegs() {
        return mapped_queues[curr_qid].cs_state;
    }

    [[nodiscard]] u64 GetGraphicsPipelineGen() const noexcept {
        return graphics_pipeline_gen;
    }

    void MarkGraphicsPipelineDirty() noexcept {
        ++graphics_pipeline_gen;
    }

    [[nodiscard]] u64 GetRenderTargetGen() const noexcept {
        return render_target_gen;
    }

    void MarkRenderTargetDirty() noexcept {
        ++render_target_gen;
    }

    void OnPm4ClearState() {
        regs.SetDefaults();
        MarkGraphicsPipelineDirty();
        MarkRenderTargetDirty();
    }

    void OnPm4SetContextReg(u32 reg_offset, u32 num_words) noexcept {
        const u32 reg_addr = Regs::ContextRegWordOffset + reg_offset;
        if (Regs::ContextRegAffectsGraphicsPipeline(reg_addr, num_words)) {
            MarkGraphicsPipelineDirty();
        }
        if (Regs::ContextRegAffectsRenderTarget(reg_addr, num_words)) {
            MarkRenderTargetDirty();
        }
    }

    void OnPm4SetShReg(u32 reg_offset, u32 num_words) noexcept {
        if (num_words > 0 && !(reg_offset >= 0x200 &&
                               reg_offset <= (0x200 + sizeof(ComputeProgram) / 4))) {
            MarkGraphicsPipelineDirty();
        }
    }

    void OnPm4SetUconfigReg(u32 reg_offset, u32 num_words) noexcept {
        if (Regs::UconfigRegAffectsGraphicsPipeline(Regs::UconfigRegWordOffset + reg_offset,
                                                  num_words)) {
            MarkGraphicsPipelineDirty();
        }
    }

    struct AscQueueInfo {
        static constexpr size_t Pm4BufferSize = 1024;
        VAddr map_addr;
        u32* read_addr;
        u32 ring_size_dw;
        u32 pipe_id;
        std::array<u32, Pm4BufferSize> tmp_packet;
        u32 tmp_dwords;
    };
    Common::SlotVector<AscQueueInfo> asc_queues{};

private:
    struct Task {
        struct promise_type {
            u64 completion_ticket{};
            auto get_return_object() {
                Task task{};
                task.handle = std::coroutine_handle<promise_type>::from_promise(*this);
                return task;
            }
            static constexpr std::suspend_always initial_suspend() noexcept {
                // We want the task to be suspended at start
                return {};
            }
            static constexpr std::suspend_always final_suspend() noexcept {
                return {};
            }
            void unhandled_exception() {
                try {
                    std::rethrow_exception(std::current_exception());
                } catch (const std::exception& e) {
                    UNREACHABLE_MSG("Unhandled exception: {}", e.what());
                }
            }
            void return_void() {}
            struct empty {};
            std::suspend_always yield_value(empty&&) {
                return {};
            }
        };

        using Handle = std::coroutine_handle<promise_type>;
        Handle handle{};
        Task() = default;
        Task(const Task&) = delete;
        Task& operator=(const Task&) = delete;
        Task(Task&& other) noexcept : handle(other.Detach()) {}
        Task& operator=(Task&& other) noexcept { if(this!=&other){Reset();handle=other.Detach();}return *this; }
        ~Task(){Reset();}
        Handle Detach() noexcept { return std::exchange(handle,{}); }
        void Reset() noexcept { if(handle){handle.destroy();handle={};} }
    };

    Task ProcessSubmitDone();
    Task ProcessFifoTask(std::function<void()> fn);
    CmdBuffer CopyCmdBuffers(std::span<const u32> dcb, std::span<const u32> ccb);
    Task ProcessGraphics(std::span<const u32> dcb, std::span<const u32> ccb);
    Task ProcessCeUpdate(std::span<const u32> ccb);
    template <bool is_indirect = false>
    Task ProcessCompute(std::span<const u32> acb, u32 vqid);

    void ProcessCommands();
    void Process(std::stop_token stoken);

    struct GpuQueue {
        std::mutex m_access{};
        std::atomic<u32> dcb_buffer_offset;
        std::atomic<u32> ccb_buffer_offset;
        std::vector<u32> dcb_buffer;
        std::vector<u32> ccb_buffer;
        std::queue<Task::Handle> submits{};
        ComputeProgram cs_state{};
    };
    std::array<GpuQueue, NumTotalQueues> mapped_queues{};
    std::atomic<u32> num_mapped_queues{1u}; // GFX is always available

    VAddr indirect_args_addr{};
    u32 num_counter_pairs{};
    u64 pixel_counter{};

    struct ConstantEngine {
        void Reset() {
            ce_count = 0;
            de_count = 0;
            ce_compare_count = 0;
        }

        [[nodiscard]] u32 Diff() const {
            ASSERT_MSG(ce_count >= de_count, "DE counter is ahead of CE");
            return ce_count - de_count;
        }

        u32 ce_compare_count{};
        u32 ce_count{};
        u32 de_count{};
        static std::array<u8, 48_KB> constants_heap;
    } cblock{};

    Vulkan::Rasterizer* rasterizer{};
    Libraries::VideoOut::VideoOutPort* vo_port{};
    std::jthread process_thread{};
    std::atomic<u32> num_submits{};
    std::atomic<u32> num_commands{};
    std::atomic<bool> submit_done{};
    mutable std::mutex submit_mutex;
    std::condition_variable_any submit_cv;
    std::queue<Common::UniqueFunction<void>> command_queue{};
    std::thread::id gpu_id;
    s32 curr_qid{-1};
    // Completion state is protected by submit_mutex; appended to preserve prior field offsets.
    u64 cp_submit_requested{}, cp_submit_completed{};
    bool cp_processing{}, cp_stopped{};
    u64 graphics_pipeline_gen{1};
    u64 render_target_gen{1};
    RegDirty pipe_dirty{};
#if defined(T8_DRAW_PIPE) && defined(T8_DRAW_PIPE_EOS)
    struct PendingEosFence {
        VAddr addr{};
        u64 pkt{};
    };
    std::array<PendingEosFence, 64> pending_eos_fences{};
    u32 pending_eos_count{};
    bool pending_eos_overflow{};
    u64 last_eos_pkt{};

    void NotePendingFence(VAddr addr, u64 pkt);
    void WaitPendingFenceFor(VAddr addr, u32 opcode);
    void ClearPendingEosFences() noexcept {
        pending_eos_count = 0;
        pending_eos_overflow = false;
        last_eos_pkt = 0;
    }
#endif
};

} // namespace AmdGpu
