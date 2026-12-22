// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// Ported from cpypwn/bloodborne-ounce@5e5806cd (video_core/renderer_vulkan/vk_draw_pipe.h, GPL-2.0-or-later)
// and shadPS4, adapted for ARM64 / Switch 2 under #ifdef T8_DRAW_PIPE.
//
// Two-stage draw pipeline:
// The GPU command thread (stage A) decodes PM4, keeps the register file and selects pipelines;
// for a direct draw it writes a packet (the register blocks changed since the previous packet,
// the stages' user data, the draw parameters) into this ring and goes on decoding. The draw
// recording thread (stage B) owns the caches, the barriers and the command recording while
// packets are in flight: it applies each packet to its own copy of the registers and runs the
// rest of the draw. Anything else stage A does on that state waits for stage B to run dry
// (Drain) and then runs on stage A as before.

#pragma once

#ifdef T8_DRAW_PIPE

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <thread>

#include "common/assert.h"
#include "common/thread.h"
#include "common/types.h"

namespace Vulkan {

inline void PipeSpin() noexcept {
#if defined(__aarch64__) || defined(_M_ARM64)
    asm volatile("yield" ::: "memory");
#elif defined(__x86_64__) || defined(_M_X64)
    __builtin_ia32_pause();
#else
    std::this_thread::yield();
#endif
}

inline u64 PipeTicks() noexcept {
#if defined(__aarch64__)
    u64 ticks;
    asm volatile("mrs %0, cntpct_el0" : "=r"(ticks));
    return ticks;
#elif defined(__x86_64__) || defined(_M_X64)
    return __rdtsc();
#else
    return static_cast<u64>(
        std::chrono::steady_clock::now().time_since_epoch().count());
#endif
}

class DrawPipe {
public:
    /// Runs a packet on stage B.
    using Handler = void (*)(void* context, const u8* packet, u32 size);

    DrawPipe(Handler handler_, void* context_) : handler{handler_}, context{context_} {
        ring = std::make_unique<u8[]>(Capacity);
        thread = std::jthread([this](std::stop_token stop) { Run(stop); });
    }

    ~DrawPipe() {
        Drain();
        thread.request_stop();
        published.fetch_add(0, std::memory_order_seq_cst);
        b_signal.WakeOne();
    }

    /// True on the draw recording thread.
    [[nodiscard]] static bool OnStageB() noexcept {
        return on_stage_b;
    }

    [[nodiscard]] u32 StageBThreadId() const noexcept {
        return stage_b_tid.load(std::memory_order_acquire);
    }

    /// Stage A: space for a packet of `size` bytes (64-byte aligned), valid until Commit().
    u8* Begin(u32 size) {
        size = Align(size + sizeof(Header));
        ASSERT(size <= Capacity / 4);
        u64 at = head;
        const u64 offset = at % Capacity;
        if (offset + size > Capacity) {
            // Wrap: the rest of the ring is skipped (a header with zero size marks it).
            WaitForSpace(at, Capacity - offset);
            reinterpret_cast<Header*>(ring.get() + offset)->size = 0;
            at += Capacity - offset;
            head = at;
            published.store(at, std::memory_order_release);
        }
        WaitForSpace(at, size);
        pending_size = size;
        auto* header = reinterpret_cast<Header*>(ring.get() + at % Capacity);
        header->size = size;
        return reinterpret_cast<u8*>(header + 1);
    }

    /// Stage A: hands the packet from Begin() to stage B.
    void Commit(u32 payload_size) {
        reinterpret_cast<Header*>(ring.get() + head % Capacity)->payload = payload_size;
        head += pending_size;
        published.store(head, std::memory_order_seq_cst);
        ++packets;
        if (sleeping.load(std::memory_order_seq_cst)) {
            b_signal.WakeOne();
        }
    }

    /// Why stage A drained (statistics): a PM4 opcode, or one of these.
    enum Reason : u32 {
        ReasonConstRam = 256,
        ReasonCommands,
        ReasonCompute,
        ReasonSubmissionEnd,
        ReasonDraw,
        ReasonRasterizer,
        NumReasons,
    };
    std::array<u64, NumReasons> drains_by_reason{};
    std::array<u64, NumReasons> cycles_by_reason{};

