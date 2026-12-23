// L1 UE3 Static BasePass shadow verifier state machine
// (T5062 Paso 1A / T5064 Paso 1B).
// Header-only, dependency-free so both vk_rasterizer.cpp and host unit tests
// exercise the exact same state transitions.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace me1 {

inline constexpr uint32_t kUe3BpRingSlots = 4096u;
inline constexpr uint32_t kUe3BpSlotNone = 0xFFFFFFFFu;
inline constexpr uint32_t kUe3BpMaxVbs = 4u;
inline constexpr uint32_t kUe3BpMaxCbs = 4u;
inline constexpr uint32_t kUe3BpCbMaxBytes = 4096u;
inline constexpr uint32_t kUe3BpCbBlobBytes = 16u * 1024u * 1024u;
inline constexpr uint32_t kUe3BpCbBlobMask = kUe3BpCbBlobBytes - 1u;

// ABI-matched with runtime/switch/source/ue3_bp_shadow_prod.c.
struct Ue3BpShadowVb {
    uint64_t addr;
    uint32_t size;
    uint32_t stride;
};

struct Ue3BpShadowCb {
    uint64_t data_ptr;
    uint32_t dirty_bytes;
    uint32_t dirty;
    uint32_t blob_off;
    uint32_t copied_bytes;
    uint32_t valid;
    uint32_t _pad;
};

struct Ue3BpShadowSlot {
    uint32_t state;
    uint32_t pass_seq;
    uint32_t group_id;
    uint32_t ordinal;

    uint64_t ib_guest_addr;
    uint32_t ib_fmt;
    uint32_t first_index;
    uint32_t num_prims;
    uint32_t min_vtx;
    uint32_t max_vtx;
    uint32_t num_instances;
    uint32_t geom_valid;
    uint32_t vb_valid_mask;
    uint32_t cb_vs_arr_num;
    uint32_t cb_ps_arr_num;

    Ue3BpShadowVb vb[kUe3BpMaxVbs];
    Ue3BpShadowCb cb_vs[kUe3BpMaxCbs];
    Ue3BpShadowCb cb_ps[kUe3BpMaxCbs];

    uint32_t poly_ctrl_raw;
    uint32_t poly_ctrl_valid;

    uint64_t policy_ptr;
    uint64_t bss_ptr;
    uint32_t list_id;
    uint32_t _pad_key;
    uint64_t blob_end;
};

static_assert(sizeof(Ue3BpShadowVb) == 16u, "Ue3BpShadowVb size mismatch");
static_assert(sizeof(Ue3BpShadowCb) == 32u, "Ue3BpShadowCb size mismatch");
static_assert(offsetof(Ue3BpShadowSlot, ib_guest_addr) == 0x10u, "ib_guest_addr offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, cb_vs_arr_num) == 0x38u, "cb_vs_arr_num offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, cb_ps_arr_num) == 0x3cu, "cb_ps_arr_num offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, vb) == 0x40u, "vb offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, cb_vs) == 0x80u, "cb_vs offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, cb_ps) == 0x100u, "cb_ps offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, poly_ctrl_raw) == 0x180u, "poly_ctrl_raw offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, poly_ctrl_valid) == 0x184u,
              "poly_ctrl_valid offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, policy_ptr) == 0x188u, "policy_ptr offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, bss_ptr) == 0x190u, "bss_ptr offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, list_id) == 0x198u, "list_id offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, _pad_key) == 0x19cu, "_pad_key offset mismatch");
static_assert(offsetof(Ue3BpShadowSlot, blob_end) == 0x1a0u, "blob_end offset mismatch");
static_assert(sizeof(Ue3BpShadowSlot) == 0x1a8u, "Ue3BpShadowSlot size mismatch");

struct Ue3BpShadowCpVb {
    uint64_t addr = 0ULL;
    uint32_t stride = 0u;
};

struct Ue3BpShadowCpCb {
    const uint8_t* data = nullptr;
    uint32_t size = 0u;
};

struct Ue3BpShadowCpDraw {
    static constexpr uint32_t kMaxCpVbs = 8u;
    static constexpr uint32_t kMaxCpCbs = 8u;

    bool is_indexed = false;
    uint64_t ib_effective_addr = 0ULL;
    uint32_t index_count = 0u;
    uint32_t idx_width = 0u; // 2 or 4
    uint32_t num_instances = 0u;

    uint32_t vb_count = 0u;
    Ue3BpShadowCpVb vbs[kMaxCpVbs]{};

    uint32_t cb_vs_count = 0u;
    Ue3BpShadowCpCb cb_vs[kMaxCpCbs]{};

    uint32_t cb_ps_count = 0u;
    Ue3BpShadowCpCb cb_ps[kMaxCpCbs]{};
};

struct Ue3BpShadowKey {
    uint64_t pipe_key = 0ULL;
    uint64_t rt_ds_hash = 0ULL;
    uint64_t vp_sc_hash = 0ULL;
    uint64_t dyn_hash = 0ULL;
    uint64_t tex_samp_hash = 0ULL;
    uint32_t cull_key = 0u;
};

struct Ue3BpShadowState {
    static constexpr uint32_t kTokenMagic = 0x55453342u; // "UE3B"
    static constexpr uint32_t kSlotNone = kUe3BpSlotNone;

    // Pending token from PM4 IT_NOP "UE3B".
    bool pending_token = false;
    uint32_t pending_pass_seq = 0u;
    uint32_t pending_group_id = 0u;
    uint32_t pending_ordinal = 0u;
    uint32_t pending_slot_idx = kSlotNone;

    // Active leader snapshot for the current (pass_seq, group_id).
    bool has_leader = false;
    uint32_t leader_pass_seq = 0u;
    uint32_t leader_group_id = 0u;
    Ue3BpShadowKey leader_key{};

    // Set when a PM4 barrier/sync packet occurs while a leader is active.
    bool barrier_seen = false;

    // Previous draw in 0x11fa958 (for leader-to-prev comparison and effective-state runs).
    bool has_prev_draw = false;
    uint32_t prev_draw_pass_seq = 0u;
    Ue3BpShadowKey prev_draw_key{};
    bool prev_barrier_seen = false;

    // Contiguous run-length state by effective CP state (exact or cull-only match).
    uint32_t eff_cur_len = 0u;
    uint32_t eff_pass_seq = 0u;
    Ue3BpShadowKey eff_anchor_key{};

    // Paso 1A counters.
    uint64_t leaders = 0ULL;
    uint64_t followers = 0ULL;
    uint64_t elig_exact = 0ULL;
    uint64_t elig_cull = 0ULL;
    uint64_t rej_pipe = 0ULL;
    uint64_t rej_tex = 0ULL;
    uint64_t rej_rtds = 0ULL;
    uint64_t rej_vpsc = 0ULL;
    uint64_t rej_dyn = 0ULL;
    uint64_t rej_bar = 0ULL;
    uint64_t rej_mis = 0ULL;

