// SPDX-FileCopyrightText: Copyright 2024-2026 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from shadps4-emu/shadPS4 PR #5277 (lock-free RegionManager fast-path, GPL-2.0-or-later)

#pragma once

#include <atomic>
#include "common/div_ceil.h"
#include "common/logging/log.h"
#include "core/emulator_settings.h"

#ifdef __unix__
#include "common/adaptive_mutex.h"
#else
#include "common/spin_lock.h"
#endif
#include "common/debug.h"
#include "common/types.h"
#include "video_core/buffer_cache/region_definitions.h"
#include "video_core/page_manager.h"

namespace VideoCore {

#ifdef PTHREAD_ADAPTIVE_MUTEX_INITIALIZER_NP
using LockType = Common::AdaptiveMutex;
#else
using LockType = Common::SpinLock;
#endif

/**
 * Allows tracking CPU and GPU modification of pages in a contigious 16MB virtual address region.
 * Information is stored in bitsets for spacial locality and fast update of single pages.
 */
class RegionManager {
public:
    explicit RegionManager(PageManager* tracker_, VAddr cpu_addr_)
        : tracker{tracker_}, cpu_addr{cpu_addr_} {
        cpu.Fill();
        gpu.Clear();
        writeable.Fill();
        readable.Fill();
    }
    explicit RegionManager() = default;

    void SetCpuAddress(VAddr new_cpu_addr) {
        cpu_addr = new_cpu_addr;
    }

    VAddr GetCpuAddr() const {
        return cpu_addr;
    }

    static constexpr size_t SanitizeAddress(size_t address) {
        return static_cast<size_t>(std::max<s64>(static_cast<s64>(address), 0LL));
    }

    template <Type type>
    RegionBits& GetRegionBits() noexcept {
        if constexpr (type == Type::CPU) {
            return cpu;
        } else if constexpr (type == Type::GPU) {
            return gpu;
        }
    }

    template <Type type>
    const RegionBits& GetRegionBits() const noexcept {
        if constexpr (type == Type::CPU) {
            return cpu;
        } else if constexpr (type == Type::GPU) {
            return gpu;
        }
    }

#if defined(T8_REGION_MGR_LOCKFREE) && T8_REGION_MGR_LOCKFREE
    /**
     * Lock-free pre-check: returns true if changing [addr, addr + size) to `enable`
     * would modify at least one bit in the target bitset.
     */
    template <Type type, bool enable>
    [[nodiscard]] bool HasEffect(VAddr addr, u64 size) const noexcept {
        const size_t offset = addr - cpu_addr;
        const size_t start_page = SanitizeAddress(offset) / TRACKER_BYTES_PER_PAGE;
        const size_t end_page =
            Common::DivCeil(SanitizeAddress(offset + size), TRACKER_BYTES_PER_PAGE);
        if (start_page >= NUM_PAGES_PER_REGION || end_page <= start_page ||
            end_page > NUM_PAGES_PER_REGION) {
            return false;
        }

        const RegionBits& bits = GetRegionBits<type>();
        static_assert(sizeof(RegionBits) == (NUM_PAGES_PER_REGION / 64) * sizeof(u64));
        const u64* words = bits.RawWords();
        const size_t first_word = start_page / 64;
        const size_t last_word = (end_page - 1) / 64;
        const u64 start_mask = ~((1ULL << (start_page % 64)) - 1);
        const size_t end_bit = (end_page - 1) % 64;
        const u64 end_mask = end_bit == 63 ? ~0ULL : (1ULL << (end_bit + 1)) - 1;
        auto word_matches = [](u64 word, u64 mask) noexcept {
            const u64 value = enable ? ~word : word;
            return (value & mask) != 0;
        };
        bool res = false;
        if (first_word == last_word) {
            res = word_matches(__atomic_load_n(&words[first_word], __ATOMIC_RELAXED),
                               start_mask & end_mask);
        } else {
            res = word_matches(__atomic_load_n(&words[first_word], __ATOMIC_RELAXED), start_mask);
            for (size_t i = first_word + 1; !res && i < last_word; ++i) {
                res = word_matches(__atomic_load_n(&words[i], __ATOMIC_RELAXED), ~0ULL);
            }
            if (!res) {
                res = word_matches(__atomic_load_n(&words[last_word], __ATOMIC_RELAXED), end_mask);
            }
        }
        std::atomic_thread_fence(std::memory_order_acquire);
        return res;
    }

    /**
     * Lock-free pre-check: returns true if any page in [addr, addr + size) is marked modified.
     */
    template <Type type>
    [[nodiscard]] bool HasModified(VAddr addr, u64 size) const noexcept {
        return HasEffect<type, false>(addr, size);
    }
#endif