    /// Stage A: waits until stage B has run every committed packet.
    void Drain(u32 reason = ReasonRasterizer) {
        if (consumed.load(std::memory_order_acquire) == head) {
            return;
        }
        ++drains;
        const u32 slot = reason < NumReasons ? reason : ReasonRasterizer;
        ++drains_by_reason[slot];
        const u64 start = PipeTicks();
        SleepUntil(packets, [this] { return consumed.load(std::memory_order_acquire) == head; });
        const u64 waited = PipeTicks() - start;
        drain_cycles += waited;
        cycles_by_reason[slot] += waited;
    }

    /// Stage A: the number the next committed packet gets (packets are numbered from 1), and
    /// whether stage B has run the packet with that number.
    [[nodiscard]] u64 NextPacket() const noexcept {
        return packets + 1;
    }
    [[nodiscard]] bool ReachedPacket(u64 number) const noexcept {
        return consumed_packets.load(std::memory_order_acquire) >= number;
    }
    /// Stage A: waits until stage B has run the packet `number` (Drain: all of them).
    void WaitForPacket(u64 number, u32 reason) {
        if (ReachedPacket(number)) {
            return;
        }
        ++drains;
        const u32 slot = reason < NumReasons ? reason : ReasonRasterizer;
        ++drains_by_reason[slot];
        const u64 start = PipeTicks();
        SleepUntil(number, [this, number] { return ReachedPacket(number); });
        const u64 waited = PipeTicks() - start;
        drain_cycles += waited;
        cycles_by_reason[slot] += waited;
    }

    /// Stage A: position after the last committed packet; Reached(position) once B ran it.
    [[nodiscard]] u64 Head() const noexcept {
        return head;
    }
    [[nodiscard]] bool Reached(u64 position) const noexcept {
        return consumed.load(std::memory_order_acquire) >= position;
    }

    [[nodiscard]] bool Idle() const noexcept {
        return consumed.load(std::memory_order_acquire) == head;
    }
    /// Stage B: the position of the packet it runs (packets before it have run).
    [[nodiscard]] u64 Consumed() const noexcept {
        return consumed.load(std::memory_order_acquire);
    }
    /// Stage B: bytes of packets committed and not run yet (the work queued for this thread).
    [[nodiscard]] u64 Backlog() const noexcept {
        return published.load(std::memory_order_acquire) - consumed.load(std::memory_order_relaxed);
    }

    /// Statistics (stage A / stage B).
    u64 packets = 0, drains = 0, drain_cycles = 0, a_sleeps = 0;
    std::atomic<u64> busy_cycles{0};

private:
    struct Header {
        u32 size;    ///< bytes to the next packet (0: wrap to the ring start)
        u32 payload; ///< bytes written by the producer
    };

    struct Signal {
        std::mutex mtx;
        std::condition_variable cv;
        std::atomic<u32> seq{0};

        u32 Load() const noexcept {
            return seq.load(std::memory_order_seq_cst);
        }
        void WakeOne() {
            {
                std::lock_guard lk(mtx);
                seq.fetch_add(1, std::memory_order_seq_cst);
            }
            cv.notify_one();
        }
        void Wait(u32 seen) {
            std::unique_lock lk(mtx);
            cv.wait(lk, [this, seen] { return seq.load(std::memory_order_seq_cst) != seen; });
        }
        void WaitFor(u32 seen, u64 timeout_ns) {
            std::unique_lock lk(mtx);
            cv.wait_for(lk, std::chrono::nanoseconds(timeout_ns),
                        [this, seen] { return seq.load(std::memory_order_seq_cst) != seen; });
        }
    };

    static constexpr u64 Capacity = 16ull << 20;

    static constexpr u32 Align(u32 size) {
        return (size + 63) & ~63u;
    }

    void WaitForSpace(u64 at, u64 size) {
        if (at + size - consumed.load(std::memory_order_acquire) <= Capacity) {
            return;
        }
        while (at + size - consumed.load(std::memory_order_acquire) > Capacity) {
            PipeSpin();
        }
    }

