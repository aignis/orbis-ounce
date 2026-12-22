// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "t400_metrics.h"
#include "t8_diag_switches.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>
#ifdef T8_DIRTY_SCANNER_TEST
#include <functional>
#endif

#include <xxhash.h>
#include "t8_frame_profile.h"
#include "common/assert.h"
#include "common/types.h"
#include "core/memory.h"
#ifdef __SWITCH__
#include "t8_guest_memory.h"
#endif

namespace Vulkan {
class Rasterizer;
}

namespace VideoCore {
#ifdef T8_DIRTY_SCANNER_TEST
inline u64 t8_test_fresh_image_addr = 0;
inline unsigned t8_test_fresh_image_checks = 0;
#endif

class DirtyScanner {
public:
    static constexpr u64 PageBits = 12;
    static constexpr u64 PageSize = u64{1} << PageBits;
    static constexpr u64 PageMask = PageSize - 1;
    static constexpr u64 L2Bits = 12; // 4096 pages = 16 MiB per L2 chunk
    static constexpr u64 L2Size = u64{1} << L2Bits;
    static constexpr u64 L2Mask = L2Size - 1;
    static constexpr u64 L1Bits = 16; // 16 + 12 + 12 = 40-bit VA space
    static constexpr u64 L1Size = u64{1} << L1Bits;

    enum class PageState : u8 {
        NEVER = 0,
        KNOWN = 1,
    };

    // One bit per 4 KiB page of the 3584 MiB arena (112 KiB).
    // Addresses outside this arena keep the conservative hashing path.
    static constexpr u64 TrackedBytes = 3584ull * 1024 * 1024;
    static constexpr u64 BitmapWords = TrackedBytes / PageSize / 64;
#ifndef T8_SCAN_SAFETY_FRAMES
#define T8_SCAN_SAFETY_FRAMES 4096
#endif
    static constexpr u64 SafetyFrames = T8_SCAN_SAFETY_FRAMES;
    static_assert(SafetyFrames > 0 && (SafetyFrames & (SafetyFrames - 1)) == 0);
    static_assert(std::atomic<u64>::is_always_lock_free);
    static_assert(sizeof(std::atomic<u64>) * BitmapWords == 112 * 1024);

    struct ShadowEntry {
        u64 hash{};
        u64 gen{};
        u64 next_verify_frame{};
        PageState state{PageState::NEVER};
    };

    struct Counters {
        u64 scan_calls{};
        u64 pages_visited{};
        u64 bytes_hashed{};
        u64 invalidations{};
        u64 gen_skips{};
        u64 t8_scan_unmapped{};
        u64 t8_never_gpu_modified{};
        u64 t8_upload_unscanned{};
    };

    using InvalidateFn = bool (*)(Vulkan::Rasterizer*, VAddr, u64);
    using IsGpuModifiedFn = bool (*)(Vulkan::Rasterizer*, VAddr, u64);
    using IsGpuThreadFn = bool (*)(const void*);

    DirtyScanner()
        : l1(L1Size),
          cached_hash_mode(T8::Diag::Get(T8_DIAG_HASH)),
          hash_revision(T8::Diag::hash_revision.load(std::memory_order_acquire)) {
        word_min_next_verify_frame.fill(std::numeric_limits<u64>::max());
    }

    void Bind(Vulkan::Rasterizer* rasterizer_, InvalidateFn invalidate_fn_,
              IsGpuModifiedFn is_gpu_modified_fn_, const void* gpu_ctx_,
              IsGpuThreadFn is_gpu_thread_fn_,
              IsGpuModifiedFn is_gpu_image_modified_fn_ = nullptr) noexcept {
        is_gpu_image_modified_fn = is_gpu_image_modified_fn_;
        rasterizer = rasterizer_;
        invalidate_fn = invalidate_fn_;
        is_gpu_modified_fn = is_gpu_modified_fn_;
        gpu_ctx = gpu_ctx_;
        is_gpu_thread_fn = is_gpu_thread_fn_;
    }

    // Producers publish writes before the epoch; consume bits BEFORE hashing so
    // a concurrent write cannot be erased by a post-hash clear.
    void NotifyWrite(VAddr addr, u64 size) noexcept {
        if (!size || (IsOnGpuThread() && invalidating_from_scan)) return;
        MarkDirty(addr, size);
        g_ext_epoch.fetch_add(1, std::memory_order_release);
    }