    // Leader-to-previous & effective-state run-length counters.
    uint64_t ldr_same_exact = 0ULL;
    uint64_t ldr_same_cull = 0ULL;
    uint64_t ldr_diff = 0ULL;
    uint64_t eff_r1 = 0ULL;
    uint64_t eff_r2_4 = 0ULL;
    uint64_t eff_r5_9 = 0ULL;
    uint64_t eff_r10p = 0ULL;

    // Paso 1B counters.
    uint64_t geom_ok = 0ULL;
    uint64_t geom_mis = 0ULL;
    uint64_t vb_ok = 0ULL;
    uint64_t vb_mis = 0ULL;
    uint64_t cb_vs_ok = 0ULL;
    uint64_t cb_vs_mis = 0ULL;
    uint64_t cb_ps_ok = 0ULL;
    uint64_t cb_ps_mis = 0ULL;
    uint32_t cb_vs_max = 0u;
    uint32_t cb_ps_max = 0u;
    uint64_t ring_mis = 0ULL;

    enum class KeyMatch : uint8_t { Diff, CullOnly, Exact };

    static KeyMatch CompareKeys(const Ue3BpShadowKey& a, const Ue3BpShadowKey& b) noexcept {
        if (a.pipe_key != b.pipe_key || a.rt_ds_hash != b.rt_ds_hash ||
            a.vp_sc_hash != b.vp_sc_hash || a.dyn_hash != b.dyn_hash ||
            a.tex_samp_hash != b.tex_samp_hash) {
            return KeyMatch::Diff;
        }
        return (a.cull_key == b.cull_key) ? KeyMatch::Exact : KeyMatch::CullOnly;
    }

    void FlushEffRun() noexcept {
        if (eff_cur_len == 0u) {
            return;
        }
        if (eff_cur_len == 1u) {
            ++eff_r1;
        } else if (eff_cur_len <= 4u) {
            ++eff_r2_4;
        } else if (eff_cur_len <= 9u) {
            ++eff_r5_9;
        } else {
            ++eff_r10p;
        }
        eff_cur_len = 0u;
    }

    void OnToken(uint32_t pass_seq, uint32_t group_id, uint32_t ordinal,
                 uint32_t slot_idx = kSlotNone) noexcept {
        pending_token = true;
        pending_pass_seq = pass_seq;
        pending_group_id = group_id;
        pending_ordinal = ordinal;
        pending_slot_idx = slot_idx;
    }

    void OnBarrier() noexcept {
        if (has_leader) {
            barrier_seen = true;
        }
        if (has_prev_draw) {
            prev_barrier_seen = true;
        }
    }

    [[nodiscard]] bool HasPendingToken() const noexcept {
        return pending_token;
    }

    void VerifyFollower1B(const Ue3BpShadowSlot* slot, const Ue3BpShadowCpDraw& cp,
                          const uint8_t* cb_blob = nullptr) noexcept {
        if (slot == nullptr || slot->pass_seq != pending_pass_seq ||
            slot->group_id != pending_group_id || slot->ordinal != pending_ordinal) {
            ++ring_mis;
            return;
        }

        // a) Geometry & IB.
        const uint32_t prod_idx_w = (slot->ib_fmt == 1u || slot->ib_fmt == 4u) ? 4u : 2u;
        const uint64_t prod_ib_eff =
            slot->ib_guest_addr + static_cast<uint64_t>(slot->first_index) * prod_idx_w;
        const bool geom_match = (slot->geom_valid != 0u) && cp.is_indexed &&
                                (cp.idx_width == prod_idx_w) &&
                                (cp.ib_effective_addr == prod_ib_eff) &&
                                (cp.index_count == slot->num_prims * 3u) &&
                                (cp.num_instances == slot->num_instances);
        if (geom_match) {
            ++geom_ok;
        } else {
            ++geom_mis;
        }

        // b) VBs: each GNM gb has gb.base_address = vb[s].addr + attr_offset and same stride
        // (including stride == 0 constant streams, using max(size, 4) as bound).
        const uint32_t n_vbs =
            (cp.vb_count < Ue3BpShadowCpDraw::kMaxCpVbs) ? cp.vb_count : Ue3BpShadowCpDraw::kMaxCpVbs;
        bool vb_match = (n_vbs > 0u) && (slot->vb_valid_mask != 0u);
        for (uint32_t i = 0u; vb_match && i < n_vbs; ++i) {
            bool found = false;
            for (uint32_t s = 0u; s < kUe3BpMaxVbs; ++s) {
                if (((slot->vb_valid_mask >> s) & 1u) == 0u) {
                    continue;
                }
                const uint32_t stride = slot->vb[s].stride;
                if (stride != cp.vbs[i].stride) {
                    continue;
                }
                if (cp.vbs[i].addr < slot->vb[s].addr) {
                    continue;
                }
                const uint64_t bound =
                    (slot->vb[s].size != 0u)
                        ? static_cast<uint64_t>(slot->vb[s].size)
                        : static_cast<uint64_t>(stride != 0u ? stride : 4u);
                if ((cp.vbs[i].addr - slot->vb[s].addr) < bound) {
                    found = true;
                    break;
                }
            }
            if (!found) {
                vb_match = false;
            }
        }
        if (vb_match) {
            ++vb_ok;
        } else {
            ++vb_mis;
        }

        // c) CBs VS and PS.
        auto check_stage_cbs = [cb_blob](const Ue3BpShadowCb captured[kUe3BpMaxCbs],
                                         const Ue3BpShadowCpCb* cp_cbs, uint32_t cp_count,
                                         uint32_t& max_bytes_out) noexcept -> bool {
            const uint32_t n =
                (cp_count < Ue3BpShadowCpDraw::kMaxCpCbs) ? cp_count : Ue3BpShadowCpDraw::kMaxCpCbs;
            bool ok = true;
            for (uint32_t i = 0u; i < n; ++i) {
                const uint32_t sz = cp_cbs[i].size;
                if (sz > max_bytes_out) {
                    max_bytes_out = sz;
                }
                if (sz == 0u) {
                    continue;
                }
                if (cb_blob == nullptr || cp_cbs[i].data == nullptr || sz > kUe3BpCbMaxBytes) {
                    ok = false;
                    continue;
                }
                auto cb_matches = [&](const Ue3BpShadowCb& cb) noexcept -> bool {
                    if (cb.valid == 0u) {
                        return false;
                    }
                    uint32_t cmp_len = sz;
                    if (cb.dirty_bytes > 0u) {
                        const uint32_t cap =
                            (cb.copied_bytes < cb.dirty_bytes) ? cb.copied_bytes : cb.dirty_bytes;
                        cmp_len = (sz < cap) ? sz : cap;
                    }
                    if (cmp_len == 0u || cb.copied_bytes < cmp_len ||
                        cb.blob_off > kUe3BpCbBlobBytes ||
                        cmp_len > (kUe3BpCbBlobBytes - cb.blob_off)) {
                        return false;
                    }
                    return std::memcmp(cp_cbs[i].data, cb_blob + cb.blob_off, cmp_len) == 0;
                };
                bool found = false;
                if (i < kUe3BpMaxCbs && cb_matches(captured[i])) {
                    found = true;
                }
                for (uint32_t s = 0u; !found && s < kUe3BpMaxCbs; ++s) {
                    if (s == i) {
                        continue;
                    }
                    if (cb_matches(captured[s])) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    ok = false;
                }
            }
            return ok;
        };

        if (check_stage_cbs(slot->cb_vs, cp.cb_vs, cp.cb_vs_count, cb_vs_max)) {
            ++cb_vs_ok;
        } else {
            ++cb_vs_mis;
        }

        if (check_stage_cbs(slot->cb_ps, cp.cb_ps, cp.cb_ps_count, cb_ps_max)) {
            ++cb_ps_ok;
        } else {
            ++cb_ps_mis;
        }
    }

