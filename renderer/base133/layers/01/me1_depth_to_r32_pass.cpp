#include "me1_depth_to_r32_pass.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>

#include "common/div_ceil.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_common.h"
#include "video_core/renderer_vulkan/vk_platform.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/texture_cache/image.h"

extern "C" __attribute__((weak)) void lift_session_log_line(const char* line);

namespace Me1Host {

namespace {

// Precompiled SPIR-V 1.3 compute shader (glslc -O --target-env=vulkan1.1):
//   #version 450
//   layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;
//   layout(set = 0, binding = 0) uniform sampler2DArray src_depth;
//   layout(set = 0, binding = 1, r32f) uniform writeonly image2DArray dst_color;
//   layout(push_constant) uniform PushConstants { uint width; uint height; } pc;
//   void main() {
//       uint x = gl_GlobalInvocationID.x;
//       uint y = gl_GlobalInvocationID.y;
//       if (x >= pc.width || y >= pc.height) return;
//       int layer = int(gl_GlobalInvocationID.z);
//       float d = texelFetch(src_depth, ivec3(int(x), int(y), layer), 0).r;
//       imageStore(dst_color, ivec3(int(x), int(y), layer), vec4(d, 0.0, 0.0, 0.0));
//   }
alignas(4) constexpr std::uint32_t kDepthToR32CompSpv[] = {
    0x07230203u, 0x00010300u, 0x000d000bu, 0x00000055u,
    0x00000000u, 0x00020011u, 0x00000001u, 0x0006000bu,
    0x00000001u, 0x4c534c47u, 0x6474732eu, 0x3035342eu,
    0x00000000u, 0x0003000eu, 0x00000000u, 0x00000001u,
    0x0006000fu, 0x00000005u, 0x00000004u, 0x6e69616du,
    0x00000000u, 0x0000000bu, 0x00060010u, 0x00000004u,
    0x00000011u, 0x00000008u, 0x00000008u, 0x00000001u,
    0x00040047u, 0x0000000bu, 0x0000000bu, 0x0000001cu,
    0x00030047u, 0x00000016u, 0x00000002u, 0x00050048u,
    0x00000016u, 0x00000000u, 0x00000023u, 0x00000000u,
    0x00050048u, 0x00000016u, 0x00000001u, 0x00000023u,
    0x00000004u, 0x00040047u, 0x00000037u, 0x00000021u,
    0x00000000u, 0x00040047u, 0x00000037u, 0x00000022u,
    0x00000000u, 0x00030047u, 0x00000046u, 0x00000019u,
    0x00040047u, 0x00000046u, 0x00000021u, 0x00000001u,
    0x00040047u, 0x00000046u, 0x00000022u, 0x00000000u,
    0x00040047u, 0x00000052u, 0x0000000bu, 0x00000019u,
    0x00020013u, 0x00000002u, 0x00030021u, 0x00000003u,
    0x00000002u, 0x00040015u, 0x00000006u, 0x00000020u,
    0x00000000u, 0x00040017u, 0x00000009u, 0x00000006u,
    0x00000003u, 0x00040020u, 0x0000000au, 0x00000001u,
    0x00000009u, 0x0004003bu, 0x0000000au, 0x0000000bu,
    0x00000001u, 0x0004002bu, 0x00000006u, 0x0000000cu,
    0x00000000u, 0x00040020u, 0x0000000du, 0x00000001u,
    0x00000006u, 0x0004002bu, 0x00000006u, 0x00000011u,
    0x00000001u, 0x00020014u, 0x00000014u, 0x0004001eu,
    0x00000016u, 0x00000006u, 0x00000006u, 0x00040020u,
    0x00000017u, 0x00000009u, 0x00000016u, 0x0004003bu,
    0x00000017u, 0x00000018u, 0x00000009u, 0x00040015u,
    0x00000019u, 0x00000020u, 0x00000001u, 0x0004002bu,
    0x00000019u, 0x0000001au, 0x00000000u, 0x00040020u,
    0x0000001bu, 0x00000009u, 0x00000006u, 0x0004002bu,
    0x00000019u, 0x00000023u, 0x00000001u, 0x0004002bu,
    0x00000006u, 0x0000002du, 0x00000002u, 0x00030016u,
    0x00000031u, 0x00000020u, 0x00090019u, 0x00000034u,
    0x00000031u, 0x00000001u, 0x00000000u, 0x00000001u,
    0x00000000u, 0x00000001u, 0x00000000u, 0x0003001bu,
    0x00000035u, 0x00000034u, 0x00040020u, 0x00000036u,
    0x00000000u, 0x00000035u, 0x0004003bu, 0x00000036u,
    0x00000037u, 0x00000000u, 0x00040017u, 0x0000003eu,
    0x00000019u, 0x00000003u, 0x00040017u, 0x00000041u,
    0x00000031u, 0x00000004u, 0x00090019u, 0x00000044u,
    0x00000031u, 0x00000001u, 0x00000000u, 0x00000001u,
    0x00000000u, 0x00000002u, 0x00000003u, 0x00040020u,
    0x00000045u, 0x00000000u, 0x00000044u, 0x0004003bu,
    0x00000045u, 0x00000046u, 0x00000000u, 0x0004002bu,
    0x00000031u, 0x0000004fu, 0x00000000u, 0x0004002bu,
    0x00000006u, 0x00000051u, 0x00000008u, 0x0006002cu,
    0x00000009u, 0x00000052u, 0x00000051u, 0x00000051u,
    0x00000011u, 0x00050036u, 0x00000002u, 0x00000004u,
    0x00000000u, 0x00000003u, 0x000200f8u, 0x00000005u,
    0x000300f7u, 0x00000053u, 0x00000000u, 0x000300fbu,
    0x0000000cu, 0x00000054u, 0x000200f8u, 0x00000054u,
    0x00050041u, 0x0000000du, 0x0000000eu, 0x0000000bu,
    0x0000000cu, 0x0004003du, 0x00000006u, 0x0000000fu,
    0x0000000eu, 0x00050041u, 0x0000000du, 0x00000012u,
    0x0000000bu, 0x00000011u, 0x0004003du, 0x00000006u,
    0x00000013u, 0x00000012u, 0x00050041u, 0x0000001bu,
    0x0000001cu, 0x00000018u, 0x0000001au, 0x0004003du,
    0x00000006u, 0x0000001du, 0x0000001cu, 0x000500aeu,
    0x00000014u, 0x0000001eu, 0x0000000fu, 0x0000001du,
    0x000400a8u, 0x00000014u, 0x0000001fu, 0x0000001eu,
    0x000300f7u, 0x00000021u, 0x00000000u, 0x000400fau,
    0x0000001fu, 0x00000020u, 0x00000021u, 0x000200f8u,
    0x00000020u, 0x00050041u, 0x0000001bu, 0x00000024u,
    0x00000018u, 0x00000023u, 0x0004003du, 0x00000006u,
    0x00000025u, 0x00000024u, 0x000500aeu, 0x00000014u,
    0x00000026u, 0x00000013u, 0x00000025u, 0x000200f9u,
    0x00000021u, 0x000200f8u, 0x00000021u, 0x000700f5u,
    0x00000014u, 0x00000027u, 0x0000001eu, 0x00000054u,
    0x00000026u, 0x00000020u, 0x000300f7u, 0x00000029u,
    0x00000000u, 0x000400fau, 0x00000027u, 0x00000028u,
    0x00000029u, 0x000200f8u, 0x00000028u, 0x000200f9u,
    0x00000053u, 0x000200f8u, 0x00000029u, 0x00050041u,
    0x0000000du, 0x0000002eu, 0x0000000bu, 0x0000002du,
    0x0004003du, 0x00000006u, 0x0000002fu, 0x0000002eu,
    0x0004007cu, 0x00000019u, 0x00000030u, 0x0000002fu,
    0x0004003du, 0x00000035u, 0x00000038u, 0x00000037u,
    0x0004007cu, 0x00000019u, 0x0000003au, 0x0000000fu,
    0x0004007c, 0x00000019u, 0x0000003cu, 0x00000013u,
    0x00060050u, 0x0000003eu, 0x0000003fu, 0x0000003au,
    0x0000003cu, 0x00000030u, 0x00040064u, 0x00000034u,
    0x00000040u, 0x00000038u, 0x0007005fu, 0x00000041u,
    0x00000042u, 0x00000040u, 0x0000003fu, 0x00000002u,
    0x0000001au, 0x00050051u, 0x00000031u, 0x00000043u,
    0x00000042u, 0x00000000u, 0x0004003du, 0x00000044u,
    0x00000047u, 0x00000046u, 0x00070050u, 0x00000041u,
    0x00000050u, 0x00000043u, 0x0000004fu, 0x0000004fu,
    0x0000004fu, 0x00040063u, 0x00000047u, 0x0000003fu,
    0x00000050u, 0x000200f9u, 0x00000053u, 0x000200f8u,
    0x00000053u, 0x000100fdu, 0x00010038u,
};

struct PushConstants {
    u32 width;
    u32 height;
};

struct ViewKey {
    u64 image_uid;
    VkImage image;
    VkFormat format;
    VkImageAspectFlags aspect;
    u32 mip;
    u32 layers;

