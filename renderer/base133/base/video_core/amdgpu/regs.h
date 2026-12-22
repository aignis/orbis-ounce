// SPDX-FileCopyrightText: Copyright 2025 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <algorithm>
#include <bitset>
#include <cstring>
#include <vector>
#include "video_core/amdgpu/regs_color.h"
#include "video_core/amdgpu/regs_depth.h"
#include "video_core/amdgpu/regs_primitive.h"
#include "video_core/amdgpu/regs_shader.h"
#include "video_core/amdgpu/regs_texture.h"
#include "video_core/amdgpu/regs_vertex.h"

namespace AmdGpu {

#define DO_CONCAT2(x, y) x##y
#define CONCAT2(x, y) DO_CONCAT2(x, y)
#define INSERT_PADDING_WORDS(num_words)                                                            \
    [[maybe_unused]] std::array<u32, num_words> CONCAT2(pad, __LINE__)

union Regs {
    static constexpr u32 NumRegs = 0xD000;
    static constexpr u32 UconfigRegWordOffset = 0xC000;
    static constexpr u32 ContextRegWordOffset = 0xA000;
    static constexpr u32 ConfigRegWordOffset = 0x2000;
    static constexpr u32 ShRegWordOffset = 0x2C00;

    struct {
        INSERT_PADDING_WORDS(11272);
        ShaderProgram ps_program;
        INSERT_PADDING_WORDS(44);
        ShaderProgram vs_program;
        INSERT_PADDING_WORDS(44);
        ShaderProgram gs_program;
        INSERT_PADDING_WORDS(44);
        ShaderProgram es_program;
        INSERT_PADDING_WORDS(44);
        ShaderProgram hs_program;
        INSERT_PADDING_WORDS(44);
        ShaderProgram ls_program;
        INSERT_PADDING_WORDS(164);
        ComputeProgram cs_program;
        INSERT_PADDING_WORDS(29104);
        DepthRenderControl depth_render_control;
        INSERT_PADDING_WORDS(1);
        DepthView depth_view;
        DepthRenderOverride depth_render_override;
        INSERT_PADDING_WORDS(1);
        Address depth_htile_data_base;
        INSERT_PADDING_WORDS(2);
        float depth_bounds_min;
        float depth_bounds_max;
        u32 stencil_clear;
        float depth_clear;
        Scissor screen_scissor;
        INSERT_PADDING_WORDS(2);
        DepthBuffer depth_buffer;
        INSERT_PADDING_WORDS(8);
        BorderColorBuffer ta_bc_base;
        INSERT_PADDING_WORDS(94);
        WindowOffset window_offset;
        ViewportScissor window_scissor;
        INSERT_PADDING_WORDS(11);
        ColorBufferMask color_target_mask;
        ColorBufferMask color_shader_mask;
        ViewportScissor generic_scissor;
        INSERT_PADDING_WORDS(2);
        std::array<ViewportScissor, NUM_VIEWPORTS> viewport_scissors;
        std::array<ViewportDepth, NUM_VIEWPORTS> viewport_depths;
        INSERT_PADDING_WORDS(46);
        u32 index_offset;
        u32 primitive_restart_index;
        INSERT_PADDING_WORDS(1);
        BlendConstants blend_constants;
        INSERT_PADDING_WORDS(2);
        StencilControl stencil_control;
        StencilRefMask stencil_ref_front;
        StencilRefMask stencil_ref_back;
        INSERT_PADDING_WORDS(1);
        std::array<ViewportBounds, NUM_VIEWPORTS> viewports;
        std::array<ClipUserData, NUM_CLIP_PLANES> clip_user_data;
        INSERT_PADDING_WORDS(10);
        std::array<PsInputControl, 32> ps_inputs;
        VsOutputConfig vs_output_config;
        INSERT_PADDING_WORDS(1);
        PsInput ps_input_ena;
        PsInput ps_input_addr;
        INSERT_PADDING_WORDS(1);
        u32 num_interp : 6;
        INSERT_PADDING_WORDS(12);
        ShaderPosFormat shader_pos_format;
        ShaderExportFormat z_export_format;
        ColorExportFormat color_export_format;
        INSERT_PADDING_WORDS(26);
        std::array<BlendControl, NUM_COLOR_BUFFERS> blend_control;
        INSERT_PADDING_WORDS(17);
        IndexBufferBase index_base_address;
        INSERT_PADDING_WORDS(1);
        u32 draw_initiator;
        INSERT_PADDING_WORDS(3);
        DepthControl depth_control;
        INSERT_PADDING_WORDS(1);
        ColorControl color_control;
        DepthShaderControl depth_shader_control;
        ClipperControl clipper_control;
        PolygonControl polygon_control;
        ViewportControl viewport_control;
        VsOutputControl vs_output_control;
        INSERT_PADDING_WORDS(122);
        LineControl line_control;
        INSERT_PADDING_WORDS(4);
        TessFactorClamp hs_clamp;
        INSERT_PADDING_WORDS(7);
        GsMode vgt_gs_mode;
        GsOnchip vgt_gs_onchip_control;
        ModeControl mode_control;
        INSERT_PADDING_WORDS(5);
        RingOffset vgt_gsvs_ring_offset_1;
        RingOffset vgt_gsvs_ring_offset_2;
        RingOffset vgt_gsvs_ring_offset_3;
        GsOutPrimitiveType vgt_gs_out_prim_type;
        INSERT_PADDING_WORDS(1);
        u32 index_size;
        u32 max_index_size;
        IndexBufferType index_buffer_type;
        INSERT_PADDING_WORDS(1);
        u32 enable_primitive_id;
        INSERT_PADDING_WORDS(3);
        u32 enable_primitive_restart;
        INSERT_PADDING_WORDS(2);
        u32 vgt_instance_step_rate_0;
        u32 vgt_instance_step_rate_1;
        INSERT_PADDING_WORDS(1);
        u32 vgt_esgs_ring_itemsize;
        u32 vgt_gsvs_ring_itemsize;
        INSERT_PADDING_WORDS(33);
        u32 vgt_gs_max_vert_out : 11;
        INSERT_PADDING_WORDS(6);
        ShaderStageEnable stage_enable;
        LsHsConfig ls_hs_config;
        u32 vgt_gs_vert_itemsize[4];
        TessellationConfig tess_config;
        INSERT_PADDING_WORDS(3);
        PolygonOffset poly_offset;
        GsInstances vgt_gs_instance_cnt;
        StreamOutConfig vgt_strmout_config;
        StreamOutBufferConfig vgt_strmout_buffer_config;
        INSERT_PADDING_WORDS(17);
        AaConfig aa_config;
        INSERT_PADDING_WORDS(31);
        ColorBuffer color_buffers[NUM_COLOR_BUFFERS];
        INSERT_PADDING_WORDS(7343);
        StreamOutControl cp_strmout_cntl;
        INSERT_PADDING_WORDS(512);
        u32 vgt_esgs_ring_size;
        u32 vgt_gsvs_ring_size;
        PrimitiveType primitive_type;
        INSERT_PADDING_WORDS(9);
        u32 num_indices;
        VgtNumInstances num_instances;
        INSERT_PADDING_WORDS(2);
        TessFactorMemoryBase vgt_tf_memory_base;
    };
    std::array<u32, NumRegs> reg_array;