    void OnDraw(const Ue3BpShadowKey& key, const Ue3BpShadowSlot* slot = nullptr,
                const Ue3BpShadowCpDraw* cp = nullptr,
                const uint8_t* cb_blob = nullptr) noexcept {
        if (!pending_token) {
            return;
        }

        // Leader-to-previous comparison within the same pass_seq without an intervening barrier.
        if (pending_ordinal == 0u && has_prev_draw &&
            prev_draw_pass_seq == pending_pass_seq && !prev_barrier_seen) {
            const KeyMatch m = CompareKeys(key, prev_draw_key);
            if (m == KeyMatch::Exact) {
                ++ldr_same_exact;
            } else if (m == KeyMatch::CullOnly) {
                ++ldr_same_cull;
            } else {
                ++ldr_diff;
            }
        }

        // Effective CP state contiguous run-length tracker.
        if (eff_cur_len > 0u && eff_pass_seq == pending_pass_seq && !prev_barrier_seen &&
            CompareKeys(key, eff_anchor_key) != KeyMatch::Diff) {
            ++eff_cur_len;
        } else {
            FlushEffRun();
            eff_cur_len = 1u;
            eff_pass_seq = pending_pass_seq;
            eff_anchor_key = key;
        }

        has_prev_draw = true;
        prev_draw_pass_seq = pending_pass_seq;
        prev_draw_key = key;
        prev_barrier_seen = false;

        if (pending_ordinal == 0u) {
            has_leader = true;
            leader_pass_seq = pending_pass_seq;
            leader_group_id = pending_group_id;
            leader_key = key;
            ++leaders;
            barrier_seen = false;
            pending_token = false;
            pending_slot_idx = kSlotNone;
            return;
        }

        ++followers;
        if (!has_leader || leader_pass_seq != pending_pass_seq ||
            leader_group_id != pending_group_id) {
            ++rej_mis;
        } else if (barrier_seen) {
            ++rej_bar;
        } else if (key.pipe_key != leader_key.pipe_key) {
            ++rej_pipe;
        } else if (key.rt_ds_hash != leader_key.rt_ds_hash) {
            ++rej_rtds;
        } else if (key.vp_sc_hash != leader_key.vp_sc_hash) {
            ++rej_vpsc;
        } else if (key.dyn_hash != leader_key.dyn_hash) {
            ++rej_dyn;
        } else if (key.tex_samp_hash != leader_key.tex_samp_hash) {
            ++rej_tex;
        } else if (key.cull_key == leader_key.cull_key) {
            ++elig_exact;
        } else {
            ++elig_cull;
        }

        if (cp != nullptr) {
            VerifyFollower1B(slot, *cp, cb_blob);
        }

        pending_token = false;
        pending_slot_idx = kSlotNone;
        barrier_seen = false;
    }
};

// Paso 2 active experimental state (ME1_UE3_BASEPASS_ACTIVE, T5071).
inline constexpr uint32_t kUe3BpRoleShadow = 0u;
inline constexpr uint32_t kUe3BpRoleLeader = 1u;
inline constexpr uint32_t kUe3BpRoleLeaderCached = 2u;
inline constexpr uint32_t kUe3BpRoleFollowerActive = 3u;
inline constexpr uint32_t kUe3BpRoleDynShadow = 4u;

inline constexpr uint32_t kUe3BpDynFirstList = 5u;
inline constexpr uint32_t kUe3BpDynNumLists = 3u; // L5 (#3 Dyn BP), L6 (#4 Dyn Depth), L7 (#1 RenderLights)

struct Ue3BpActiveVbMap {
    uint32_t stream_s = 0u;      // 0..3 index into Ue3BpShadowSlot::vb[]
    uint64_t attr_offset = 0ULL; // cp.vbs[i].addr - slot_leader->vb[s].addr
    uint32_t stride = 0u;
    uint32_t size = 0u;
};

struct Ue3BpActiveCbMap {
    uint32_t dst_binding = 0u; // unified Vulkan descriptor binding
    uint32_t buf_idx = 0u;     // Shader::Backend::Bindings::buffer index (PushData::AddOffset)
    uint32_t prod_slot = 0u;   // 0..3 index into slot->cb_vs[] or slot->cb_ps[]
    uint32_t size = 0u;        // bytes to upload/bind
    uint8_t is_ps = 0u;        // 0 = VS, 1 = PS
};

struct Ue3BpActiveLeader {
    static constexpr uint32_t kMaxVbMaps = 16u;
    static constexpr uint32_t kMaxCbMaps = 8u;

    bool valid = false;
    bool rp_dirty = false;
    uint32_t pass_seq = 0u;
    uint32_t group_id = 0u;
    uint64_t dcb_base = 0ULL;
    uint64_t rp_gen = 0ULL;
    uint64_t cmdbuf_handle = 0ULL;
    uintptr_t pipeline_ptr = 0u;
    uint64_t pipeline_layout_handle = 0ULL;
    bool uses_push_descriptors = false;
    int32_t base_vertex = 0;
    uint32_t instance_offset = 0u;
    uint32_t last_cull_mode = 0u;
    uint32_t last_front_face = 0u;

    uint32_t vb_count = 0u;
    Ue3BpActiveVbMap vbs[kMaxVbMaps]{};

    uint32_t cb_count = 0u;
    Ue3BpActiveCbMap cbs[kMaxCbMaps]{};

    void Invalidate() noexcept {
        valid = false;
        rp_dirty = false;
    }
};

struct Ue3BpActiveState {
    bool pending_leader = false;
    uint32_t pending_pass_seq = 0u;
    uint32_t pending_group_id = 0u;
    uint32_t pending_slot_idx = kUe3BpSlotNone;
    uint64_t pending_dcb_base = 0ULL;