    bool operator==(const ViewKey& other) const noexcept = default;
};

struct ViewKeyHash {
    std::size_t operator()(const ViewKey& k) const noexcept {
        std::size_t h = std::hash<u64>{}(k.image_uid);
        h ^= std::hash<std::uintptr_t>{}(reinterpret_cast<std::uintptr_t>(k.image)) + 0x9e3779b9u +
             (h << 6) + (h >> 2);
        h ^= (static_cast<std::size_t>(k.format) << 16) ^
             (static_cast<std::size_t>(k.aspect) << 8) ^
             (static_cast<std::size_t>(k.mip) << 4) ^ static_cast<std::size_t>(k.layers);
        return h;
    }
};

constexpr std::size_t kMaxCachedViews = 128;

struct PassState {
    std::mutex mutex;
    vk::Device device{};
    bool initialized = false;
    bool failed = false;
    vk::Sampler sampler{};
    vk::DescriptorSetLayout desc_layout{};
    vk::PipelineLayout pipeline_layout{};
    vk::Pipeline pipeline{};
    std::unordered_map<ViewKey, vk::ImageView, ViewKeyHash> views;
    std::deque<ViewKey> view_order;
};

PassState g_pass;

struct PassStats {
    std::atomic<u64> used{0};
    std::atomic<u64> fb_no_storage{0};
    std::atomic<u64> fb_no_sampled{0};
    std::atomic<u64> fb_not_d2c{0};
    std::atomic<u64> fb_bits{0};
    std::atomic<u64> fb_samples{0};
    std::atomic<u64> fb_extent{0};
    std::atomic<u64> fb_aspect{0};
    std::atomic<u64> fb_other{0};
    std::atomic<u64> frames{0};
    std::atomic<s64> last_log_ms{0};
    std::atomic<bool> first_logged{false};
    std::atomic<bool> first_used_logged{false};
};

PassStats g_stats;

void LogStatsNow() noexcept {
    if (!lift_session_log_line) {
        return;
    }
    const u64 used = g_stats.used.load(std::memory_order_relaxed);
    const u64 fb_no_storage = g_stats.fb_no_storage.load(std::memory_order_relaxed);
    const u64 fb_no_sampled = g_stats.fb_no_sampled.load(std::memory_order_relaxed);
    const u64 fb_not_d2c = g_stats.fb_not_d2c.load(std::memory_order_relaxed);
    const u64 fb_bits = g_stats.fb_bits.load(std::memory_order_relaxed);
    const u64 fb_samples = g_stats.fb_samples.load(std::memory_order_relaxed);
    const u64 fb_extent = g_stats.fb_extent.load(std::memory_order_relaxed);
    const u64 fb_aspect = g_stats.fb_aspect.load(std::memory_order_relaxed);
    const u64 fb_other = g_stats.fb_other.load(std::memory_order_relaxed);
    const u64 fb_total = fb_no_storage + fb_no_sampled + fb_not_d2c + fb_bits + fb_samples +
                         fb_extent + fb_aspect + fb_other;
    char buf[512];
    std::snprintf(
        buf, sizeof(buf),
        "[ME1_DEPTH_TO_R32_PASS] used=%llu fb_total=%llu fb_no_storage=%llu fb_no_sampled=%llu "
        "fb_not_d2c=%llu fb_bits=%llu fb_samples=%llu fb_extent=%llu fb_aspect=%llu fb_other=%llu",
        static_cast<unsigned long long>(used), static_cast<unsigned long long>(fb_total),
        static_cast<unsigned long long>(fb_no_storage),
        static_cast<unsigned long long>(fb_no_sampled),
        static_cast<unsigned long long>(fb_not_d2c), static_cast<unsigned long long>(fb_bits),
        static_cast<unsigned long long>(fb_samples), static_cast<unsigned long long>(fb_extent),
        static_cast<unsigned long long>(fb_aspect), static_cast<unsigned long long>(fb_other));
    lift_session_log_line(buf);
}

void MaybeLogStats(bool force) noexcept {
    if (!lift_session_log_line) {
        return;
    }
    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                            std::chrono::steady_clock::now().time_since_epoch())
                            .count();
    s64 prev = g_stats.last_log_ms.load(std::memory_order_relaxed);
    if (prev == 0) {
        g_stats.last_log_ms.compare_exchange_strong(prev, now_ms, std::memory_order_relaxed);
    } else if (now_ms - prev >= 60000) {
        if (g_stats.last_log_ms.compare_exchange_strong(prev, now_ms, std::memory_order_relaxed)) {
            force = true;
        }
    }
    if (force) {
        LogStatsNow();
    }
}

bool RecordOutcome(std::atomic<u64>& counter, bool ok) noexcept {
    counter.fetch_add(1, std::memory_order_relaxed);
    bool force = !g_stats.first_logged.exchange(true, std::memory_order_relaxed);
    if (ok && !g_stats.first_used_logged.exchange(true, std::memory_order_relaxed)) {
        force = true;
    }
    MaybeLogStats(force);
    return ok;
}

bool EnsureInitializedLocked(vk::Device device) {
    if (g_pass.initialized) {
        return g_pass.device == device && !g_pass.failed;
    }
    g_pass.device = device;
    g_pass.initialized = true;

    const vk::SamplerCreateInfo sampler_ci{
        .magFilter = vk::Filter::eNearest,
        .minFilter = vk::Filter::eNearest,
        .mipmapMode = vk::SamplerMipmapMode::eNearest,
        .addressModeU = vk::SamplerAddressMode::eClampToEdge,
        .addressModeV = vk::SamplerAddressMode::eClampToEdge,
        .addressModeW = vk::SamplerAddressMode::eClampToEdge,
        .minLod = 0.0f,
        .maxLod = 0.0f,
    };
    auto sampler_res = device.createSampler(sampler_ci);
    if (sampler_res.result != vk::Result::eSuccess) {
        g_pass.failed = true;
        return false;
    }
    g_pass.sampler = sampler_res.value;

    const std::array<vk::DescriptorSetLayoutBinding, 2> bindings{{
        {
            .binding = 0,
            .descriptorType = vk::DescriptorType::eCombinedImageSampler,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
            .pImmutableSamplers = &g_pass.sampler,
        },
        {
            .binding = 1,
            .descriptorType = vk::DescriptorType::eStorageImage,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
    }};
    const vk::DescriptorSetLayoutCreateInfo desc_layout_ci{
        .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    };
    auto desc_res = device.createDescriptorSetLayout(desc_layout_ci);
    if (desc_res.result != vk::Result::eSuccess) {
        g_pass.failed = true;
        return false;
    }
    g_pass.desc_layout = desc_res.value;

    const vk::PushConstantRange pc_range{
        .stageFlags = vk::ShaderStageFlagBits::eCompute,
        .offset = 0,
        .size = sizeof(PushConstants),
    };
    const vk::PipelineLayoutCreateInfo layout_ci{
        .setLayoutCount = 1,
        .pSetLayouts = &g_pass.desc_layout,
        .pushConstantRangeCount = 1,
        .pPushConstantRanges = &pc_range,
    };
    auto layout_res = device.createPipelineLayout(layout_ci);
    if (layout_res.result != vk::Result::eSuccess) {
        g_pass.failed = true;
        return false;
    }
    g_pass.pipeline_layout = layout_res.value;

    const vk::ShaderModuleCreateInfo shader_ci{
        .codeSize = sizeof(kDepthToR32CompSpv),
        .pCode = kDepthToR32CompSpv,
    };
    auto module_res = device.createShaderModule(shader_ci);
    if (module_res.result != vk::Result::eSuccess) {
        g_pass.failed = true;
        return false;
    }
    const vk::ShaderModule module = module_res.value;

    const vk::ComputePipelineCreateInfo pipe_ci{
        .stage =
            {
                .stage = vk::ShaderStageFlagBits::eCompute,
                .module = module,
                .pName = "main",
            },
        .layout = g_pass.pipeline_layout,
    };
    auto pipe_res = device.createComputePipeline({}, pipe_ci);
    device.destroyShaderModule(module);
    if (pipe_res.result != vk::Result::eSuccess) {
        g_pass.failed = true;
        return false;
    }
    g_pass.pipeline = pipe_res.value;
    return true;
}

vk::ImageView GetOrCreateViewLocked(vk::Device device, Vulkan::Scheduler& scheduler,
                                    const VideoCore::Image& image, vk::Format format,
                                    vk::ImageAspectFlags aspect, u32 mip, u32 layers) {
    const ViewKey key{
        .image_uid = image.image_uid,
        .image = static_cast<VkImage>(image.GetImage()),
        .format = static_cast<VkFormat>(format),
        .aspect = static_cast<VkImageAspectFlags>(aspect),
        .mip = mip,
        .layers = layers,
    };
    if (const auto it = g_pass.views.find(key); it != g_pass.views.end()) {
        return it->second;
    }

    const vk::ImageViewCreateInfo view_ci{
        .image = image.GetImage(),
        .viewType = vk::ImageViewType::e2DArray,
        .format = format,
        .components = {},
        .subresourceRange =
            {
                .aspectMask = aspect,
                .baseMipLevel = mip,
                .levelCount = 1,
                .baseArrayLayer = 0,
                .layerCount = layers,
            },
    };
    auto view_res = device.createImageView(view_ci);
    if (view_res.result != vk::Result::eSuccess) {
        return VK_NULL_HANDLE;
    }

    if (g_pass.view_order.size() >= kMaxCachedViews) {
        const ViewKey evict = g_pass.view_order.front();
        g_pass.view_order.pop_front();
        if (const auto it = g_pass.views.find(evict); it != g_pass.views.end()) {
            const vk::ImageView old_view = it->second;
            g_pass.views.erase(it);
            scheduler.DeferOperation([device, old_view] { device.destroyImageView(old_view); });
        }
    }

    g_pass.views.emplace(key, view_res.value);
    g_pass.view_order.push_back(key);
    return view_res.value;
}

} // namespace

bool TryDepthToR32Pass(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler,
                       VideoCore::Image& src_image, VideoCore::Image& dst_image) {
    const auto& src_info = src_image.info;
    const auto& dst_info = dst_image.info;

    if (!src_info.props.is_depth || dst_info.props.is_depth) {
        return RecordOutcome(g_stats.fb_not_d2c, false);
    }
    if (src_info.num_bits != 32 || dst_info.num_bits != 32) {
        return RecordOutcome(g_stats.fb_bits, false);
    }
    if (src_info.num_samples != 1 || dst_info.num_samples != 1) {
        return RecordOutcome(g_stats.fb_samples, false);
    }
    if (src_info.size.width != dst_info.size.width || src_info.size.height != dst_info.size.height) {
        return RecordOutcome(g_stats.fb_extent, false);
    }
    if (!(src_image.aspect_mask & vk::ImageAspectFlagBits::eDepth) ||
        !(dst_image.aspect_mask & vk::ImageAspectFlagBits::eColor)) {
        return RecordOutcome(g_stats.fb_aspect, false);
    }
    if (!(src_image.usage_flags & vk::ImageUsageFlagBits::eSampled)) {
        return RecordOutcome(g_stats.fb_no_sampled, false);
    }
    if (!(dst_image.usage_flags & vk::ImageUsageFlagBits::eStorage)) {
        return RecordOutcome(g_stats.fb_no_storage, false);
    }

    const u32 num_mips = std::min(src_info.resources.levels, dst_info.resources.levels);
    const u32 num_layers = std::min(src_info.resources.layers, dst_info.resources.layers);
    if (num_mips == 0 || num_layers == 0 ||
        (src_info.resources.layers != dst_info.resources.layers && num_mips != 1)) {
        return RecordOutcome(g_stats.fb_other, false);
    }

    dst_image.SetBackingSamples(dst_info.num_samples, false);
    src_image.SetBackingSamples(src_info.num_samples);

    if (src_image.backing->image.image_ci.imageType != vk::ImageType::e2D ||
        dst_image.backing->image.image_ci.imageType != vk::ImageType::e2D) {
        return RecordOutcome(g_stats.fb_other, false);
    }

    const vk::Device device = instance.GetDevice();
    const vk::Format src_format = src_image.backing->image.image_ci.format;

    vk::Pipeline pipeline{};
    vk::PipelineLayout pipeline_layout{};
    std::array<vk::ImageView, 16> src_views{};
    std::array<vk::ImageView, 16> dst_views{};
    if (num_mips > src_views.size()) {
        return RecordOutcome(g_stats.fb_other, false);
    }

    {
        std::scoped_lock lock{g_pass.mutex};
        if (!EnsureInitializedLocked(device)) {
            return RecordOutcome(g_stats.fb_other, false);
        }
        pipeline = g_pass.pipeline;
        pipeline_layout = g_pass.pipeline_layout;
        for (u32 mip = 0; mip < num_mips; ++mip) {
            src_views[mip] = GetOrCreateViewLocked(
                device, scheduler, src_image, src_format, vk::ImageAspectFlagBits::eDepth, mip,
                num_layers);
            dst_views[mip] = GetOrCreateViewLocked(
                device, scheduler, dst_image, vk::Format::eR32Sfloat,
                vk::ImageAspectFlagBits::eColor, mip, num_layers);
            if (!src_views[mip] || !dst_views[mip]) {
                return RecordOutcome(g_stats.fb_other, false);
            }
        }
    }

    dst_image.flags |= VideoCore::ImageFlagBits::GpuContentWritten;
    if (True(src_image.flags & VideoCore::ImageFlagBits::GpuModified)) {
        dst_image.flags |= VideoCore::ImageFlagBits::GpuModified;
    }

    scheduler.EndRendering();
    src_image.Transit(vk::ImageLayout::eShaderReadOnlyOptimal,
                      vk::AccessFlagBits2::eShaderSampledRead, {});
    dst_image.Transit(vk::ImageLayout::eGeneral, vk::AccessFlagBits2::eShaderStorageWrite, {});

    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, pipeline);