    /**
     * Change the state of a range of pages
     *
     * @param dirty_addr    Base address to mark or unmark as modified
     * @param size          Size in bytes to mark or unmark as modified
     */
    template <Type type, bool enable>
    void ChangeRegionState(u64 dirty_addr, u64 size) noexcept(type == Type::GPU) {
        RENDERER_TRACE;
        const size_t offset = dirty_addr - cpu_addr;
        const size_t start_page = SanitizeAddress(offset) / TRACKER_BYTES_PER_PAGE;
        const size_t end_page =
            Common::DivCeil(SanitizeAddress(offset + size), TRACKER_BYTES_PER_PAGE);
        if (start_page >= NUM_PAGES_PER_REGION || end_page <= start_page) {
            return;
        }

        RegionBits& bits = GetRegionBits<type>();
#if defined(T8_REGION_MGR_LOCKFREE) && T8_REGION_MGR_LOCKFREE
        // Update page watchers before publishing new cpu/gpu state bits so lock-free readers
        // never observe the target state while page protections are still stale.
        if constexpr (type == Type::CPU) {
            UpdateProtectionRange<!enable, false, enable>(start_page, end_page);
        } else if (EmulatorSettings.GetReadbacksMode() == GpuReadbacksMode::Precise) {
            UpdateProtectionRange<enable, true, !enable>(start_page, end_page);
        }
        std::atomic_thread_fence(std::memory_order_release);
        if constexpr (enable) {
            bits.SetRange(start_page, end_page);
        } else {
            bits.UnsetRange(start_page, end_page);
        }
#else
        if constexpr (enable) {
            bits.SetRange(start_page, end_page);
        } else {
            bits.UnsetRange(start_page, end_page);
        }
        if constexpr (type == Type::CPU) {
            UpdateProtection<!enable, false>();
        } else if (EmulatorSettings.GetReadbacksMode() == GpuReadbacksMode::Precise) {
            UpdateProtection<enable, true>();
        }
#endif
    }

    /**
     * Loop over each page in the given range, turn off those bits and notify the tracker if
     * needed. Call the given function on each turned off range.
     *
     * @param query_cpu_range Base CPU address to loop over
     * @param size            Size in bytes of the CPU range to loop over
     * @param func            Function to call for each turned off region
     */
    template <Type type, bool clear>
    void ForEachModifiedRange(VAddr query_cpu_range, s64 size, auto&& func) {
        RENDERER_TRACE;
        const size_t offset = query_cpu_range - cpu_addr;
        const size_t start_page = SanitizeAddress(offset) / TRACKER_BYTES_PER_PAGE;
        const size_t end_page =
            Common::DivCeil(SanitizeAddress(offset + size), TRACKER_BYTES_PER_PAGE);
        if (start_page >= NUM_PAGES_PER_REGION || end_page <= start_page) {
            return;
        }

        RegionBits& bits = GetRegionBits<type>();
        RegionBits mask(bits, start_page, end_page);

        if constexpr (clear) {
#if defined(T8_REGION_MGR_LOCKFREE) && T8_REGION_MGR_LOCKFREE
            if constexpr (type == Type::CPU) {
                UpdateProtectionRange<true, false, false>(start_page, end_page);
            } else if (EmulatorSettings.GetReadbacksMode() != GpuReadbacksMode::Disabled) {
                UpdateProtectionRange<false, true, true>(start_page, end_page);
            }
            std::atomic_thread_fence(std::memory_order_release);
            bits.UnsetRange(start_page, end_page);
#else
            bits.UnsetRange(start_page, end_page);
            if constexpr (type == Type::CPU) {
                UpdateProtection<true, false>();
            } else if (EmulatorSettings.GetReadbacksMode() != GpuReadbacksMode::Disabled) {
                UpdateProtection<false, true>();
            }
#endif
        }

        for (const auto& [start, end] : mask) {
            func(cpu_addr + start * TRACKER_BYTES_PER_PAGE, (end - start) * TRACKER_BYTES_PER_PAGE);
        }
    }

    /**
     * Returns true when a region has been modified
     *
     * @param offset Offset in bytes from the start of the buffer
     * @param size   Size in bytes of the region to query for modifications
     */
    template <Type type>
    [[nodiscard]] bool IsRegionModified(u64 offset, u64 size) noexcept {
        RENDERER_TRACE;
        const size_t start_page = SanitizeAddress(offset) / TRACKER_BYTES_PER_PAGE;
        const size_t end_page =
            Common::DivCeil(SanitizeAddress(offset + size), TRACKER_BYTES_PER_PAGE);
        if (start_page >= NUM_PAGES_PER_REGION || end_page <= start_page) {
            return false;
        }

        const RegionBits& bits = GetRegionBits<type>();
        RegionBits test(bits, start_page, end_page);
        return test.Any();
    }

    LockType lock;

private:
#if defined(T8_REGION_MGR_LOCKFREE) && T8_REGION_MGR_LOCKFREE
    template <bool track, bool is_read, bool set_prot>
    void UpdateProtectionRange(size_t start_page, size_t end_page) {
        RENDERER_TRACE;
        RegionBits& prot_bits = is_read ? readable : writeable;
        RegionBits mask = set_prot ? RegionBits(~prot_bits, start_page, end_page)
                                   : RegionBits(prot_bits, start_page, end_page);
        if (mask.None()) {
            return;
        }
        if constexpr (set_prot) {
            prot_bits.SetRange(start_page, end_page);
        } else {
            prot_bits.UnsetRange(start_page, end_page);
        }
        tracker->UpdatePageWatchersForRegion<track, is_read>(cpu_addr, mask);
    }
#endif

    /**
     * Notify tracker about changes in the CPU tracking state of a word in the buffer
     *
     * @param word_index   Index to the word to notify to the tracker
     * @param current_bits Current state of the word
     * @param new_bits     New state of the word
     *
     * @tparam track True when the tracker should start tracking the new pages
     */
    template <bool track, bool is_read>
    void UpdateProtection() {
        RENDERER_TRACE;
        RegionBits mask = is_read ? (~gpu ^ readable) : (cpu ^ writeable);
        if (mask.None()) {
            return;
        }
        if constexpr (is_read) {
            readable = ~gpu;
        } else {
            writeable = cpu;
        }
        tracker->UpdatePageWatchersForRegion<track, is_read>(cpu_addr, mask);
    }

    PageManager* tracker;
    VAddr cpu_addr = 0;
    RegionBits cpu;
    RegionBits gpu;
    RegionBits writeable;
    RegionBits readable;
};

} // namespace VideoCore