    void NotifyExternalChange() noexcept {
        for (auto& word : dirty_pages) word.store(~u64{0}, std::memory_order_release);
        g_ext_epoch.fetch_add(1, std::memory_order_release);
    }

    void OnUnmap(VAddr addr, u64 size) {
        NotifyWrite(addr, size);
        ++T8::Profile::unmap_bumps;
        if (!size || size > std::numeric_limits<u64>::max() - addr) {
            std::scoped_lock lk{pending_unmaps_mutex};
            pending_unmaps.clear();
            pending_unmaps.push_back(UnmapRange{0, 0});
            has_pending_unmaps.store(true, std::memory_order_release);
            NotifyExternalChange();
            return;
        }
        if (IsOnGpuThread()) {
            ApplyUnmapReset(addr, size);
            return;
        }
        std::scoped_lock lk{pending_unmaps_mutex};
        if (pending_unmaps.size() == 256) {
            // Epoch alone rehashes KNOWN pages but does not invalidate identical remaps.
            pending_unmaps.clear();
            pending_unmaps.push_back(UnmapRange{0, 0});
            NotifyExternalChange();
        } else {
            pending_unmaps.push_back(UnmapRange{addr, size});
        }
        has_pending_unmaps.store(true, std::memory_order_release);
    }

    void AdvanceGen() {
        AssertGpuThread("AdvanceGen");
        ++g_gen;
    }

    u64 CurrentGen() const {
        AssertGpuThread("CurrentGen");
        return g_gen;
    }

    // Present defines the scan round; explicit range invalidations remain immediate.
    void AdvanceFrame() {
        AssertGpuThread("AdvanceFrame");
        ++g_gen;
        ++T8::Diag::frame;
        ++scan_frame;
        hash_revision = T8::Diag::hash_revision.load(std::memory_order_acquire);
        cached_hash_mode = T8::Diag::Get(T8_DIAG_HASH);
    }

    bool IsImageScanCurrent(u64 last_scan_frame, u64 last_scan_write_epoch) const noexcept {
        if (cached_hash_mode == T8_HASH_OFF) {
            return true;
        }
        if (cached_hash_mode == T8_HASH_SAMPLED && (scan_frame & 3) != 0) {
            return true;
        }
        if (cached_hash_mode == T8_HASH_FULL) {
            return false;
        }
        if (has_pending_unmaps.load(std::memory_order_acquire)) {
            return false;
        }
        if (g_ext_epoch.load(std::memory_order_acquire) != last_ext) {
            return false;
        }
        return last_scan_frame == scan_frame && last_scan_write_epoch == scan_write_epoch;
    }

    void ScanImage(VAddr addr, u64 size, u64& last_scan_frame, u64& last_scan_write_epoch) {
        AssertGpuThread("ScanImage");
        const auto mode = cached_hash_mode;
        if (mode == T8_HASH_OFF || (mode == T8_HASH_SAMPLED && (scan_frame & 3) != 0)) {
            return;
        }
        if (mode == T8_HASH_FULL) {
            ++g_gen;
            ++scan_write_epoch;
        }
        DrainPendingUnmaps();
        SyncExternalEpoch();
        if (!size) {
            return;
        }
        if (mode != T8_HASH_FULL && last_scan_frame == scan_frame &&
            last_scan_write_epoch == scan_write_epoch) {
            return;
        }
        // Stamp before scanning: writes published during hash bump g_ext_epoch
        // and invalidate this stamp on the next call.
        last_scan_frame = scan_frame;
        last_scan_write_epoch = scan_write_epoch;
        Scan(addr, size);
    }