    for (u32 mip = 0; mip < num_mips; ++mip) {
        const u32 mip_w = std::max(src_info.size.width >> mip, 1u);
        const u32 mip_h = std::max(src_info.size.height >> mip, 1u);

        const vk::DescriptorImageInfo src_desc{
            .sampler = VK_NULL_HANDLE,
            .imageView = src_views[mip],
            .imageLayout = vk::ImageLayout::eShaderReadOnlyOptimal,
        };
        const vk::DescriptorImageInfo dst_desc{
            .sampler = VK_NULL_HANDLE,
            .imageView = dst_views[mip],
            .imageLayout = vk::ImageLayout::eGeneral,
        };
        const std::array<vk::WriteDescriptorSet, 2> writes{{
            {
                .dstSet = VK_NULL_HANDLE,
                .dstBinding = 0,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eCombinedImageSampler,
                .pImageInfo = &src_desc,
            },
            {
                .dstSet = VK_NULL_HANDLE,
                .dstBinding = 1,
                .dstArrayElement = 0,
                .descriptorCount = 1,
                .descriptorType = vk::DescriptorType::eStorageImage,
                .pImageInfo = &dst_desc,
            },
        }};
        Vulkan::Pipeline::InvalidateDescriptorSetCache();
        cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, pipeline_layout, 0, writes);

