// Self-contained Vulkan native depth pre-pass module for UE3 static meshes (L1 Fase C).

#include "ue3_native_depth_pass.h"

#include <atomic>
#include <cstdio>
#include <limits>
#include <utility>

namespace {

struct NdBiasCfg {
    float constant;
    float slope;
};

std::atomic<bool> g_nd_bias_loaded{false};
std::atomic<float> g_nd_bias_const{4.0f};
std::atomic<float> g_nd_bias_slope{1.0f};

NdBiasCfg LoadNdBiasCfg() noexcept {
    if (g_nd_bias_loaded.load(std::memory_order_acquire)) {
        return {g_nd_bias_const.load(std::memory_order_relaxed),
                g_nd_bias_slope.load(std::memory_order_relaxed)};
    }
    static const char* kPaths[2] = {
        "sdmc:/switch/me1-nd-bias.cfg",
        "/switch/me1-nd-bias.cfg",
    };
    for (const char* path : kPaths) {
        if (FILE* f = std::fopen(path, "r")) {
            char buf[64]{};
            const std::size_t n = std::fread(buf, 1, sizeof(buf) - 1, f);
            std::fclose(f);
            if (n > 0) {
                float c = 0.0f;
                float s = 0.0f;
                const int got = std::sscanf(buf, "%f %f", &c, &s);
                if (got >= 1) {
                    g_nd_bias_const.store(c, std::memory_order_relaxed);
                    g_nd_bias_slope.store((got >= 2) ? s : 0.0f, std::memory_order_relaxed);
                    break;
                }
            }
        }
    }
    g_nd_bias_loaded.store(true, std::memory_order_release);
    return {g_nd_bias_const.load(std::memory_order_relaxed),
            g_nd_bias_slope.load(std::memory_order_relaxed)};
}

}  // namespace

extern "C" void ue3_native_depth_set_bias(float constant, float slope) {
    g_nd_bias_const.store(constant, std::memory_order_relaxed);
    g_nd_bias_slope.store(slope, std::memory_order_relaxed);
    g_nd_bias_loaded.store(true, std::memory_order_release);
}