    void Scan(VAddr addr, u64 size) {
        if (!size || !rasterizer || !invalidate_fn) {
            return;
        }
        T8::Profile::Scope timer{T8::Profile::scan};
        AssertGpuThread("Scan");
        ++flip_counters.scan_calls;
        ++total_counters.scan_calls;

        SyncExternalEpoch();

        DrainPendingUnmaps();

        const u64 start_page = addr & ~PageMask;
        const u64 end_addr = (size > std::numeric_limits<u64>::max() - addr)
                                 ? std::numeric_limits<u64>::max()
                                 : (addr + size);
        if (end_addr <= start_page) {
            return;
        }
        const u64 last_page = (end_addr - 1) & ~PageMask;
        const u64 span_diff = last_page - start_page;
        const bool span_valid = span_diff <= std::numeric_limits<u64>::max() - PageSize;
        const u64 span = span_valid ? (span_diff + PageSize) : 0;

        const bool tracked = cached_hash_mode == T8_HASH_TRACKED;
        const bool all_mapped = span_valid && IsRangeReadable(start_page, span);
        const bool range_gpu_modified =
            all_mapped && is_gpu_image_modified_fn &&
            is_gpu_image_modified_fn(rasterizer, start_page, span);

        if (all_mapped && !range_gpu_modified) {
            u64 page_idx = start_page >> PageBits;
            const u64 last_page_idx = last_page >> PageBits;
            while (page_idx <= last_page_idx) {
                const u64 w = page_idx / 64;
                const u64 stop_idx = std::min(last_page_idx, page_idx | 63);
                const u64 word_pages = (stop_idx - page_idx) + 1;
                if (tracked && w < BitmapWords) {
                    const u64 mask = (~u64{0} << (page_idx & 63)) &
                                     (~u64{0} >> (63 - (stop_idx & 63)));
                    if (dirty_pages[w].load(std::memory_order_acquire) == 0 &&
                        (known_bitmap[w] & mask) == mask &&
                        scan_frame < word_min_next_verify_frame[w]) {
                        flip_counters.pages_visited += word_pages;
                        total_counters.pages_visited += word_pages;
                        flip_counters.gen_skips += word_pages;
                        total_counters.gen_skips += word_pages;
                        page_idx = stop_idx + 1;
                        continue;
                    }
                }
                bool need_recompute_min = false;
                for (u64 idx = page_idx; idx <= stop_idx; ++idx) {
                    ++flip_counters.pages_visited;
                    ++total_counters.pages_visited;
                    ScanPageShadow(idx << PageBits, idx, tracked, need_recompute_min);
                }
                if (need_recompute_min && w < BitmapWords) {
                    RecomputeWordMinNextVerify(w);
                }
                page_idx = stop_idx + 1;
            }
            return;
        }

        u64 current_w = ~u64{0};
        bool need_recompute_min = false;
        for (u64 p = start_page;; p += PageSize) {
            ++flip_counters.pages_visited;
            ++total_counters.pages_visited;
            if (!IsPageReadable(p)) {
                ++flip_counters.t8_scan_unmapped;
                ++total_counters.t8_scan_unmapped;
                if (p == last_page) {
                    break;
                }
                continue;
            }

            // GPU image bytes have no authoritative CPU hash. In particular, do not
            // turn an imported-buffer GPU write into a CpuDirty image invalidation.
            // Leave the shadow untouched so a later ownership release is rechecked.
            if (is_gpu_image_modified_fn && is_gpu_image_modified_fn(rasterizer, p, PageSize)) {
                if (p == last_page) {
                    break;
                }
                continue;
            }

            const u64 idx = p >> PageBits;
            const u64 w = idx / 64;
            if (w != current_w) {
                if (need_recompute_min && current_w < BitmapWords) {
                    RecomputeWordMinNextVerify(current_w);
                }
                current_w = w;
                need_recompute_min = false;
            }
            ScanPageShadow(p, idx, tracked, need_recompute_min);

            if (p == last_page) {
                break;
            }
        }
        if (need_recompute_min && current_w < BitmapWords) {
            RecomputeWordMinNextVerify(current_w);
        }
    }

    void OnUploadStaged(VAddr device_addr, const u8* staging_ptr, u64 size) {
        if (!size || !staging_ptr) {
            return;
        }
        T8::Profile::Scope timer{T8::Profile::upload};
        AssertGpuThread("OnUploadStaged");
        for (u64 off = 0; off + PageSize <= size; off += PageSize) {
            const VAddr p = device_addr + off;
            ShadowEntry* entry = FindEntry(p);
            if (!entry || entry->state != PageState::KNOWN) {
                ++flip_counters.t8_upload_unscanned;
                ++total_counters.t8_upload_unscanned;
                continue;
            }
            // R3b: update ONLY hash from staged bytes; never touch gen (only Scan writes gen).
            entry->hash = XXH3_64bits(staging_ptr + off, PageSize);
            flip_counters.bytes_hashed += PageSize;
            total_counters.bytes_hashed += PageSize;
        }
    }