    const ShaderProgram* ProgramForStage(u32 index) const {
        switch (index) {
        case 0:
            return &ps_program;
        case 1:
            return &vs_program;
        case 2:
            return &gs_program;
        case 3:
            return &es_program;
        case 4:
            return &hs_program;
        case 5:
            return &ls_program;
        }
        return nullptr;
    }

    bool IsClipDisabled() const {
        return clipper_control.clip_disable || primitive_type == PrimitiveType::RectList;
    }

    static constexpr u32 ContextPipelineMaskOffset = ContextRegWordOffset;
    static constexpr u32 ContextPipelineMaskWords = 16; // 1024 context regs: 0xA000..0xA3FF
    static constexpr std::array<u64, ContextPipelineMaskWords> ContextPipelineMask = []() {
        std::array<u64, ContextPipelineMaskWords> mask{};
        const auto mark = [&](u32 reg_begin, u32 reg_end) {
            for (u32 r = reg_begin; r < reg_end; ++r) {
                const u32 idx = r - ContextPipelineMaskOffset;
                mask[idx >> 6] |= (u64{1} << (idx & 63u));
            }
        };
        // Depth render control/view/override/htile, clear & screen scissor, depth buffer
        mark(0xA000, 0xA008);
        mark(0xA00A, 0xA018);
        // Window/scissor/color masks/viewports/viewport scissors & depths
        mark(0xA080, 0xA0D4);
        mark(0xA10F, 0xA16F);
        // PS inputs, shader formats, blend control
        mark(0xA191, 0xA1E8);
        // Depth/color/shader/clipper/polygon/viewport/vs_output controls
        mark(0xA200, 0xA208);
        // Tessellation & geometry stage configs, step rates, ring item sizes
        mark(0xA287, 0xA29C);
        mark(0xA2A8, 0xA2AD);
        mark(0xA2CE, 0xA2DC);
        mark(0xA2E4, 0xA2E7);
        mark(0xA2F8, 0xA2F9);
        // Color buffers 0..7
        mark(0xA318, 0xA390);
        return mask;
    }();