    Ue3BpActiveLeader leader{};

    uint64_t leaders = 0ULL;
    uint64_t active_draws = 0ULL;
    uint64_t recovered_draws = 0ULL;
    uint64_t cull_upd = 0ULL;
    uint64_t discard = 0ULL;
    uint64_t dis_ldr = 0ULL;
    uint64_t dis_rp_pre = 0ULL;
    uint64_t dis_rp_post = 0ULL;
    uint64_t dis_vb_cb = 0ULL;
    uint64_t dis_bar = 0ULL;
    uint64_t ldr_rej_null = 0ULL;
    uint64_t ldr_rej_sbo = 0ULL;
    uint64_t ldr_rej_vb = 0ULL;
    uint64_t ldr_rej_cb = 0ULL;
    uint64_t ldr_rej_sz = 0ULL;

    // Shadow leader material/resource reuse counters (T5077, 0 behavior impact).
    struct LdrMatEntry {
        uint64_t hash = 0ULL;
        uint32_t last_pass_seq = 0u;
    };
    static constexpr uint32_t kLdrMatTableSize = 1024u;
    static constexpr uint32_t kLdrMatTableMask = kLdrMatTableSize - 1u;
    static constexpr uint32_t kLdrMatMaxProbe = 16u;
    LdrMatEntry ldr_mat_table[kLdrMatTableSize]{};
    uint64_t ldr_mat_total = 0ULL;
    uint64_t ldr_mat_same_pass = 0ULL;
    uint64_t ldr_mat_prev_pass = 0ULL;
    uint64_t ldr_mat_new = 0ULL;

    // Carbon Fase B1/B2: 1024-entry (256 sets x 4-way LRU) leader cache.
    // Indexed by (policy_ptr, bss_ptr, list_id) — NEVER ta_bc_base; key also stores mrt_mask
    // and color_samples for exact compatibility matching.
    static constexpr uint32_t kLdrB1Sets = 512u;
    static constexpr uint32_t kLdrB1Ways = 4u;
    static constexpr uint32_t kLdrB1SetMask = kLdrB1Sets - 1u;
    static constexpr uint32_t kLdrB1MaxImgs = 64u;
    static constexpr uint32_t kLdrB1MaxUids = 16u;

    struct LdrB1Key {
        uint64_t policy_ptr = 0ULL;
        uint64_t bss_ptr = 0ULL;
        uint64_t color_samples = 0ULL;
        uint32_t list_id = 0u;
        uint32_t mrt_mask = 0u;

        [[nodiscard]] bool operator==(const LdrB1Key& o) const noexcept {
            return policy_ptr == o.policy_ptr && bss_ptr == o.bss_ptr &&
                   color_samples == o.color_samples && list_id == o.list_id &&
                   mrt_mask == o.mrt_mask;
        }
    };

    struct LdrMatImgDesc {
        uint32_t binding = 0u;
        uint64_t image_view = 0ULL;
        uint64_t sampler = 0ULL;
    };

    struct LdrB1Entry {
        bool valid = false;
        LdrB1Key key{};
        uint64_t last_use = 0ULL;
        uintptr_t pipeline_ptr = 0u;
        uint32_t vb_count = 0u;
        Ue3BpActiveVbMap vbs[Ue3BpActiveLeader::kMaxVbMaps]{};
        uint32_t cb_count = 0u;
        Ue3BpActiveCbMap cbs[Ue3BpActiveLeader::kMaxCbMaps]{};
        uint32_t img_desc_count = 0u;
        LdrMatImgDesc img_descs[kLdrB1MaxImgs]{};
        uint32_t image_uid_count = 0u;
        uint32_t image_uids[kLdrB1MaxUids]{};
    };

    LdrB1Entry ldr_b1_table[kLdrB1Sets][kLdrB1Ways]{};
    uint64_t ldr_b1_clock = 0ULL;
    uint64_t ldr_b1_hit = 0ULL;
    uint64_t ldr_b1_miss = 0ULL;
    uint64_t ldr_b1_mis_pipe = 0ULL;
    uint64_t ldr_b1_mis_desc = 0ULL;
    uint64_t ldr_b1_mis_vbcb = 0ULL;
    uint64_t ldr_b1_mis_img = 0ULL;
    uint64_t ldr_b1_evict = 0ULL;

    // Carbon Fase B2 active cached leader counters.
    uint64_t ldr_cached_exec = 0ULL;
    uint64_t ldr_cached_transit = 0ULL;
    uint64_t ldr_cached_discard = 0ULL;
    uint64_t ldr_cached_prod_sup = 0ULL;
    uint64_t ldr_cached_inv_gen = 0ULL;
    uint64_t disc_ctx = 0ULL;
    uint64_t disc_miss = 0ULL;
    uint64_t disc_geom = 0ULL;
    uint64_t disc_vb = 0ULL;
    uint64_t disc_cb = 0ULL;
    uint64_t disc_samp = 0ULL;
    uint64_t disc_img_alloc = 0ULL;
    uint64_t disc_img_uid = 0ULL;
    uint64_t disc_img_flag = 0ULL;
    uint64_t rp_reopen = 0ULL;
    uint64_t rp_reuse = 0ULL;

    struct LdrB1StoreResult {
        uint32_t set_idx = 0u;
        uint32_t way = 0u;
        bool evicted = false;
        bool mis_desc_or_img = false;
        LdrB1Key evicted_key{};
        const char* mis_vbcb_reason = nullptr;
        uint32_t mis_vbcb_idx = 0u;
        uint64_t mis_vbcb_old = 0ULL;
        uint64_t mis_vbcb_new = 0ULL;
    };

    static uint32_t HashLdrB1Set(uint64_t policy_ptr, uint64_t bss_ptr,
                                 uint32_t list_id) noexcept {
        uint64_t h = 14695981039346656037ULL;
        auto mix = [&](uint64_t v) noexcept {
            h ^= v;
            h *= 1099511628211ULL;
        };
        mix(policy_ptr);
        mix(bss_ptr);
        mix(static_cast<uint64_t>(list_id));
        h ^= h >> 33;
        return static_cast<uint32_t>(h) & kLdrB1SetMask;
    }

    static uint32_t HashLdrB1Key(const LdrB1Key& k) noexcept {
        return HashLdrB1Set(k.policy_ptr, k.bss_ptr, k.list_id);
    }