namespace native_pass {

namespace {

// Precompiled SPIR-V 1.3 vertex shader (glslc -O --target-env=vulkan1.1):
//   #version 450
//   layout(location = 0) in vec3 in_pos;
//   layout(push_constant) uniform PushConstants {
//       mat4 view_proj;
//       mat4 local_to_world;
//   } pc;
//   void main() {
//       vec4 world_pos = pc.local_to_world * vec4(in_pos, 1.0);
//       gl_Position = pc.view_proj * world_pos;
//   }
alignas(4) constexpr std::uint32_t kUe3DepthVertSpv[] = {
    0x07230203u, 0x00010300u, 0x000d000bu, 0x0000002au,
    0x00000000u, 0x00020011u, 0x00000001u, 0x0006000bu,
    0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu,
    0x00000000u, 0x0003000eu, 0x00000000u, 0x00000001u,
    0x0007000fu, 0x00000000u, 0x00000004u, 0x6e69616du,
    0x00000000u, 0x00000015u, 0x00000022u, 0x00030047u,
    0x0000000bu, 0x00000002u, 0x00040048u, 0x0000000bu,
    0x00000000u, 0x00000005u, 0x00050048u, 0x0000000bu,
    0x00000000u, 0x00000007u, 0x00000010u, 0x00050048u,
    0x0000000bu, 0x00000000u, 0x00000023u, 0x00000000u,
    0x00040048u, 0x0000000bu, 0x00000001u, 0x00000005u,
    0x00050048u, 0x0000000bu, 0x00000001u, 0x00000007u,
    0x00000010u, 0x00050048u, 0x0000000bu, 0x00000001u,
    0x00000023u, 0x00000040u, 0x00040047u, 0x00000015u,
    0x0000001eu, 0x00000000u, 0x00030047u, 0x00000020u,
    0x00000002u, 0x00050048u, 0x00000020u, 0x00000000u,
    0x0000000bu, 0x00000000u, 0x00050048u, 0x00000020u,
    0x00000001u, 0x0000000bu, 0x00000001u, 0x00050048u,
    0x00000020u, 0x00000002u, 0x0000000bu, 0x00000003u,
    0x00050048u, 0x00000020u, 0x00000003u, 0x0000000bu,
    0x00000004u, 0x00020013u, 0x00000002u, 0x00030021u,
    0x00000003u, 0x00000002u, 0x00030016u, 0x00000006u,
    0x00000020u, 0x00040017u, 0x00000007u, 0x00000006u,
    0x00000004u, 0x00040018u, 0x0000000au, 0x00000007u,
    0x00000004u, 0x0004001eu, 0x0000000bu, 0x0000000au,
    0x0000000au, 0x00040020u, 0x0000000cu, 0x00000009u,
    0x0000000bu, 0x0004003bu, 0x0000000cu, 0x0000000du,
    0x00000009u, 0x00040015u, 0x0000000eu, 0x00000020u,
    0x00000001u, 0x0004002bu, 0x0000000eu, 0x0000000fu,
    0x00000001u, 0x00040020u, 0x00000010u, 0x00000009u,
    0x0000000au, 0x00040017u, 0x00000013u, 0x00000006u,
    0x00000003u, 0x00040020u, 0x00000014u, 0x00000001u,
    0x00000013u, 0x0004003bu, 0x00000014u, 0x00000015u,
    0x00000001u, 0x0004002bu, 0x00000006u, 0x00000017u,
    0x3f800000u, 0x00040015u, 0x0000001du, 0x00000020u,
    0x00000000u, 0x0004002bu, 0x0000001du, 0x0000001eu,
    0x00000001u, 0x0004001cu, 0x0000001fu, 0x00000006u,
    0x0000001eu, 0x0006001eu, 0x00000020u, 0x00000007u,
    0x00000006u, 0x0000001fu, 0x0000001fu, 0x00040020u,
    0x00000021u, 0x00000003u, 0x00000020u, 0x0004003bu,
    0x00000021u, 0x00000022u, 0x00000003u, 0x0004002bu,
    0x0000000eu, 0x00000023u, 0x00000000u, 0x00040020u,
    0x00000028u, 0x00000003u, 0x00000007u, 0x00050036u,
    0x00000002u, 0x00000004u, 0x00000000u, 0x00000003u,
    0x000200f8u, 0x00000005u, 0x00050041u, 0x00000010u,
    0x00000011u, 0x0000000du, 0x0000000fu, 0x0004003du,
    0x0000000au, 0x00000012u, 0x00000011u, 0x0004003du,
    0x00000013u, 0x00000016u, 0x00000015u, 0x00050051u,
    0x00000006u, 0x00000018u, 0x00000016u, 0x00000000u,
    0x00050051u, 0x00000006u, 0x00000019u, 0x00000016u,
    0x00000001u, 0x00050051u, 0x00000006u, 0x0000001au,
    0x00000016u, 0x00000002u, 0x00070050u, 0x00000007u,
    0x0000001bu, 0x00000018u, 0x00000019u, 0x0000001au,
    0x00000017u, 0x00050091u, 0x00000007u, 0x0000001cu,
    0x00000012u, 0x0000001bu, 0x00050041u, 0x00000010u,
    0x00000024u, 0x0000000du, 0x00000023u, 0x0004003du,
    0x0000000au, 0x00000025u, 0x00000024u, 0x00050091u,
    0x00000007u, 0x00000027u, 0x00000025u, 0x0000001cu,
    0x00050041u, 0x00000028u, 0x00000029u, 0x00000022u,
    0x00000023u, 0x0003003eu, 0x00000029u, 0x00000027u,
    0x000100fdu, 0x00010038u,
};

inline bool HasStencilAspect(VkFormat fmt) noexcept {
    switch (fmt) {
        case VK_FORMAT_D16_UNORM_S8_UINT:
        case VK_FORMAT_D24_UNORM_S8_UINT:
        case VK_FORMAT_D32_SFLOAT_S8_UINT:
        case VK_FORMAT_S8_UINT:
            return true;
        default:
            return false;
    }
}

inline bool IsResolvedSizeValid(const Ue3ResolvedBuffer& buf, std::uint32_t min_bytes) noexcept {
    if (buf.buffer == VK_NULL_HANDLE) {
        return false;
    }
    if (buf.size == 0 || buf.size == VK_WHOLE_SIZE) {
        return true;
    }
    return buf.size >= static_cast<VkDeviceSize>(min_bytes);
}

}  // namespace

Ue3DepthVkDispatch Ue3NativeDepthPass::DefaultDispatch() noexcept {
    Ue3DepthVkDispatch d{};
#if !defined(UE3_NATIVE_DEPTH_NO_DEFAULT_VK_DISPATCH) && !defined(VK_NO_PROTOTYPES)
    d.create_shader_module = &vkCreateShaderModule;
    d.destroy_shader_module = &vkDestroyShaderModule;
    d.create_pipeline_layout = &vkCreatePipelineLayout;
    d.destroy_pipeline_layout = &vkDestroyPipelineLayout;
    d.create_graphics_pipelines = &vkCreateGraphicsPipelines;
    d.destroy_pipeline = &vkDestroyPipeline;
    d.cmd_bind_pipeline = &vkCmdBindPipeline;
    d.cmd_set_viewport = &vkCmdSetViewport;
    d.cmd_set_scissor = &vkCmdSetScissor;
    d.cmd_bind_index_buffer = &vkCmdBindIndexBuffer;
    d.cmd_bind_vertex_buffers = &vkCmdBindVertexBuffers;
    d.cmd_push_constants = &vkCmdPushConstants;
    d.cmd_draw_indexed = &vkCmdDrawIndexed;
    d.cmd_set_depth_bias = &vkCmdSetDepthBias;
#endif
    return d;
}

Ue3DepthVkDispatch Ue3NativeDepthPass::LoadDispatch(VkDevice device,
                                                    PFN_vkGetDeviceProcAddr get_proc) noexcept {
    Ue3DepthVkDispatch d{};
    if (device == VK_NULL_HANDLE || get_proc == nullptr) {
        return d;
    }
    d.create_shader_module =
        reinterpret_cast<PFN_vkCreateShaderModule>(get_proc(device, "vkCreateShaderModule"));
    d.destroy_shader_module =
        reinterpret_cast<PFN_vkDestroyShaderModule>(get_proc(device, "vkDestroyShaderModule"));
    d.create_pipeline_layout =
        reinterpret_cast<PFN_vkCreatePipelineLayout>(get_proc(device, "vkCreatePipelineLayout"));
    d.destroy_pipeline_layout =
        reinterpret_cast<PFN_vkDestroyPipelineLayout>(get_proc(device, "vkDestroyPipelineLayout"));
    d.create_graphics_pipelines = reinterpret_cast<PFN_vkCreateGraphicsPipelines>(
        get_proc(device, "vkCreateGraphicsPipelines"));
    d.destroy_pipeline =
        reinterpret_cast<PFN_vkDestroyPipeline>(get_proc(device, "vkDestroyPipeline"));
    d.cmd_bind_pipeline =
        reinterpret_cast<PFN_vkCmdBindPipeline>(get_proc(device, "vkCmdBindPipeline"));
    d.cmd_set_viewport =
        reinterpret_cast<PFN_vkCmdSetViewport>(get_proc(device, "vkCmdSetViewport"));
    d.cmd_set_scissor =
        reinterpret_cast<PFN_vkCmdSetScissor>(get_proc(device, "vkCmdSetScissor"));
    d.cmd_bind_index_buffer =
        reinterpret_cast<PFN_vkCmdBindIndexBuffer>(get_proc(device, "vkCmdBindIndexBuffer"));
    d.cmd_bind_vertex_buffers =
        reinterpret_cast<PFN_vkCmdBindVertexBuffers>(get_proc(device, "vkCmdBindVertexBuffers"));
    d.cmd_push_constants =
        reinterpret_cast<PFN_vkCmdPushConstants>(get_proc(device, "vkCmdPushConstants"));
    d.cmd_draw_indexed =
        reinterpret_cast<PFN_vkCmdDrawIndexed>(get_proc(device, "vkCmdDrawIndexed"));
    d.cmd_set_depth_bias =
        reinterpret_cast<PFN_vkCmdSetDepthBias>(get_proc(device, "vkCmdSetDepthBias"));
    return d;
}

const std::uint32_t* Ue3NativeDepthPass::VertexShaderSpirv() noexcept {
    return kUe3DepthVertSpv;
}

std::size_t Ue3NativeDepthPass::VertexShaderSpirvWordCount() noexcept {
    return sizeof(kUe3DepthVertSpv) / sizeof(kUe3DepthVertSpv[0]);
}

Ue3NativeDepthPass::Ue3NativeDepthPass() noexcept : dispatch_(DefaultDispatch()) {}

Ue3NativeDepthPass::Ue3NativeDepthPass(const Ue3DepthVkDispatch& dispatch) noexcept
    : dispatch_(dispatch) {}

Ue3NativeDepthPass::~Ue3NativeDepthPass() noexcept {
    Destroy();
}

Ue3NativeDepthPass::Ue3NativeDepthPass(Ue3NativeDepthPass&& other) noexcept
    : dispatch_(other.dispatch_),
      device_(std::exchange(other.device_, static_cast<VkDevice>(VK_NULL_HANDLE))),
      pipeline_layout_(
          std::exchange(other.pipeline_layout_, static_cast<VkPipelineLayout>(VK_NULL_HANDLE))),
      pipeline_(std::exchange(other.pipeline_, static_cast<VkPipeline>(VK_NULL_HANDLE))),
      depth_format_(std::exchange(other.depth_format_, VK_FORMAT_UNDEFINED)),
      samples_(std::exchange(other.samples_, VK_SAMPLE_COUNT_1_BIT)),
      depth_compare_op_(std::exchange(other.depth_compare_op_, VK_COMPARE_OP_GREATER_OR_EQUAL)),
      cull_mode_(std::exchange(other.cull_mode_, VK_CULL_MODE_NONE)),
      render_pass_(std::exchange(other.render_pass_, static_cast<VkRenderPass>(VK_NULL_HANDLE))) {}

Ue3NativeDepthPass& Ue3NativeDepthPass::operator=(Ue3NativeDepthPass&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    Destroy();
    dispatch_ = other.dispatch_;
    device_ = std::exchange(other.device_, static_cast<VkDevice>(VK_NULL_HANDLE));
    pipeline_layout_ =
        std::exchange(other.pipeline_layout_, static_cast<VkPipelineLayout>(VK_NULL_HANDLE));
    pipeline_ = std::exchange(other.pipeline_, static_cast<VkPipeline>(VK_NULL_HANDLE));
    depth_format_ = std::exchange(other.depth_format_, VK_FORMAT_UNDEFINED);
    samples_ = std::exchange(other.samples_, VK_SAMPLE_COUNT_1_BIT);
    depth_compare_op_ = std::exchange(other.depth_compare_op_, VK_COMPARE_OP_GREATER_OR_EQUAL);
    cull_mode_ = std::exchange(other.cull_mode_, VK_CULL_MODE_NONE);
    render_pass_ = std::exchange(other.render_pass_, static_cast<VkRenderPass>(VK_NULL_HANDLE));
    return *this;
}

void Ue3NativeDepthPass::Destroy() noexcept {
    if (device_ != VK_NULL_HANDLE) {
        if (pipeline_ != VK_NULL_HANDLE && dispatch_.destroy_pipeline != nullptr) {
            dispatch_.destroy_pipeline(device_, pipeline_, nullptr);
        }
        if (pipeline_layout_ != VK_NULL_HANDLE && dispatch_.destroy_pipeline_layout != nullptr) {
            dispatch_.destroy_pipeline_layout(device_, pipeline_layout_, nullptr);
        }
    }
    device_ = VK_NULL_HANDLE;
    pipeline_layout_ = VK_NULL_HANDLE;
    pipeline_ = VK_NULL_HANDLE;
    depth_format_ = VK_FORMAT_UNDEFINED;
    samples_ = VK_SAMPLE_COUNT_1_BIT;
    depth_compare_op_ = VK_COMPARE_OP_GREATER_OR_EQUAL;
    cull_mode_ = VK_CULL_MODE_NONE;
    render_pass_ = VK_NULL_HANDLE;
}

bool Ue3NativeDepthPass::EnsurePipeline(VkDevice device,
                                        VkFormat depth_format,
                                        VkSampleCountFlagBits samples,
                                        VkCompareOp depth_compare_op,
                                        VkCullModeFlags cull_mode,
                                        VkRenderPass render_pass) noexcept {
    if (device == VK_NULL_HANDLE || depth_format == VK_FORMAT_UNDEFINED ||
        !dispatch_.IsComplete()) {
        return false;
    }

    if (pipeline_ != VK_NULL_HANDLE && pipeline_layout_ != VK_NULL_HANDLE &&
        device_ == device && depth_format_ == depth_format && samples_ == samples &&
        depth_compare_op_ == depth_compare_op && cull_mode_ == cull_mode &&
        render_pass_ == render_pass) {
        return true;
    }

    Destroy();

    VkShaderModuleCreateInfo sm_ci{};
    sm_ci.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO;
    sm_ci.codeSize = sizeof(kUe3DepthVertSpv);
    sm_ci.pCode = kUe3DepthVertSpv;

    VkShaderModule vert_module = VK_NULL_HANDLE;
    if (dispatch_.create_shader_module(device, &sm_ci, nullptr, &vert_module) != VK_SUCCESS ||
        vert_module == VK_NULL_HANDLE) {
        return false;
    }

    VkPushConstantRange pc_range{};
    pc_range.stageFlags = VK_SHADER_STAGE_VERTEX_BIT;
    pc_range.offset = 0u;
    pc_range.size = kUe3DepthPushTotalSize;

    VkPipelineLayoutCreateInfo pl_ci{};
    pl_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
    pl_ci.setLayoutCount = 0u;
    pl_ci.pSetLayouts = nullptr;
    pl_ci.pushConstantRangeCount = 1u;
    pl_ci.pPushConstantRanges = &pc_range;

    VkPipelineLayout layout = VK_NULL_HANDLE;
    if (dispatch_.create_pipeline_layout(device, &pl_ci, nullptr, &layout) != VK_SUCCESS ||
        layout == VK_NULL_HANDLE) {
        dispatch_.destroy_shader_module(device, vert_module, nullptr);
        return false;
    }

    VkPipelineShaderStageCreateInfo stage_ci{};
    stage_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO;
    stage_ci.stage = VK_SHADER_STAGE_VERTEX_BIT;
    stage_ci.module = vert_module;
    stage_ci.pName = "main";

    VkVertexInputBindingDescription binding_desc{};
    binding_desc.binding = 0u;
    binding_desc.stride = kUe3DepthVertexStride;
    binding_desc.inputRate = VK_VERTEX_INPUT_RATE_VERTEX;

    VkVertexInputAttributeDescription attr_desc{};
    attr_desc.location = 0u;
    attr_desc.binding = 0u;
    attr_desc.format = VK_FORMAT_R32G32B32_SFLOAT;
    attr_desc.offset = 0u;

    VkPipelineVertexInputStateCreateInfo vi_ci{};
    vi_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO;
    vi_ci.vertexBindingDescriptionCount = 1u;
    vi_ci.pVertexBindingDescriptions = &binding_desc;
    vi_ci.vertexAttributeDescriptionCount = 1u;
    vi_ci.pVertexAttributeDescriptions = &attr_desc;

    VkPipelineInputAssemblyStateCreateInfo ia_ci{};
    ia_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO;
    ia_ci.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
    ia_ci.primitiveRestartEnable = VK_FALSE;

    VkPipelineViewportStateCreateInfo vp_ci{};
    vp_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO;
    vp_ci.viewportCount = 1u;
    vp_ci.scissorCount = 1u;

    VkPipelineRasterizationStateCreateInfo rs_ci{};
    rs_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO;
    rs_ci.depthClampEnable = VK_FALSE;
    rs_ci.rasterizerDiscardEnable = VK_FALSE;
    rs_ci.polygonMode = VK_POLYGON_MODE_FILL;
    rs_ci.cullMode = cull_mode;
    rs_ci.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
    const NdBiasCfg bias_cfg = LoadNdBiasCfg();
    const bool reverse_z = (depth_compare_op == VK_COMPARE_OP_GREATER_OR_EQUAL);
    const float bias_sign = reverse_z ? -1.0f : 1.0f;
    const bool use_dyn_bias = (dispatch_.cmd_set_depth_bias != nullptr);
    rs_ci.depthBiasEnable = (use_dyn_bias || bias_cfg.constant != 0.0f || bias_cfg.slope != 0.0f)
                                ? VK_TRUE
                                : VK_FALSE;
    rs_ci.depthBiasConstantFactor = bias_sign * bias_cfg.constant;
    rs_ci.depthBiasClamp = 0.0f;
    rs_ci.depthBiasSlopeFactor = bias_sign * bias_cfg.slope;
    rs_ci.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms_ci{};
    ms_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO;
    ms_ci.rasterizationSamples = samples;
    ms_ci.sampleShadingEnable = VK_FALSE;

    VkPipelineDepthStencilStateCreateInfo ds_ci{};
    ds_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO;
    ds_ci.depthTestEnable = VK_TRUE;
    ds_ci.depthWriteEnable = VK_TRUE;
    ds_ci.depthCompareOp = depth_compare_op;
    ds_ci.depthBoundsTestEnable = VK_FALSE;
    ds_ci.stencilTestEnable = VK_FALSE;

    VkPipelineColorBlendStateCreateInfo cb_ci{};
    cb_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO;
    cb_ci.logicOpEnable = VK_FALSE;
    cb_ci.attachmentCount = 0u;
    cb_ci.pAttachments = nullptr;

    constexpr VkDynamicState kDynStates[3] = {
        VK_DYNAMIC_STATE_VIEWPORT,
        VK_DYNAMIC_STATE_SCISSOR,
        VK_DYNAMIC_STATE_DEPTH_BIAS,
    };
    VkPipelineDynamicStateCreateInfo dyn_ci{};
    dyn_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO;
    dyn_ci.dynamicStateCount = use_dyn_bias ? 3u : 2u;
    dyn_ci.pDynamicStates = kDynStates;

    VkPipelineRenderingCreateInfo rendering_ci{};
    rendering_ci.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO;
    rendering_ci.colorAttachmentCount = 0u;
    rendering_ci.pColorAttachmentFormats = nullptr;
    rendering_ci.depthAttachmentFormat = depth_format;
    rendering_ci.stencilAttachmentFormat =
        HasStencilAspect(depth_format) ? depth_format : VK_FORMAT_UNDEFINED;

    VkGraphicsPipelineCreateInfo gp_ci{};
    gp_ci.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO;
    gp_ci.pNext = (render_pass == VK_NULL_HANDLE) ? &rendering_ci : nullptr;
    gp_ci.stageCount = 1u;
    gp_ci.pStages = &stage_ci;
    gp_ci.pVertexInputState = &vi_ci;
    gp_ci.pInputAssemblyState = &ia_ci;
    gp_ci.pViewportState = &vp_ci;
    gp_ci.pRasterizationState = &rs_ci;
    gp_ci.pMultisampleState = &ms_ci;
    gp_ci.pDepthStencilState = &ds_ci;
    gp_ci.pColorBlendState = &cb_ci;
    gp_ci.pDynamicState = &dyn_ci;
    gp_ci.layout = layout;
    gp_ci.renderPass = render_pass;
    gp_ci.subpass = 0u;

    VkPipeline pipe = VK_NULL_HANDLE;
    const VkResult res = dispatch_.create_graphics_pipelines(
        device, VK_NULL_HANDLE, 1u, &gp_ci, nullptr, &pipe);

    dispatch_.destroy_shader_module(device, vert_module, nullptr);

    if (res != VK_SUCCESS || pipe == VK_NULL_HANDLE) {
        dispatch_.destroy_pipeline_layout(device, layout, nullptr);
        return false;
    }

    device_ = device;
    pipeline_layout_ = layout;
    pipeline_ = pipe;
    depth_format_ = depth_format;
    samples_ = samples;
    depth_compare_op_ = depth_compare_op;
    cull_mode_ = cull_mode;
    render_pass_ = render_pass;
    return true;
}

Ue3DepthBatchStats Ue3NativeDepthPass::RecordBatch(
    VkCommandBuffer cmdbuf,
    const Ue3StaticDepthDraw* draws,
    std::uint32_t count,
    const float view_proj[16],
    const VkViewport& vp,
    const VkRect2D& scissor,
    ResolveBufferFn resolve_buf,
    const float pre_view_translation[3]) const noexcept {
    Ue3DepthBatchStats stats{};
    if (count == 0u) {
        return stats;
    }
    if (!IsReady() || !dispatch_.IsComplete() || cmdbuf == VK_NULL_HANDLE || draws == nullptr ||
        view_proj == nullptr || !resolve_buf) {
        stats.draws_skipped = count;
        return stats;
    }

    dispatch_.cmd_bind_pipeline(cmdbuf, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
    dispatch_.cmd_set_viewport(cmdbuf, 0u, 1u, &vp);
    dispatch_.cmd_set_scissor(cmdbuf, 0u, 1u, &scissor);
    if (dispatch_.cmd_set_depth_bias != nullptr) {
        const NdBiasCfg bias_cfg = LoadNdBiasCfg();
        const float bias_sign =
            (depth_compare_op_ == VK_COMPARE_OP_GREATER_OR_EQUAL) ? -1.0f : 1.0f;
        dispatch_.cmd_set_depth_bias(cmdbuf, bias_sign * bias_cfg.constant, 0.0f,
                                     bias_sign * bias_cfg.slope);
    }
    dispatch_.cmd_push_constants(cmdbuf, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT,
                                 kUe3DepthPushViewProjOffset, kUe3DepthPushViewProjSize, view_proj);

    const float pvt0 = pre_view_translation ? pre_view_translation[0] : 0.0f;
    const float pvt1 = pre_view_translation ? pre_view_translation[1] : 0.0f;
    const float pvt2 = pre_view_translation ? pre_view_translation[2] : 0.0f;
    const bool apply_pvt = (pvt0 != 0.0f || pvt1 != 0.0f || pvt2 != 0.0f);

    bool has_ib = false;
    std::uint64_t last_ib_guest = 0;
    VkDeviceSize last_ib_resolved_size = 0;
    VkBuffer last_ib_buf = VK_NULL_HANDLE;
    VkDeviceSize last_ib_offset = 0;

    bool has_vb = false;
    std::uint64_t last_vb_guest = 0;
    VkDeviceSize last_vb_resolved_size = 0;
    VkBuffer last_vb_buf = VK_NULL_HANDLE;
    VkDeviceSize last_vb_offset = 0;

    for (std::uint32_t i = 0; i < count; ++i) {
        const Ue3StaticDepthDraw& d = draws[i];
        if (d.num_prims == 0u || d.vb0_stride != kUe3DepthVertexStride ||
            d.ib_guest_addr == 0u || d.vb0_guest_addr == 0u) {
            ++stats.draws_skipped;
            continue;
        }
        if (d.num_prims > std::numeric_limits<std::uint32_t>::max() / 3u) {
            ++stats.draws_skipped;
            continue;
        }
        const std::uint32_t index_count = d.num_prims * 3u;
        const std::uint64_t ib_bytes_64 =
            (static_cast<std::uint64_t>(d.first_index) + static_cast<std::uint64_t>(index_count)) *
            sizeof(std::uint16_t);
        if (ib_bytes_64 > std::numeric_limits<std::uint32_t>::max()) {
            ++stats.draws_skipped;
            continue;
        }
        const std::uint32_t ib_min_bytes = static_cast<std::uint32_t>(ib_bytes_64);

        std::uint32_t vb_min_bytes = d.vb0_size;
        if (vb_min_bytes == 0u) {
            const std::uint64_t vb_bytes_64 =
                (static_cast<std::uint64_t>(d.max_vtx) + 1ULL) * kUe3DepthVertexStride;
            if (vb_bytes_64 > std::numeric_limits<std::uint32_t>::max()) {
                ++stats.draws_skipped;
                continue;
            }
            vb_min_bytes = static_cast<std::uint32_t>(vb_bytes_64);
        }

        Ue3ResolvedBuffer ib{};
        const bool reuse_ib = has_ib && d.ib_guest_addr == last_ib_guest &&
                              static_cast<VkDeviceSize>(ib_min_bytes) <= last_ib_resolved_size;
        if (reuse_ib) {
            ib.buffer = last_ib_buf;
            ib.offset = last_ib_offset;
            ib.size = last_ib_resolved_size;
        } else {
            if (!resolve_buf(d.ib_guest_addr, ib_min_bytes, ib) ||
                !IsResolvedSizeValid(ib, ib_min_bytes)) {
                ++stats.draws_skipped;
                continue;
            }
        }

        Ue3ResolvedBuffer vb{};
        const bool reuse_vb = has_vb && d.vb0_guest_addr == last_vb_guest &&
                              static_cast<VkDeviceSize>(vb_min_bytes) <= last_vb_resolved_size;
        if (reuse_vb) {
            vb.buffer = last_vb_buf;
            vb.offset = last_vb_offset;
            vb.size = last_vb_resolved_size;
        } else {
            if (!resolve_buf(d.vb0_guest_addr, vb_min_bytes, vb) ||
                !IsResolvedSizeValid(vb, vb_min_bytes)) {
                ++stats.draws_skipped;
                continue;
            }
        }

        if (!has_ib || ib.buffer != last_ib_buf || ib.offset != last_ib_offset) {
            dispatch_.cmd_bind_index_buffer(cmdbuf, ib.buffer, ib.offset, VK_INDEX_TYPE_UINT16);
            last_ib_buf = ib.buffer;
            last_ib_offset = ib.offset;
            has_ib = true;
            ++stats.ib_binds;
        }
        if (!reuse_ib) {
            last_ib_guest = d.ib_guest_addr;
            last_ib_resolved_size = (ib.size == 0u) ? VK_WHOLE_SIZE : ib.size;
        }

        if (!has_vb || vb.buffer != last_vb_buf || vb.offset != last_vb_offset) {
            const VkDeviceSize vb_off = vb.offset;
            dispatch_.cmd_bind_vertex_buffers(cmdbuf, 0u, 1u, &vb.buffer, &vb_off);
            last_vb_buf = vb.buffer;
            last_vb_offset = vb.offset;
            has_vb = true;
            ++stats.vb_binds;
        }
        if (!reuse_vb) {
            last_vb_guest = d.vb0_guest_addr;
            last_vb_resolved_size = (vb.size == 0u) ? VK_WHOLE_SIZE : vb.size;
        }

        if (apply_pvt) {
            float ltw[16];
            for (int m = 0; m < 16; ++m) {
                ltw[m] = d.local_to_world[m];
            }
            ltw[12] += pvt0;
            ltw[13] += pvt1;
            ltw[14] += pvt2;
            dispatch_.cmd_push_constants(cmdbuf, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT,
                                         kUe3DepthPushLocalToWorldOffset,
                                         kUe3DepthPushLocalToWorldSize, ltw);
        } else {
            dispatch_.cmd_push_constants(cmdbuf, pipeline_layout_, VK_SHADER_STAGE_VERTEX_BIT,
                                         kUe3DepthPushLocalToWorldOffset,
                                         kUe3DepthPushLocalToWorldSize, d.local_to_world);
        }
        dispatch_.cmd_draw_indexed(cmdbuf, index_count, 1u, d.first_index, 0, 0u);
        ++stats.draws_issued;
    }

    return stats;
}

}  // namespace native_pass