    Counters TakeFlipCounters() {
        AssertGpuThread("TakeFlipCounters");
        const Counters out = flip_counters;
        flip_counters = {};
        return out;
    }

    Counters GetTotalCounters() const {
        AssertGpuThread("GetTotalCounters");
        return total_counters;
    }

    Counters GetFlipCounters() const {
        AssertGpuThread("GetFlipCounters");
        return flip_counters;
    }

    const ShadowEntry* InspectEntryForTest(VAddr page_addr) const {
        AssertGpuThread("InspectEntryForTest");
        return FindEntry(page_addr & ~PageMask);
    }

#ifdef T8_DIRTY_SCANNER_TEST
    std::function<void(VAddr, u64)> after_copy_sparse_hook;
    std::function<void(VAddr)> after_hash_hook;
#endif

private:
    void SyncExternalEpoch() noexcept {
        const u64 ext = g_ext_epoch.load(std::memory_order_acquire);
        if (ext != last_ext) {
            last_ext = ext;
            ++g_gen;
            ++scan_write_epoch;
        }
    }

    bool InvalidateFromScan(VAddr p) {
        struct Guard { bool& flag; Guard(bool& f):flag(f){flag=true;} ~Guard(){flag=false;} } guard{invalidating_from_scan};
        return invalidate_fn(rasterizer, p, PageSize);
    }

    void MarkDirty(VAddr addr, u64 size) noexcept {
        if (addr >= TrackedBytes || !size) return;
        const u64 end = size > TrackedBytes - addr ? TrackedBytes : addr + size;
        u64 first = addr >> PageBits;
        const u64 last = (end - 1) >> PageBits;
        while (first <= last) {
            const u64 stop = std::min(last, (first | 63));
            const u64 mask = (~u64{0} << (first & 63)) & (~u64{0} >> (63 - (stop & 63)));
            dirty_pages[first / 64].fetch_or(mask, std::memory_order_release);
            first = stop + 1;
        }
    }

    bool ConsumeDirty(VAddr page) noexcept {
        if (page >= TrackedBytes) return true;
        const u64 index = page >> PageBits, mask = u64{1} << (index & 63);
        auto& word = dirty_pages[index / 64];
        if (!(word.load(std::memory_order_acquire) & mask)) return false;
        return (word.fetch_and(~mask, std::memory_order_acq_rel) & mask) != 0;
    }

    using L2Table = std::array<ShadowEntry, L2Size>;
    struct UnmapRange {
        VAddr addr;
        u64 size;
    };

    bool IsOnGpuThread() const noexcept {
        return gpu_ctx && is_gpu_thread_fn && is_gpu_thread_fn(gpu_ctx);
    }

    void AssertGpuThread(const char* op) const {
        ASSERT_MSG(IsOnGpuThread(), "DirtyScanner::{} called outside GpuCommandProcessor thread",
                   op);
    }