    static void StoreLdrB1Entry(LdrB1Entry& e, const LdrB1Key& key, uint64_t stamp,
                                const Ue3BpActiveLeader& ldr, const LdrMatImgDesc* sorted_imgs,
                                uint32_t img_count, const uint32_t* uids,
                                uint32_t uid_count) noexcept {
        e.valid = true;
        e.key = key;
        e.last_use = stamp;
        e.pipeline_ptr = ldr.pipeline_ptr;
        e.vb_count = ldr.vb_count;
        for (uint32_t i = 0u; i < ldr.vb_count && i < Ue3BpActiveLeader::kMaxVbMaps; ++i) {
            e.vbs[i] = ldr.vbs[i];
        }
        e.cb_count = ldr.cb_count;
        for (uint32_t i = 0u; i < ldr.cb_count && i < Ue3BpActiveLeader::kMaxCbMaps; ++i) {
            e.cbs[i] = ldr.cbs[i];
        }
        const uint32_t ic = (img_count < kLdrB1MaxImgs) ? img_count : kLdrB1MaxImgs;
        e.img_desc_count = ic;
        for (uint32_t i = 0u; i < ic; ++i) {
            e.img_descs[i] = sorted_imgs[i];
        }
        const uint32_t uc = (uid_count < kLdrB1MaxUids) ? uid_count : kLdrB1MaxUids;
        e.image_uid_count = uc;
        for (uint32_t i = 0u; i < uc; ++i) {
            e.image_uids[i] = uids[i];
        }
    }