    static constexpr std::array<u64, ContextPipelineMaskWords> ContextRenderTargetMask = []() {
        std::array<u64, ContextPipelineMaskWords> mask{};
        const auto mark = [&](u32 reg_begin, u32 reg_end) {
            for (u32 r = reg_begin; r < reg_end; ++r) {
                const u32 idx = r - ContextPipelineMaskOffset;
                mask[idx >> 6] |= (u64{1} << (idx & 63u));
            }
        };
        // depth_render_control, depth_view, depth_htile_data_base, stencil_clear, depth_clear,
        // depth_buffer (0xA000..0xA017)
        mark(0xA000, 0xA018);
        // color_target_mask (0xA08E)
        mark(0xA08E, 0xA08F);
        // depth_control (0xA200), color_control (0xA202)
        mark(0xA200, 0xA201);
        mark(0xA202, 0xA203);
        // color_buffers[0..7] (0xA318..0xA38F)
        mark(0xA318, 0xA390);
        return mask;
    }();

    static constexpr bool ContextRegAffectsMask(const std::array<u64, ContextPipelineMaskWords>& mask,
                                                u32 reg_addr, u32 num_words) noexcept {
        if (num_words == 0) {
            return false;
        }
        const u32 end_addr = reg_addr + num_words;
        const u32 lo = reg_addr > ContextPipelineMaskOffset ? reg_addr : ContextPipelineMaskOffset;
        const u32 hi_limit = ContextPipelineMaskOffset + ContextPipelineMaskWords * 64u;
        const u32 hi = end_addr < hi_limit ? end_addr : hi_limit;
        if (lo >= hi) {
            return false;
        }
        const u32 start = lo - ContextPipelineMaskOffset;
        const u32 end = hi - ContextPipelineMaskOffset;
        const u32 first_word = start >> 6;
        const u32 last_word = (end - 1) >> 6;
        if (first_word == last_word) {
            const u32 width = end - start;
            const u64 bits = (width == 64u) ? ~u64{0} : ((u64{1} << width) - 1u) << (start & 63u);
            return (mask[first_word] & bits) != 0;
        }
        const u64 head_bits = ~u64{0} << (start & 63u);
        if ((mask[first_word] & head_bits) != 0) {
            return true;
        }
        for (u32 w = first_word + 1; w < last_word; ++w) {
            if (mask[w] != 0) {
                return true;
            }
        }
        const u32 tail_count = ((end - 1) & 63u) + 1u;
        const u64 tail_bits = (tail_count == 64u) ? ~u64{0} : ((u64{1} << tail_count) - 1u);
        return (mask[last_word] & tail_bits) != 0;
    }