    void ScanPageShadow(VAddr p, u64 page_idx, bool tracked, bool& need_recompute_min) {
        ShadowEntry& entry = GetOrCreateEntry(p);
        const bool marked = tracked && ConsumeDirty(p);
        const bool safety_due = scan_frame >= entry.next_verify_frame;
        if (entry.state == PageState::KNOWN && !marked &&
            (entry.gen == g_gen || (tracked && !safety_due))) {
            ++flip_counters.gen_skips;
            ++total_counters.gen_skips;
            return;
        }

        if (entry.state == PageState::NEVER) ++T8::Profile::pages_never;
        else ++T8::Profile::pages_known_rehash;
        const u64 h = XXH3_64bits(PageHostPtr(p), PageSize);
#ifdef T8_DIRTY_SCANNER_TEST
        if (after_hash_hook) after_hash_hook(p);
#endif
        flip_counters.bytes_hashed += PageSize;
        total_counters.bytes_hashed += PageSize;

        const u64 w = page_idx / 64;
        if (entry.state == PageState::NEVER) {
            ++T400::scan_initial;
            if (is_gpu_modified_fn && is_gpu_modified_fn(rasterizer, p, PageSize)) {
                ++flip_counters.t8_never_gpu_modified;
                ++total_counters.t8_never_gpu_modified;
            }
            const bool ok = InvalidateFromScan(p);
            if (ok) {
                entry.hash = h;
                entry.gen = g_gen;
                entry.next_verify_frame = scan_frame + 1 + (((w & (SafetyFrames - 1)) - (scan_frame + 1)) & (SafetyFrames - 1));
                entry.state = PageState::KNOWN;
                if (w < BitmapWords) {
                    known_bitmap[w] |= (u64{1} << (page_idx & 63));
                    if (entry.next_verify_frame < word_min_next_verify_frame[w]) {
                        word_min_next_verify_frame[w] = entry.next_verify_frame;
                    }
                }
                ++flip_counters.invalidations;
                ++total_counters.invalidations;
            } else {
                ++flip_counters.t8_scan_unmapped;
                ++total_counters.t8_scan_unmapped;
            }
        } else {
            if (h == entry.hash) {
                entry.gen = g_gen;
                const u64 old_next = entry.next_verify_frame;
                entry.next_verify_frame = scan_frame + 1 + (((w & (SafetyFrames - 1)) - (scan_frame + 1)) & (SafetyFrames - 1));
                if (w < BitmapWords && old_next <= word_min_next_verify_frame[w]) {
                    need_recompute_min = true;
                }
            } else {
                ++T400::scan_changed;
                const bool ok = InvalidateFromScan(p);
                if (ok) {
                    entry.hash = h;
                    entry.gen = g_gen;
                    const u64 old_next = entry.next_verify_frame;
                    entry.next_verify_frame = scan_frame + 1 + (((w & (SafetyFrames - 1)) - (scan_frame + 1)) & (SafetyFrames - 1));
                    entry.state = PageState::KNOWN;
                    if (w < BitmapWords && old_next <= word_min_next_verify_frame[w]) {
                        need_recompute_min = true;
                    }
                    ++flip_counters.invalidations;
                    ++total_counters.invalidations;
                } else {
                    if (tracked) MarkDirty(p, PageSize);
                    ++flip_counters.t8_scan_unmapped;
                    ++total_counters.t8_scan_unmapped;
                }
            }
        }
    }

    void RecomputeWordMinNextVerify(u64 w) {
        u64 bits = known_bitmap[w];
        if (!bits) {
            word_min_next_verify_frame[w] = std::numeric_limits<u64>::max();
            return;
        }
        const u64 base_page_idx = w * 64;
        const u64 l1_idx = (base_page_idx >> L2Bits) & (L1Size - 1);
        const u64 l2_base = base_page_idx & L2Mask;
        const auto& table = l1[l1_idx];
        if (!table) {
            known_bitmap[w] = 0;
            word_min_next_verify_frame[w] = std::numeric_limits<u64>::max();
            return;
        }
        u64 min_frame = std::numeric_limits<u64>::max();
        while (bits) {
            const unsigned bit = static_cast<unsigned>(std::countr_zero(bits));
            const auto& entry = (*table)[l2_base + bit];
            if (entry.next_verify_frame < min_frame) {
                min_frame = entry.next_verify_frame;
            }
            bits &= bits - 1;
        }
        word_min_next_verify_frame[w] = min_frame;
    }

    static bool IsRangeReadable(VAddr addr, u64 size) {
#ifdef __SWITCH__
        return addr >= Core::MemoryManager::ManagedMinimum &&
               T8::Mapped(addr, size);
#else
        auto* mem = Core::Memory::Instance();
        return mem && mem->IsValidMapping(addr, size);
#endif
    }

    static bool IsPageReadable(VAddr page_addr) {
        return IsRangeReadable(page_addr, PageSize);
    }

    static const u8* PageHostPtr(VAddr page_addr) {
#ifdef __SWITCH__
        return T8::GuestToHost(page_addr, PageSize);
#else
        return reinterpret_cast<const u8*>(page_addr);
#endif
    }

    ShadowEntry& GetOrCreateEntry(VAddr page_addr) {
        const u64 page_idx = page_addr >> PageBits;
        const u64 l1_idx = (page_idx >> L2Bits) & (L1Size - 1);
        const u64 l2_idx = page_idx & L2Mask;
        auto& table = l1[l1_idx];
        if (!table) {
            table = std::make_unique<L2Table>();
        }
        return (*table)[l2_idx];
    }

    ShadowEntry* FindEntry(VAddr page_addr) {
        const u64 page_idx = page_addr >> PageBits;
        const u64 l1_idx = (page_idx >> L2Bits) & (L1Size - 1);
        const u64 l2_idx = page_idx & L2Mask;
        auto& table = l1[l1_idx];
        if (!table) {
            return nullptr;
        }
        return &(*table)[l2_idx];
    }

