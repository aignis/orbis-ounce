// Render-target state decode + registry; see shadps4_rt.h. The register layout comes from shadPS4's AmdGpu::Regs.
#include "shadps4_rt.h"

#include <algorithm>
#include <cstring>
#include <sstream>
#include "video_core/amdgpu/regs.h"

void shadps4_rt_decode(const uint32_t* raw, RtDraw* out) {
    using namespace AmdGpu;
    *out = {};
    static_assert(sizeof(Regs) >= Regs::NumRegs * 4, "Regs layout");
    const Regs& r = *reinterpret_cast<const Regs*>(raw);   // Regs is a union over reg_array
    for (uint32_t i = 0; i < NUM_COLOR_BUFFERS; ++i) {
        const ColorBuffer& cb = r.color_buffers[i];
        RtColor& c = out->color[i];
        c.slot = i;
        c.write_mask = r.color_target_mask.GetMask(i);
        if (!static_cast<bool>(cb)) continue;
        c.valid = true;
        c.base = cb.Address();
        c.pitch = cb.Pitch();
        c.height = cb.Height();
        c.data_format = static_cast<uint32_t>(cb.GetDataFmt());
        c.number_format = static_cast<uint32_t>(cb.GetNumberFmt());
        c.tile_mode = static_cast<uint32_t>(cb.GetTileMode());
        c.samples = cb.NumSamples();
        c.comp_swap = static_cast<uint32_t>(cb.info.comp_swap);
        c.fast_clear = cb.info.fast_clear;
        c.clear_word0 = cb.clear_word0;
        c.clear_word1 = cb.clear_word1;
        const BlendControl& b = r.blend_control[i];
        RtBlend& ob = out->blend[i];
        ob.enable = b.enable;
        ob.separate_alpha = b.separate_alpha_blend;
        ob.color_src = static_cast<uint32_t>(b.color_src_factor);
        ob.color_dst = static_cast<uint32_t>(b.color_dst_factor);
        ob.color_fn = static_cast<uint32_t>(b.color_func);
        ob.alpha_src = static_cast<uint32_t>(b.alpha_src_factor);
        ob.alpha_dst = static_cast<uint32_t>(b.alpha_dst_factor);
        ob.alpha_fn = static_cast<uint32_t>(b.alpha_func);
    }
    const DepthBuffer& d = r.depth_buffer;
    RtDepth& od = out->depth;
    od.valid = d.DepthValid() || d.DepthWriteValid();
    od.stencil_valid = d.StencilValid() || d.StencilWriteValid();
    od.z_base = d.DepthWriteValid() ? d.DepthWriteAddress() : d.DepthAddress();
    od.stencil_base = d.StencilWriteValid() ? d.StencilWriteAddress() : d.StencilAddress();
    od.pitch = d.Pitch();
    od.height = d.Height();
    od.z_format = static_cast<uint32_t>(d.z_info.format);
    od.tile_mode = static_cast<uint32_t>(d.z_info.tile_mode_index);
    od.samples = d.NumSamples();
    od.z_read_only = r.depth_view.z_read_only;
    od.stencil_read_only = r.depth_view.stencil_read_only;
    od.clear_depth = r.depth_render_control.depth_clear_enable;
    od.clear_stencil = r.depth_render_control.stencil_clear_enable;
    od.clear_z = r.depth_clear;
    od.clear_stencil_value = r.stencil_clear;
    out->depth_test = r.depth_control.depth_enable;
    out->depth_write = r.depth_control.depth_write_enable;
    out->stencil_test = r.depth_control.stencil_enable;
    out->depth_func = static_cast<uint32_t>(r.depth_control.depth_func);
    const ViewportBounds& vp = r.viewports[0];
    out->has_viewport = vp.xscale != 0.0f || vp.yscale != 0.0f;
    out->vp_xscale = vp.xscale; out->vp_xoffset = vp.xoffset;
    out->vp_yscale = vp.yscale; out->vp_yoffset = vp.yoffset;
    out->vp_zscale = vp.zscale; out->vp_zoffset = vp.zoffset;
    // scissor = generic ∩ window ∩ viewport-scissor 0 (PA_SC_*); window offsets applied to the window scissor
    int32_t x0 = 0, y0 = 0, x1 = 32768, y1 = 32768;
    const auto clip = [&](int32_t ax, int32_t ay, int32_t bx, int32_t by) {
        if (bx <= ax || by <= ay) return;   // zero-area scissor = register never written
        x0 = std::max(x0, ax); y0 = std::max(y0, ay); x1 = std::min(x1, bx); y1 = std::min(y1, by);
    };
    clip(r.generic_scissor.top_left_x, r.generic_scissor.top_left_y,
         r.generic_scissor.bottom_right_x, r.generic_scissor.bottom_right_y);
    clip(r.window_scissor.top_left_x, r.window_scissor.top_left_y,
         r.window_scissor.bottom_right_x, r.window_scissor.bottom_right_y);
    const ViewportScissor& vs = r.viewport_scissors[0];
    clip(vs.top_left_x, vs.top_left_y, vs.bottom_right_x, vs.bottom_right_y);
    out->scissor_x0 = x0; out->scissor_y0 = y0; out->scissor_x1 = std::max(x0, x1); out->scissor_y1 = std::max(y0, y1);
    for (int i = 0; i < 4; ++i) out->blend_constants[i] = r.blend_constants[i];
    out->primitive_type = static_cast<uint32_t>(r.primitive_type);
    out->clip_disable = r.IsClipDisabled();
    out->color_control_mode = static_cast<uint32_t>(r.color_control.mode);
    out->rop3 = static_cast<uint32_t>(r.color_control.rop3);
}