    static constexpr bool ContextRegAffectsGraphicsPipeline(u32 reg_addr, u32 num_words) noexcept {
        return ContextRegAffectsMask(ContextPipelineMask, reg_addr, num_words);
    }

    static constexpr bool ContextRegAffectsRenderTarget(u32 reg_addr, u32 num_words) noexcept {
        return ContextRegAffectsMask(ContextRenderTargetMask, reg_addr, num_words);
    }

    static constexpr bool UconfigRegAffectsGraphicsPipeline(u32 reg_addr, u32 num_words) noexcept {
        if (num_words == 0) {
            return false;
        }
        const u32 end_addr = reg_addr + num_words;
        // vgt_esgs_ring_size (0xC240), vgt_gsvs_ring_size (0xC241), primitive_type (0xC242),
        // vgt_tf_memory_base (0xC250..0xC251)
        const bool overlaps_prim = (reg_addr < 0xC243u) && (end_addr > 0xC240u);
        const bool overlaps_tf = (reg_addr < 0xC252u) && (end_addr > 0xC250u);
        return overlaps_prim || overlaps_tf;
    }

    void SetDefaults();
};

// Ported from cpypwn/bloodborne-ounce@5e5806cd (GPL-2.0-or-later) / shadPS4.
// Register blocks written by a stretch of packets, and their values at its end.
struct RegDirty {
    static constexpr u32 BlockWords = 32;
    static constexpr u32 NumBlocks = Regs::NumRegs / BlockWords;
    std::bitset<NumBlocks> blocks;
    bool reset = false; ///< ClearState: defaults, then only the blocks marked after it

    void Mark(u32 word, u32 count) {
        if (count == 0 || word >= Regs::NumRegs) {
            return;
        }
        const u32 last = std::min(word + count, Regs::NumRegs) - 1;
        for (u32 block = word / BlockWords; block <= last / BlockWords; ++block) {
            blocks.set(block);
        }
    }
    template <typename T>
    void MarkField(const Regs& regs, const T& field) {
        const auto offset = reinterpret_cast<const u8*>(&field) -
                            reinterpret_cast<const u8*>(regs.reg_array.data());
        Mark(u32(offset / sizeof(u32)), u32((sizeof(T) + sizeof(u32) - 1) / sizeof(u32)));
    }
    void Clear() {
        blocks.reset();
        reset = false;
    }
};

struct RegDelta {
    bool reset = false;
    std::vector<u16> blocks;
    std::vector<u32> words;

    void Capture(const Regs& regs, const RegDirty& dirty) {
        reset = dirty.reset;
        blocks.clear();
        words.clear();
        for (size_t block = dirty.blocks._Find_first(); block < RegDirty::NumBlocks;
             block = dirty.blocks._Find_next(block)) {
            blocks.push_back(u16(block));
            const u32* src = regs.reg_array.data() + block * RegDirty::BlockWords;
            words.insert(words.end(), src, src + RegDirty::BlockWords);
        }
    }
    void Apply(Regs& regs) const {
        if (reset) {
            regs.SetDefaults();
        }
        for (size_t i = 0; i < blocks.size(); ++i) {
            std::memcpy(regs.reg_array.data() + blocks[i] * RegDirty::BlockWords,
                        words.data() + i * RegDirty::BlockWords,
                        RegDirty::BlockWords * sizeof(u32));
        }
    }
};

#undef DO_CONCAT2
#undef CONCAT2
#undef INSERT_PADDING_WORDS

} // namespace AmdGpu