    void Run(std::stop_token stop) {
        Common::SetCurrentThreadName("me1:DrawRec");
        on_stage_b = true;
        stage_b_tid.store(
            static_cast<u32>(std::hash<std::thread::id>{}(std::this_thread::get_id())),
            std::memory_order_release);
        u64 at = 0;
        while (true) {
            // Packets follow each other within microseconds while a frame is decoded: spin,
            // and sleep only after a longer pause (between frames).
            u64 available = published.load(std::memory_order_acquire);
            if (available == at) {
                static const auto spin_time = std::chrono::microseconds([] {
                    if (const char* env = std::getenv("T8_PIPE_SPIN_US")) {
                        return std::max(0, std::atoi(env));
                    }
                    return std::thread::hardware_concurrency() >= 12 ? 200 : 50;
                }());
                const auto spin_until = std::chrono::steady_clock::now() + spin_time;
                for (u32 spins = 1; available == at; ++spins) {
                    if (stop.stop_requested()) {
                        return;
                    }
                    PipeSpin();
                    if (!(spins & 255) && std::chrono::steady_clock::now() >= spin_until) {
                        const u32 seen = b_signal.Load();
                        sleeping.store(true, std::memory_order_seq_cst);
                        if (published.load(std::memory_order_seq_cst) == at &&
                            !stop.stop_requested()) {
                            b_signal.Wait(seen);
                        }
                        sleeping.store(false, std::memory_order_relaxed);
                    }
                    available = published.load(std::memory_order_acquire);
                }
            }
            const auto* header = reinterpret_cast<const Header*>(ring.get() + at % Capacity);
            if (header->size == 0) {
                at += Capacity - at % Capacity;
                consumed.store(at, std::memory_order_release);
                WakeStageA();
                continue;
            }
            const u64 start = PipeTicks();
            handler(context, reinterpret_cast<const u8*>(header + 1), header->payload);
            busy_cycles.fetch_add(PipeTicks() - start, std::memory_order_relaxed);
            at += header->size;
            consumed_packets.fetch_add(1, std::memory_order_release);
            consumed.store(at, std::memory_order_release);
            WakeStageA();
        }
    }

    template <typename Done>
    void SleepUntil(u64 packet, Done done) {
        for (u32 spins = 0; spins < 4096; ++spins) {
            if (done()) {
                return;
            }
            PipeSpin();
        }
        while (!done()) {
            const u32 seen = a_signal.Load();
            a_waits_for.store(packet + 1, std::memory_order_seq_cst);
            std::atomic_thread_fence(std::memory_order_seq_cst);
            if (!done()) {
                ++a_sleeps;
                a_signal.WaitFor(seen, 2'000'000);
            }
            a_waits_for.store(0, std::memory_order_relaxed);
        }
    }

    void WakeStageA() {
        std::atomic_thread_fence(std::memory_order_seq_cst);
        const u64 waits_for = a_waits_for.load(std::memory_order_relaxed);
        if (waits_for && consumed_packets.load(std::memory_order_relaxed) + 1 >= waits_for) {
            u64 expected = waits_for;
            a_waits_for.compare_exchange_strong(expected, 0, std::memory_order_relaxed);
            a_signal.WakeOne();
        }
    }

    static inline thread_local bool on_stage_b = false;
    Handler handler;
    void* context;
    std::unique_ptr<u8[]> ring;
    u64 head = 0; ///< stage A's write position
    u32 pending_size = 0;
    alignas(64) std::atomic<u64> published{0};
    alignas(64) std::atomic<u64> consumed{0};
    std::atomic<u64> consumed_packets{0}; ///< packets stage B has run (NextPacket numbers)
    alignas(64) Signal b_signal;
    std::atomic<bool> sleeping{false};
    std::atomic<u32> stage_b_tid{0};
    alignas(64) Signal a_signal;
    std::atomic<u64> a_waits_for{0}; ///< the packet it waits for, plus 1; 0: awake
    std::jthread thread;
};

} // namespace Vulkan

#endif // T8_DRAW_PIPE