    LdrB1StoreResult RecordLeaderB1(const LdrB1Key& key, const Ue3BpActiveLeader& ldr,
                                    const LdrMatImgDesc* sorted_imgs, uint32_t img_count,
                                    const uint32_t* uids, uint32_t uid_count) noexcept {
        const uint32_t set_idx = HashLdrB1Key(key);
        const uint64_t stamp = ++ldr_b1_clock;
        LdrB1Entry* set = ldr_b1_table[set_idx];
        LdrB1StoreResult res{};
        res.set_idx = set_idx;

        uint32_t victim = 0u;
        uint64_t oldest = UINT64_MAX;
        bool has_free = false;
        for (uint32_t w = 0u; w < kLdrB1Ways; ++w) {
            LdrB1Entry& e = set[w];
            if (e.valid && e.key == key) {
                e.last_use = stamp;
                res.way = w;
                bool mis_pipe = (e.pipeline_ptr != ldr.pipeline_ptr);
                bool mis_vbcb = false;
                if (e.vb_count != ldr.vb_count) {
                    mis_vbcb = true;
                    res.mis_vbcb_reason = "vb_count";
                    res.mis_vbcb_old = e.vb_count;
                    res.mis_vbcb_new = ldr.vb_count;
                } else if (e.cb_count != ldr.cb_count) {
                    mis_vbcb = true;
                    res.mis_vbcb_reason = "cb_count";
                    res.mis_vbcb_old = e.cb_count;
                    res.mis_vbcb_new = ldr.cb_count;
                }
                if (!mis_vbcb) {
                    for (uint32_t i = 0u; i < ldr.vb_count; ++i) {
                        if (e.vbs[i].stream_s != ldr.vbs[i].stream_s) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "vb_stream";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.vbs[i].stream_s;
                            res.mis_vbcb_new = ldr.vbs[i].stream_s;
                            break;
                        }
                        if (e.vbs[i].attr_offset != ldr.vbs[i].attr_offset) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "vb_off";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.vbs[i].attr_offset;
                            res.mis_vbcb_new = ldr.vbs[i].attr_offset;
                            break;
                        }
                        if (e.vbs[i].stride != ldr.vbs[i].stride) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "vb_stride";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.vbs[i].stride;
                            res.mis_vbcb_new = ldr.vbs[i].stride;
                            break;
                        }
                        if (e.vbs[i].size != ldr.vbs[i].size) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "vb_sz";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.vbs[i].size;
                            res.mis_vbcb_new = ldr.vbs[i].size;
                            break;
                        }
                    }
                }
                if (!mis_vbcb) {
                    for (uint32_t i = 0u; i < ldr.cb_count; ++i) {
                        if (e.cbs[i].dst_binding != ldr.cbs[i].dst_binding) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "cb_bind";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.cbs[i].dst_binding;
                            res.mis_vbcb_new = ldr.cbs[i].dst_binding;
                            break;
                        }
                        if (e.cbs[i].buf_idx != ldr.cbs[i].buf_idx) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "cb_buf_idx";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.cbs[i].buf_idx;
                            res.mis_vbcb_new = ldr.cbs[i].buf_idx;
                            break;
                        }
                        if (e.cbs[i].prod_slot != ldr.cbs[i].prod_slot) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "cb_slot";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.cbs[i].prod_slot;
                            res.mis_vbcb_new = ldr.cbs[i].prod_slot;
                            break;
                        }
                        if (e.cbs[i].size != ldr.cbs[i].size) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "cb_sz";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.cbs[i].size;
                            res.mis_vbcb_new = ldr.cbs[i].size;
                            break;
                        }
                        if (e.cbs[i].is_ps != ldr.cbs[i].is_ps) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "cb_ps";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.cbs[i].is_ps;
                            res.mis_vbcb_new = ldr.cbs[i].is_ps;
                            break;
                        }
                    }
                }
                const uint32_t ic = (img_count < kLdrB1MaxImgs) ? img_count : kLdrB1MaxImgs;
                bool mis_desc = (e.img_desc_count != ic);
                if (!mis_desc) {
                    for (uint32_t i = 0u; i < ic; ++i) {
                        if (e.img_descs[i].binding != sorted_imgs[i].binding ||
                            e.img_descs[i].image_view != sorted_imgs[i].image_view ||
                            e.img_descs[i].sampler != sorted_imgs[i].sampler) {
                            mis_desc = true;
                            break;
                        }
                    }
                }
                const uint32_t uc = (uid_count < kLdrB1MaxUids) ? uid_count : kLdrB1MaxUids;
                bool mis_img = (e.image_uid_count != uc);
                if (!mis_img) {
                    for (uint32_t i = 0u; i < uc; ++i) {
                        if (e.image_uids[i] != uids[i]) {
                            mis_img = true;
                            break;
                        }
                    }
                }
                if (!mis_pipe && !mis_desc && !mis_vbcb && !mis_img) {
                    ++ldr_b1_hit;
                } else {
                    if (mis_pipe) {
                        ++ldr_b1_mis_pipe;
                    }
                    if (mis_desc) {
                        ++ldr_b1_mis_desc;
                    }
                    if (mis_vbcb) {
                        ++ldr_b1_mis_vbcb;
                    }
                    if (mis_img) {
                        ++ldr_b1_mis_img;
                    }
                    StoreLdrB1Entry(e, key, stamp, ldr, sorted_imgs, img_count, uids, uid_count);
                }
                return res;
            }
            if (!e.valid && !has_free) {
                victim = w;
                has_free = true;
            } else if (!has_free && e.last_use < oldest) {
                oldest = e.last_use;
                victim = w;
            }
        }

        if (!has_free) {
            ++ldr_b1_evict;
            res.evicted = true;
            res.evicted_key = set[victim].key;
        }
        ++ldr_b1_miss;
        res.way = victim;
        StoreLdrB1Entry(set[victim], key, stamp, ldr, sorted_imgs, img_count, uids, uid_count);
        return res;
    }

    static uint64_t ComputeLeaderMatHash(uintptr_t pipeline_ptr, LdrMatImgDesc* imgs,
                                         uint32_t img_count) noexcept {
        // Insertion sort by (binding, image_view, sampler) — small fixed array, 0 allocations.
        for (uint32_t i = 1u; i < img_count; ++i) {
            const LdrMatImgDesc key = imgs[i];
            uint32_t j = i;
            while (j > 0u) {
                const LdrMatImgDesc& prev = imgs[j - 1u];
                const bool gt = (prev.binding > key.binding) ||
                                (prev.binding == key.binding &&
                                 (prev.image_view > key.image_view ||
                                  (prev.image_view == key.image_view &&
                                   prev.sampler > key.sampler)));
                if (!gt) {
                    break;
                }
                imgs[j] = prev;
                --j;
            }
            imgs[j] = key;
        }
        auto fnv_mix_u64 = [](uint64_t h, uint64_t v) noexcept -> uint64_t {
            for (uint32_t b = 0u; b < 8u; ++b) {
                h ^= (v >> (b * 8u)) & 0xFFULL;
                h *= 1099511628211ULL;
            }
            return h;
        };
        uint64_t h = 14695981039346656037ULL;
        h = fnv_mix_u64(h, static_cast<uint64_t>(pipeline_ptr));
        for (uint32_t i = 0u; i < img_count; ++i) {
            h = fnv_mix_u64(h, static_cast<uint64_t>(imgs[i].binding));
            h = fnv_mix_u64(h, imgs[i].image_view);
            h = fnv_mix_u64(h, imgs[i].sampler);
        }
        return (h == 0ULL) ? 1ULL : h;
    }

    void RecordLeaderMat(uint64_t mat_hash, uint32_t pass_seq) noexcept {
        if (mat_hash == 0ULL) {
            mat_hash = 1ULL;
        }
        ++ldr_mat_total;
        const uint32_t base = static_cast<uint32_t>(mat_hash ^ (mat_hash >> 32)) & kLdrMatTableMask;
        uint32_t evict_idx = base;
        bool evict_picked = false;
        for (uint32_t p = 0u; p < kLdrMatMaxProbe; ++p) {
            const uint32_t idx = (base + p) & kLdrMatTableMask;
            LdrMatEntry& e = ldr_mat_table[idx];
            if (e.hash == mat_hash) {
                if (e.last_pass_seq == pass_seq) {
                    ++ldr_mat_same_pass;
                } else {
                    ++ldr_mat_prev_pass;
                    e.last_pass_seq = pass_seq;
                }
                return;
            }
            if (e.hash == 0ULL) {
                e.hash = mat_hash;
                e.last_pass_seq = pass_seq;
                ++ldr_mat_new;
                return;
            }
            if (!evict_picked && e.last_pass_seq != pass_seq) {
                evict_idx = idx;
                evict_picked = true;
            }
        }
        ldr_mat_table[evict_idx].hash = mat_hash;
        ldr_mat_table[evict_idx].last_pass_seq = pass_seq;
        ++ldr_mat_new;
    }

    void OnLeaderToken(uint32_t pass_seq, uint32_t group_id, uint32_t slot_idx,
                       uint64_t dcb_base) noexcept {
        pending_leader = true;
        pending_pass_seq = pass_seq;
        pending_group_id = group_id;
        pending_slot_idx = slot_idx;
        pending_dcb_base = dcb_base;
    }

    void Invalidate() noexcept {
        leader.Invalidate();
        pending_leader = false;
        pending_slot_idx = kUe3BpSlotNone;
    }

    void MarkRenderPassDirty() noexcept {
        if (leader.valid) {
            leader.rp_dirty = true;
        }
    }

    [[nodiscard]] bool NeedsRecovery(uint64_t cur_rp_gen,
                                     uint64_t cur_cmdbuf_handle) const noexcept {
        return leader.rp_dirty || leader.rp_gen != cur_rp_gen ||
               leader.cmdbuf_handle != cur_cmdbuf_handle;
    }

    void OnRecovered(uint64_t new_rp_gen, uint64_t new_cmdbuf_handle) noexcept {
        leader.rp_gen = new_rp_gen;
        leader.cmdbuf_handle = new_cmdbuf_handle;
        leader.rp_dirty = false;
        ++recovered_draws;
    }

    static uint32_t ComputeFollowerVbSize(const Ue3BpShadowSlot& slot,
                                          const Ue3BpActiveVbMap& vb_map) noexcept {
        const uint32_t s = vb_map.stream_s;
        if (s < kUe3BpMaxVbs && slot.vb[s].size > vb_map.attr_offset) {
            return static_cast<uint32_t>(slot.vb[s].size - vb_map.attr_offset);
        }
        if (vb_map.stride != 0u) {
            const uint64_t need =
                (static_cast<uint64_t>(slot.max_vtx) + 1ULL) * static_cast<uint64_t>(vb_map.stride);
            if (need > vb_map.attr_offset) {
                const uint64_t rem = need - vb_map.attr_offset;
                return (rem > 0xFFFFFFFFULL) ? 0xFFFFFFFFu : static_cast<uint32_t>(rem);
            }
        }
        return (vb_map.size != 0u) ? vb_map.size : 64u;
    }

    static bool MapLeaderVbs(const Ue3BpShadowSlot& slot_leader, const Ue3BpShadowCpVb* cp_vbs,
                             const uint32_t* cp_vb_sizes, uint32_t cp_vb_count,
                             Ue3BpActiveVbMap out[Ue3BpActiveLeader::kMaxVbMaps],
                             uint32_t& out_count) noexcept {
        out_count = 0u;
        if (cp_vb_count == 0u || cp_vb_count > Ue3BpActiveLeader::kMaxVbMaps ||
            slot_leader.vb_valid_mask == 0u || cp_vbs == nullptr || cp_vb_sizes == nullptr) {
            return false;
        }
        for (uint32_t i = 0u; i < cp_vb_count; ++i) {
            bool found = false;
            for (uint32_t s = 0u; s < kUe3BpMaxVbs; ++s) {
                if (((slot_leader.vb_valid_mask >> s) & 1u) == 0u) {
                    continue;
                }
                const uint32_t stride = slot_leader.vb[s].stride;
                if (stride != cp_vbs[i].stride) {
                    continue;
                }
                if (cp_vbs[i].addr < slot_leader.vb[s].addr) {
                    continue;
                }
                const uint64_t bound =
                    (slot_leader.vb[s].size != 0u)
                        ? static_cast<uint64_t>(slot_leader.vb[s].size)
                        : static_cast<uint64_t>(stride != 0u ? stride : 4u);
                const uint64_t delta = cp_vbs[i].addr - slot_leader.vb[s].addr;
                if (delta < bound) {
                    out[i].stream_s = s;
                    out[i].attr_offset = delta;
                    out[i].stride = cp_vbs[i].stride;
                    out[i].size = cp_vb_sizes[i];
                    found = true;
                    break;
                }
            }
            if (!found) {
                return false;
            }
        }
        out_count = cp_vb_count;
        return true;
    }

    static bool MatchStageCbSlot(const Ue3BpShadowCb captured[kUe3BpMaxCbs],
                                 const uint8_t* cp_data, uint32_t cp_size,
                                 uint32_t preferred_idx, uint32_t& out_slot,
                                 const uint8_t* cb_blob = nullptr) noexcept {
        if (cb_blob == nullptr || cp_size == 0u || cp_data == nullptr ||
            cp_size > kUe3BpCbMaxBytes) {
            return false;
        }
        auto cb_matches = [&](const Ue3BpShadowCb& cb) noexcept -> bool {
            if (cb.valid == 0u || cb.copied_bytes < cp_size) {
                return false;
            }
            uint32_t cmp_len = cp_size;
            if (cb.dirty != 0u && cb.dirty_bytes > 0u && cb.dirty_bytes < cmp_len) {
                cmp_len = cb.dirty_bytes;
            }
            if (cmp_len == 0u || cb.blob_off > kUe3BpCbBlobBytes ||
                cmp_len > (kUe3BpCbBlobBytes - cb.blob_off)) {
                return false;
            }
            return std::memcmp(cp_data, cb_blob + cb.blob_off, cmp_len) == 0;
        };
        if (preferred_idx < kUe3BpMaxCbs && cb_matches(captured[preferred_idx])) {
            out_slot = preferred_idx;
            return true;
        }
        for (uint32_t s = 0u; s < kUe3BpMaxCbs; ++s) {
            if (s == preferred_idx) {
                continue;
            }
            if (cb_matches(captured[s])) {
                out_slot = s;
                return true;
            }
        }
        return false;
    }

    bool ValidateFollower(uint32_t pass_seq, uint32_t group_id, uint64_t dcb_base,
                          uint64_t /*cur_rp_gen*/, const Ue3BpShadowSlot* slot) noexcept {
        if (!leader.valid || leader.pass_seq != pass_seq || leader.group_id != group_id ||
            leader.dcb_base != dcb_base) {
            ++dis_ldr;
            ++discard;
            return false;
        }
        if (slot == nullptr || slot->pass_seq != pass_seq || slot->group_id != group_id ||
            slot->geom_valid == 0u || slot->num_prims == 0u || slot->ib_guest_addr == 0ULL) {
            ++discard;
            return false;
        }
        if (slot->vb_valid_mask == 0u || leader.vb_count == 0u) {
            ++dis_vb_cb;
            ++discard;
            return false;
        }
        for (uint32_t i = 0u; i < leader.vb_count; ++i) {
            const uint32_t s = leader.vbs[i].stream_s;
            if (s >= kUe3BpMaxVbs || ((slot->vb_valid_mask >> s) & 1u) == 0u) {
                ++dis_vb_cb;
                ++discard;
                return false;
            }
        }
        for (uint32_t i = 0u; i < leader.cb_count; ++i) {
            const uint32_t s = leader.cbs[i].prod_slot;
            if (s >= kUe3BpMaxCbs) {
                ++dis_vb_cb;
                ++discard;
                return false;
            }
            const Ue3BpShadowCb& cb = (leader.cbs[i].is_ps != 0u) ? slot->cb_ps[s] : slot->cb_vs[s];
            if (cb.valid == 0u || cb.copied_bytes < leader.cbs[i].size) {
                ++dis_vb_cb;
                ++discard;
                return false;
            }
        }
        return true;
    }
};