        const PushConstants pc{mip_w, mip_h};
        cmdbuf.pushConstants(pipeline_layout, vk::ShaderStageFlagBits::eCompute, 0, sizeof(pc),
                             &pc);
        cmdbuf.dispatch(Common::DivCeil(mip_w, 8u), Common::DivCeil(mip_h, 8u), num_layers);
    }

    dst_image.Transit(vk::ImageLayout::eGeneral,
                      vk::AccessFlagBits2::eShaderRead | vk::AccessFlagBits2::eTransferRead, {});
    return RecordOutcome(g_stats.used, true);
}

void OnDepthToR32Frame() {
    const u64 f = g_stats.frames.fetch_add(1, std::memory_order_relaxed) + 1;
    if ((f % 600ULL) == 0ULL) {
        LogStatsNow();
    }
}

void ShutdownDepthToR32Pass() {
    LogStatsNow();
    std::scoped_lock lock{g_pass.mutex};
    if (!g_pass.initialized) {
        return;
    }
    const vk::Device device = g_pass.device;
    if (device) {
        for (const auto& [key, view] : g_pass.views) {
            if (view) {
                device.destroyImageView(view);
            }
        }
        if (g_pass.pipeline) {
            device.destroyPipeline(g_pass.pipeline);
        }
        if (g_pass.pipeline_layout) {
            device.destroyPipelineLayout(g_pass.pipeline_layout);
        }
        if (g_pass.desc_layout) {
            device.destroyDescriptorSetLayout(g_pass.desc_layout);
        }
        if (g_pass.sampler) {
            device.destroySampler(g_pass.sampler);
        }
    }
    g_pass.views.clear();
    g_pass.view_order.clear();
    g_pass.pipeline = VK_NULL_HANDLE;
    g_pass.pipeline_layout = VK_NULL_HANDLE;
    g_pass.desc_layout = VK_NULL_HANDLE;
    g_pass.sampler = VK_NULL_HANDLE;
    g_pass.device = VK_NULL_HANDLE;
    g_pass.initialized = false;
    g_pass.failed = false;
}

} // namespace Me1Host