    const ShadowEntry* FindEntry(VAddr page_addr) const {
        const u64 page_idx = page_addr >> PageBits;
        const u64 l1_idx = (page_idx >> L2Bits) & (L1Size - 1);
        const u64 l2_idx = page_idx & L2Mask;
        const auto& table = l1[l1_idx];
        if (!table) {
            return nullptr;
        }
        return &(*table)[l2_idx];
    }

    void DrainPendingUnmaps() {
        if (!has_pending_unmaps.load(std::memory_order_acquire)) {
            return;
        }
        std::vector<UnmapRange> ranges;
        {
            std::scoped_lock lk{pending_unmaps_mutex};
            ranges.swap(pending_unmaps);
            has_pending_unmaps.store(false, std::memory_order_release);
        }
        for (const auto& r : ranges) {
            if (!r.size) {
                for (auto& table : l1) table.reset();
                known_bitmap.fill(0);
                word_min_next_verify_frame.fill(std::numeric_limits<u64>::max());
                ++scan_write_epoch;
            } else {
                ApplyUnmapReset(r.addr, r.size);
            }
        }
    }

    void ApplyUnmapReset(VAddr addr, u64 size) {
        AssertGpuThread("ApplyUnmapReset");
        ++scan_write_epoch;
        if (!size) {
            return;
        }
        const u64 start_page = addr & ~PageMask;
        const u64 end_addr = (size > std::numeric_limits<u64>::max() - addr)
                                 ? std::numeric_limits<u64>::max()
                                 : (addr + size);
        if (end_addr <= start_page) {
            return;
        }
        const u64 last_page = (end_addr - 1) & ~PageMask;
        u64 dirty_min_w = ~u64{0};
        for (u64 p = start_page;; p += PageSize) {
            const u64 page_idx = p >> PageBits;
            const u64 l1_idx = (page_idx >> L2Bits) & (L1Size - 1);
            if (!l1[l1_idx]) {
                const u64 next_chunk_page = ((page_idx >> L2Bits) + 1) << (L2Bits + PageBits);
                if (next_chunk_page <= p || next_chunk_page > last_page) {
                    break;
                }
                p = next_chunk_page - PageSize;
                continue;
            }
            const u64 l2_idx = page_idx & L2Mask;
            (*l1[l1_idx])[l2_idx] = ShadowEntry{};
            if (p < TrackedBytes) {
                const u64 w = page_idx / 64;
                if (w != dirty_min_w) {
                    if (dirty_min_w < BitmapWords) {
                        RecomputeWordMinNextVerify(dirty_min_w);
                    }
                    dirty_min_w = w;
                }
                known_bitmap[w] &= ~(u64{1} << (page_idx & 63));
            }
            if (p == last_page) {
                break;
            }
        }
        if (dirty_min_w < BitmapWords) {
            RecomputeWordMinNextVerify(dirty_min_w);
        }
    }

    Vulkan::Rasterizer* rasterizer{};
    InvalidateFn invalidate_fn{};
    IsGpuModifiedFn is_gpu_modified_fn{};
    IsGpuModifiedFn is_gpu_image_modified_fn{};
    const void* gpu_ctx{};
    IsGpuThreadFn is_gpu_thread_fn{};

    // Exclusive to GpuCommandProcessor thread (no lock).
    std::vector<std::unique_ptr<L2Table>> l1;
    std::array<std::atomic<u64>, BitmapWords> dirty_pages{};
    std::array<u64, BitmapWords> known_bitmap{};
    std::array<u64, BitmapWords> word_min_next_verify_frame{};
    bool invalidating_from_scan{};
    u32 cached_hash_mode{T8_HASH_TRACKED};
    u64 hash_revision{~u64{0}};
    u64 scan_frame{1};
    u64 scan_write_epoch{1};
    u64 g_gen{1};
    u64 last_ext{0};
    Counters flip_counters{};
    Counters total_counters{};

    // Cross-thread notification channel only.
    std::atomic<u64> g_ext_epoch{0};
    std::atomic<bool> has_pending_unmaps{false};
    std::mutex pending_unmaps_mutex;
    std::vector<UnmapRange> pending_unmaps;
};

} // namespace VideoCore