// Block 2 Stage 2: isolated B2/B3 cache state for dynamic lists (L5/L6/L7).
// ZERO eviction of static BasePass B2 (0..4).
struct Ue3BpDynB1State {
    static constexpr uint32_t kDynB1Sets = 4096u;
    static constexpr uint32_t kDynB1Ways = 4u;
    static constexpr uint32_t kDynB1SetMask = kDynB1Sets - 1u;

    struct ListStats {
        uint64_t seen = 0ULL;
        uint64_t hit = 0ULL;
        uint64_t miss = 0ULL;
        uint64_t mis_pipe = 0ULL;
        uint64_t mis_desc = 0ULL;
        uint64_t mis_img = 0ULL;
        uint64_t mis_vbcb = 0ULL;
        uint64_t evict = 0ULL;
        uint64_t exec = 0ULL;
        uint64_t disc = 0ULL;
        uint64_t disc_ctx = 0ULL;
        uint64_t disc_miss = 0ULL;
        uint64_t disc_geom = 0ULL;
        uint64_t disc_vb = 0ULL;
        uint64_t disc_cb = 0ULL;
        uint64_t disc_samp = 0ULL;
        uint64_t disc_img_alloc = 0ULL;
        uint64_t disc_img_uid = 0ULL;
        uint64_t disc_img_flag = 0ULL;
        uint64_t rp_reopen = 0ULL;
        uint64_t rp_reuse = 0ULL;
        uint64_t transit = 0ULL;
    };

    bool pending_shadow = false;
    uint32_t pending_pass_seq = 0u;
    uint32_t pending_slot_idx = kUe3BpSlotNone;

    Ue3BpActiveState::LdrB1Entry table[kDynB1Sets][kDynB1Ways]{};
    uint64_t clock = 0ULL;
    ListStats stats[kUe3BpDynNumLists]{};

    static uint32_t HashSet(uint64_t policy_ptr, uint64_t bss_ptr, uint32_t list_id) noexcept {
        uint64_t h = 14695981039346656037ULL;
        h ^= policy_ptr;
        h *= 1099511628211ULL;
        h ^= bss_ptr;
        h *= 1099511628211ULL;
        h ^= static_cast<uint64_t>(list_id);
        h *= 1099511628211ULL;
        h ^= h >> 33;
        return static_cast<uint32_t>(h) & kDynB1SetMask;
    }

    static uint32_t HashSet(const Ue3BpActiveState::LdrB1Key& k) noexcept {
        return HashSet(k.policy_ptr, k.bss_ptr, k.list_id);
    }

    void OnDynToken(uint32_t pass_seq, uint32_t slot_idx) noexcept {
        pending_shadow = true;
        pending_pass_seq = pass_seq;
        pending_slot_idx = slot_idx;
    }

    void ClearPending() noexcept {
        pending_shadow = false;
        pending_slot_idx = kUe3BpSlotNone;
    }