uint32_t RtRegistry::touch_color(const RtColor& c, uint32_t draw) {
    for (RtEntry& e : entries_) {
        if (e.kind == 0 && e.base == c.base && e.data_format == c.data_format &&
            e.number_format == c.number_format && e.width == c.pitch && e.height == c.height) {
            e.last_draw = draw; ++e.writes;
            return e.id;
        }
    }
    RtEntry e;
    e.kind = 0; e.base = c.base; e.data_format = c.data_format; e.number_format = c.number_format;
    e.width = c.pitch; e.height = c.height; e.first_draw = e.last_draw = draw; e.writes = 1;
    e.id = static_cast<uint32_t>(entries_.size());
    entries_.push_back(e);
    return e.id;
}

uint32_t RtRegistry::touch_depth(const RtDraw& d, uint32_t draw) {
    for (RtEntry& e : entries_) {
        if (e.kind == 1 && e.base == d.depth.z_base && e.width == d.depth.pitch && e.height == d.depth.height) {
            e.last_draw = draw; ++e.writes;
            return e.id;
        }
    }
    RtEntry e;
    e.kind = 1; e.base = d.depth.z_base; e.data_format = d.depth.z_format; e.width = d.depth.pitch;
    e.height = d.depth.height; e.first_draw = e.last_draw = draw; e.writes = 1;
    e.id = static_cast<uint32_t>(entries_.size());
    entries_.push_back(e);
    return e.id;
}

int RtRegistry::find_color(uint64_t base, uint32_t before_draw) const {
    int best = -1;
    for (const RtEntry& e : entries_)
        if (e.kind == 0 && e.base == base && e.first_draw < before_draw) best = static_cast<int>(e.id);
    return best;
}

std::string RtRegistry::describe(uint32_t id) const {
    const RtEntry& e = entries_.at(id);
    std::ostringstream s;
    s << (e.kind ? "depth" : "color") << "#" << e.id << " base=0x" << std::hex << e.base << std::dec
      << " " << e.width << "x" << e.height << " dfmt=" << e.data_format << " nfmt=" << e.number_format
      << " draws=" << e.first_draw << ".." << e.last_draw << " writes=" << e.writes;
    return s.str();
}
