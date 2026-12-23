// Render-target state of a draw, decoded with shadPS4's register layout (AmdGpu::Regs, vendored under
// third_party/shadps4_shader/src/video_core/amdgpu/regs*.h, GPL-2.0-or-later, shadPS4 Emulator Project), plus a small
// render-target registry in the spirit of shadPS4's texture_cache (images keyed by guest address, reused between
// passes). Plain integers only: me1_replay.cpp turns them into Vulkan state.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

struct RtColor {
    bool valid = false;
    uint32_t slot = 0;
    uint64_t base = 0;                 // guest address (CB_COLOR*_BASE << 8)
    uint32_t pitch = 0, height = 0;    // texels, derived like ColorBuffer::Pitch()/Height()
    uint32_t data_format = 0;          // AmdGpu::DataFormat after RemapDataFormat
    uint32_t number_format = 0;        // AmdGpu::NumberFormat after RemapNumberFormat
    uint32_t tile_mode = 0;
    uint32_t samples = 1;
    uint32_t comp_swap = 0;
    uint32_t write_mask = 0xf;         // CB_TARGET_MASK nibble
    bool fast_clear = false;
    uint32_t clear_word0 = 0, clear_word1 = 0;
};
struct RtDepth {
    bool valid = false;                // depth plane present
    bool stencil_valid = false;
    uint64_t z_base = 0, stencil_base = 0;
    uint32_t pitch = 0, height = 0;
    uint32_t z_format = 0;             // 1 = Z16, 3 = Z32F
    uint32_t tile_mode = 0;
    uint32_t samples = 1;
    bool z_read_only = false, stencil_read_only = false;
    bool clear_depth = false, clear_stencil = false;   // DB_RENDER_CONTROL
    float clear_z = 1.0f;
    uint32_t clear_stencil_value = 0;
};
struct RtBlend {
    bool enable = false, separate_alpha = false;
    uint32_t color_src = 0, color_dst = 0, color_fn = 0;   // BlendControl::BlendFactor / BlendFunc values
    uint32_t alpha_src = 0, alpha_dst = 0, alpha_fn = 0;
};
struct RtDraw {
    RtColor color[8];
    RtBlend blend[8];
    RtDepth depth;
    // DB_DEPTH_CONTROL
    bool depth_test = false, depth_write = false, stencil_test = false;
    uint32_t depth_func = 7;           // CompareFunc: 0 Never .. 7 Always
    // viewport 0 (PA_CL_VPORT_*) and the intersected scissor (generic ∩ window ∩ viewport-scissor 0), in pixels
    bool has_viewport = false;
    bool clip_disable = false;         // Regs::IsClipDisabled(): clipper off or RectList; the VS converts screen -> NDC itself
    float vp_xscale = 0, vp_xoffset = 0, vp_yscale = 0, vp_yoffset = 0, vp_zscale = 1, vp_zoffset = 0;
    int32_t scissor_x0 = 0, scissor_y0 = 0, scissor_x1 = 0, scissor_y1 = 0;
    float blend_constants[4] = {0, 0, 0, 0};
    uint32_t primitive_type = 0;
    uint32_t color_control_mode = 1;   // ColorControl::OperationMode
    uint32_t rop3 = 0xcc;
};

constexpr uint32_t kRtRegisterWords = 0xd000;
// regs: the captured register file (index = word offset, same as AmdGpu::Regs::reg_array).
void shadps4_rt_decode(const uint32_t* regs, RtDraw* out);

// ---- registry --------------------------------------------------------------------------------------------------
// One entry per distinct (base, data_format, number_format, width, height) written as a colour target; depth entries
// are keyed the same way with kind = 1. `writer` is the index of the last draw that rendered into it, `first_draw`
// the first; the replay creates one VkImage per entry and samples it when a later T# has the same base.
struct RtEntry {
    uint32_t kind = 0;                 // 0 colour, 1 depth
    uint64_t base = 0;
    uint32_t data_format = 0, number_format = 0, width = 0, height = 0;
    uint32_t first_draw = 0, last_draw = 0, writes = 0;
    uint32_t id = 0;
};
class RtRegistry {
public:
    // Returns the entry for the target, creating it on first use (marks it written by `draw`).
    uint32_t touch_color(const RtColor& c, uint32_t draw);
    uint32_t touch_depth(const RtDraw& d, uint32_t draw);
    // Entry whose colour image covers a texture read at `base` (exact base match), or -1. `before_draw`: only
    // entries first written strictly before that draw count (a later pass cannot feed an earlier one).
    int find_color(uint64_t base, uint32_t before_draw) const;
    const std::vector<RtEntry>& entries() const { return entries_; }
    std::string describe(uint32_t id) const;
private:
    std::vector<RtEntry> entries_;
};