    Ue3BpActiveState::LdrB1StoreResult RecordDynShadow(
        uint32_t list_id, const Ue3BpActiveState::LdrB1Key& key, const Ue3BpActiveLeader& ldr,
        const Ue3BpActiveState::LdrMatImgDesc* sorted_imgs, uint32_t img_count,
        const uint32_t* uids, uint32_t uid_count) noexcept {
        Ue3BpActiveState::LdrB1StoreResult res{};
        if (list_id < kUe3BpDynFirstList ||
            list_id >= (kUe3BpDynFirstList + kUe3BpDynNumLists)) {
            return res;
        }
        ListStats& st = stats[list_id - kUe3BpDynFirstList];
        ++st.seen;

        const uint32_t set_idx = HashSet(key);
        const uint64_t stamp = ++clock;
        Ue3BpActiveState::LdrB1Entry* set = table[set_idx];
        res.set_idx = set_idx;

        uint32_t victim = 0u;
        uint64_t oldest = UINT64_MAX;
        bool has_free = false;
        for (uint32_t w = 0u; w < kDynB1Ways; ++w) {
            Ue3BpActiveState::LdrB1Entry& e = set[w];
            if (e.valid && e.key == key) {
                e.last_use = stamp;
                res.way = w;
                bool mis_pipe = (e.pipeline_ptr != ldr.pipeline_ptr);
                bool mis_vbcb = false;
                if (e.vb_count != ldr.vb_count) {
                    mis_vbcb = true;
                    res.mis_vbcb_reason = "vb_count";
                    res.mis_vbcb_old = e.vb_count;
                    res.mis_vbcb_new = ldr.vb_count;
                } else if (e.cb_count != ldr.cb_count) {
                    mis_vbcb = true;
                    res.mis_vbcb_reason = "cb_count";
                    res.mis_vbcb_old = e.cb_count;
                    res.mis_vbcb_new = ldr.cb_count;
                }
                if (!mis_vbcb) {
                    for (uint32_t i = 0u; i < ldr.vb_count; ++i) {
                        if (e.vbs[i].stream_s != ldr.vbs[i].stream_s) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "vb_stream";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.vbs[i].stream_s;
                            res.mis_vbcb_new = ldr.vbs[i].stream_s;
                            break;
                        }
                        if (e.vbs[i].attr_offset != ldr.vbs[i].attr_offset) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "vb_off";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.vbs[i].attr_offset;
                            res.mis_vbcb_new = ldr.vbs[i].attr_offset;
                            break;
                        }
                        if (e.vbs[i].stride != ldr.vbs[i].stride) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "vb_stride";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.vbs[i].stride;
                            res.mis_vbcb_new = ldr.vbs[i].stride;
                            break;
                        }
                        if (e.vbs[i].size != ldr.vbs[i].size) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "vb_sz";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.vbs[i].size;
                            res.mis_vbcb_new = ldr.vbs[i].size;
                            break;
                        }
                    }
                }
                if (!mis_vbcb) {
                    for (uint32_t i = 0u; i < ldr.cb_count; ++i) {
                        if (e.cbs[i].dst_binding != ldr.cbs[i].dst_binding) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "cb_bind";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.cbs[i].dst_binding;
                            res.mis_vbcb_new = ldr.cbs[i].dst_binding;
                            break;
                        }
                        if (e.cbs[i].buf_idx != ldr.cbs[i].buf_idx) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "cb_buf_idx";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.cbs[i].buf_idx;
                            res.mis_vbcb_new = ldr.cbs[i].buf_idx;
                            break;
                        }
                        if (e.cbs[i].prod_slot != ldr.cbs[i].prod_slot) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "cb_slot";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.cbs[i].prod_slot;
                            res.mis_vbcb_new = ldr.cbs[i].prod_slot;
                            break;
                        }
                        if (e.cbs[i].size != ldr.cbs[i].size) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "cb_sz";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.cbs[i].size;
                            res.mis_vbcb_new = ldr.cbs[i].size;
                            break;
                        }
                        if (e.cbs[i].is_ps != ldr.cbs[i].is_ps) {
                            mis_vbcb = true;
                            res.mis_vbcb_reason = "cb_ps";
                            res.mis_vbcb_idx = i;
                            res.mis_vbcb_old = e.cbs[i].is_ps;
                            res.mis_vbcb_new = ldr.cbs[i].is_ps;
                            break;
                        }
                    }
                }
                const uint32_t ic =
                    (img_count < Ue3BpActiveState::kLdrB1MaxImgs) ? img_count
                                                                 : Ue3BpActiveState::kLdrB1MaxImgs;
                bool mis_desc = (e.img_desc_count != ic);
                if (!mis_desc) {
                    for (uint32_t i = 0u; i < ic; ++i) {
                        if (e.img_descs[i].binding != sorted_imgs[i].binding ||
                            e.img_descs[i].image_view != sorted_imgs[i].image_view ||
                            e.img_descs[i].sampler != sorted_imgs[i].sampler) {
                            mis_desc = true;
                            break;
                        }
                    }
                }
                const uint32_t uc =
                    (uid_count < Ue3BpActiveState::kLdrB1MaxUids) ? uid_count
                                                                 : Ue3BpActiveState::kLdrB1MaxUids;
                bool mis_img = (e.image_uid_count != uc);
                if (!mis_img) {
                    for (uint32_t i = 0u; i < uc; ++i) {
                        if (e.image_uids[i] != uids[i]) {
                            mis_img = true;
                            break;
                        }
                    }
                }
                if (!mis_pipe && !mis_desc && !mis_vbcb && !mis_img) {
                    ++st.hit;
                } else {
                    if (mis_pipe) {
                        ++st.mis_pipe;
                    }
                    if (mis_desc) {
                        ++st.mis_desc;
                    }
                    if (mis_vbcb) {
                        ++st.mis_vbcb;
                    }
                    if (mis_img) {
                        ++st.mis_img;
                    }
                    if (mis_desc || mis_img) {
                        res.mis_desc_or_img = true;
                    }
                    Ue3BpActiveState::StoreLdrB1Entry(e, key, stamp, ldr, sorted_imgs, img_count,
                                                      uids, uid_count);
                }
                return res;
            }
            if (!e.valid && !has_free) {
                victim = w;
                has_free = true;
            } else if (!has_free && e.last_use < oldest) {
                oldest = e.last_use;
                victim = w;
            }
        }

        if (!has_free) {
            ++st.evict;
            res.evicted = true;
            res.evicted_key = set[victim].key;
        }
        ++st.miss;
        res.way = victim;
        Ue3BpActiveState::StoreLdrB1Entry(set[victim], key, stamp, ldr, sorted_imgs, img_count,
                                          uids, uid_count);
        return res;
    }
};

} // namespace me1
