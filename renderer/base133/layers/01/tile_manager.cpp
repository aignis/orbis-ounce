#include "va1354.h"
#include <cstdio>
extern "C" void me2_rlog_line(const char *s) __attribute__((weak));
#include "t487_gpu_passes.h"
// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include "video_core/buffer_cache/buffer.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_pipeline_common.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_util.h"
#include "video_core/texture_cache/image.h"
#include "video_core/texture_cache/image_info.h"
#include "video_core/texture_cache/image_view.h"
#include "video_core/texture_cache/tile_manager.h"

#include "video_core/host_shaders/tiling_comp.h"

#include <magic_enum/magic_enum.hpp>
#include <vk_mem_alloc.h>

extern "C" void lift_terminal_values(const char* event, uint64_t a, uint64_t b, uint64_t c,
                                     uint64_t d) __attribute__((weak));

/* T4052: pipeline-creation checkpoints with slot and frame. OFF by default (macro
 * vanishes); rebuild with -DLIFT_PRESENT_TRACE=1 so a hang inside GetTilingPipeline
 * leaves present_pipeline_enter and no matching present_pipeline_leave in terminal.log. */
#ifndef LIFT_PRESENT_TRACE
#define LIFT_PRESENT_TRACE 0
#endif
#if LIFT_PRESENT_TRACE
extern "C" int me1_current_slot(void) __attribute__((weak));
extern "C" int lift_async_present_slot(void) __attribute__((weak));
extern "C" uint64_t lift_present_frame(void) __attribute__((weak));
static uint32_t present_slot() {
    int slot = me1_current_slot ? me1_current_slot() : -1;
    if (slot < 0 && lift_async_present_slot) slot = lift_async_present_slot();
    return slot < 0 ? UINT32_MAX : uint32_t(slot);
}
static uint64_t present_frame() { return lift_present_frame ? lift_present_frame() : 0; }
#define PRESENT_TRACE(name, a, b, c, d)                                                    \
    do {                                                                                   \
        if (lift_terminal_values)                                                          \
            lift_terminal_values((name), (uint64_t)(a), (uint64_t)(b), (uint64_t)(c),      \
                                 (uint64_t)(d));                                           \
    } while (0)
#else
static inline uint32_t present_slot() { return UINT32_MAX; }
static inline uint64_t present_frame() { return 0; }
#define PRESENT_TRACE(name, a, b, c, d) ((void)0)
#endif

#ifndef T8_TILER_PCACHE
#define T8_TILER_PCACHE 0
#endif
#if T8_TILER_PCACHE
#include "t8_shared_pcache.h"
#endif

namespace VideoCore {

struct TilingInfo {
    u32 bank_swizzle;
    u32 num_slices;
    u32 num_mips;
    std::array<ImageInfo::MipInfo, 16> mips;
};

TileManager::TileManager(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler,
                         StreamBuffer& stream_buffer_)
    : instance{instance}, scheduler{scheduler}, stream_buffer{stream_buffer_} {
    const auto device = instance.GetDevice();
    const std::array<vk::DescriptorSetLayoutBinding, 3> bindings = {{
        {
            .binding = 0,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
        {
            .binding = 1,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
        {
            .binding = 2,
            .descriptorType = vk::DescriptorType::eUniformBuffer,
            .descriptorCount = 1,
            .stageFlags = vk::ShaderStageFlagBits::eCompute,
        },
    }};

    const vk::DescriptorSetLayoutCreateInfo desc_layout_ci = {
        .flags = vk::DescriptorSetLayoutCreateFlagBits::ePushDescriptorKHR,
        .bindingCount = static_cast<u32>(bindings.size()),
        .pBindings = bindings.data(),
    };
    auto desc_layout_result = device.createDescriptorSetLayoutUnique(desc_layout_ci);
    ASSERT_MSG(desc_layout_result.result == vk::Result::eSuccess,
               "Failed to create descriptor set layout: {}",
               vk::to_string(desc_layout_result.result));
    desc_layout = std::move(desc_layout_result.value);

    const vk::DescriptorSetLayout set_layout = *desc_layout;
    const vk::PipelineLayoutCreateInfo layout_info = {
        .setLayoutCount = 1U,
        .pSetLayouts = &set_layout,
        .pushConstantRangeCount = 0U,
        .pPushConstantRanges = nullptr,
    };
    auto [layout_result, layout] = device.createPipelineLayoutUnique(layout_info);
    ASSERT_MSG(layout_result == vk::Result::eSuccess, "Failed to create pipeline layout: {}",
               vk::to_string(layout_result));
    pl_layout = std::move(layout);
}

TileManager::~TileManager() {
    // Pool ownership ends here. Deferred destruction would enqueue new callbacks
    // after the context's final drain, leaking buffers at device teardown.
    if (std::ranges::any_of(scratch_pool, [&](const ScratchEntry& entry) {
            return !scheduler.IsFree(entry.tick);
        })) scheduler.Finish();
    for (const auto& entry : scratch_pool) {
        VA1354::Retire(uint64_t(static_cast<VkBuffer>(entry.buffer.first)));
        vmaDestroyBuffer(instance.GetAllocator(), entry.buffer.first, entry.buffer.second);
    }
}

void TileManager::DiscardCompletedScratch() {
        std::erase_if(scratch_pool, [&](const ScratchEntry& entry) {
            if (!scheduler.IsFree(entry.tick)) return false;
            VA1354::Retire(uint64_t(static_cast<VkBuffer>(entry.buffer.first)));
        vmaDestroyBuffer(instance.GetAllocator(), entry.buffer.first, entry.buffer.second);
            return true;
        });
}

TileManager::ScratchBuffer TileManager::GetScratchBuffer(u32 size) {
    // A buffer remains owned by its submission until the GPU completes its tick.
    // In particular, two requests within the same command buffer cannot alias.
    auto best = scratch_pool.end();
    for (auto it = scratch_pool.begin(); it != scratch_pool.end(); ++it) {
        if (it->size >= size && scheduler.IsFree(it->tick) &&
            (best == scratch_pool.end() || it->size < best->size)) best = it;
    }
    if (best != scratch_pool.end()) {
        best->tick = scheduler.CurrentTick();
        return best->buffer;
    }
    constexpr auto usage =
        vk::BufferUsageFlagBits::eUniformBuffer | vk::BufferUsageFlagBits::eStorageBuffer |
        vk::BufferUsageFlagBits::eTransferSrc | vk::BufferUsageFlagBits::eTransferDst;

    const vk::BufferCreateInfo buffer_ci = {
        .size = size,
        .usage = usage,
    };

    const VmaAllocationCreateInfo alloc_info{
        .usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE,
    };

    VkBuffer buffer;
    VmaAllocation allocation;
    const auto buffer_ci_unsafe = static_cast<VkBufferCreateInfo>(buffer_ci);
    auto result = vmaCreateBuffer(instance.GetAllocator(), &buffer_ci_unsafe, &alloc_info,
                                        &buffer, &allocation, nullptr);
    if (result == VK_ERROR_OUT_OF_DEVICE_MEMORY || result == VK_ERROR_OUT_OF_HOST_MEMORY) {
        // Reclaim only completed allocations; never wait on or recycle in-flight work.
        DiscardCompletedScratch();
        result = vmaCreateBuffer(instance.GetAllocator(), &buffer_ci_unsafe, &alloc_info,
                                 &buffer, &allocation, nullptr);
    }
    ASSERT_MSG(result == VK_SUCCESS, "Scratch allocation failed: {}", int(result));
    VmaAllocationInfo va_info{};vmaGetAllocationInfo(instance.GetAllocator(),allocation,&va_info);
    VA1354::Add(uint64_t(buffer),size,0,uint64_t(va_info.deviceMemory),va_info.offset,va_info.size,uint64_t(buffer_ci_unsafe.usage),false,false,"VMA/scratch/no-BDA-usage");
    scratch_pool.push_back({{buffer, allocation}, size, scheduler.CurrentTick()});
    return {buffer, allocation};
}

vk::Pipeline TileManager::GetTilingPipeline(const ImageInfo& info, bool is_tiler) {
    const u32 pl_id = u32(info.tile_mode) * NUM_BPPS + std::bit_width(info.num_bits) - 4;
    PRESENT_TRACE("present_pipeline_enter", present_slot(), present_frame(), pl_id, is_tiler);
    auto& tiling_pipelines = is_tiler ? tilers : detilers;
    if (auto pipeline = *tiling_pipelines[pl_id]; pipeline != VK_NULL_HANDLE) {
        PRESENT_TRACE("present_pipeline_leave", present_slot(), present_frame(), pl_id, 1);
        return pipeline;
    }

    const auto device = instance.GetDevice();
    const auto micro_tile_mode = AmdGpu::GetMicroTileMode(info.tile_mode);
    std::vector<std::string> defines = {
        fmt::format("BITS_PER_PIXEL={}", info.num_bits),
        fmt::format("NUM_SAMPLES={}", info.num_samples),
        fmt::format("ARRAY_MODE={}", u32(info.array_mode)),
        fmt::format("MICRO_TILE_MODE={}", u32(micro_tile_mode)),
        fmt::format("MICRO_TILE_THICKNESS={}", AmdGpu::GetMicroTileThickness(info.array_mode)),
    };
    if (AmdGpu::IsMacroTiled(info.array_mode)) {
        const auto macro_tile_mode =
            AmdGpu::CalculateMacrotileMode(info.tile_mode, info.num_bits, info.num_samples);
        const u32 num_banks = AmdGpu::GetNumBanks(macro_tile_mode);
        defines.emplace_back(
            fmt::format("PIPE_CONFIG={}", u32(AmdGpu::GetPipeConfig(info.tile_mode))));
        defines.emplace_back(fmt::format("BANK_WIDTH={}", AmdGpu::GetBankWidth(macro_tile_mode)));
        defines.emplace_back(fmt::format("BANK_HEIGHT={}", AmdGpu::GetBankHeight(macro_tile_mode)));
        defines.emplace_back(fmt::format("NUM_BANKS={}", num_banks));
        defines.emplace_back(fmt::format("NUM_BANK_BITS={}", std::bit_width(num_banks) - 1));
        defines.emplace_back(fmt::format(
            "TILE_SPLIT_BYTES={}", AmdGpu::CalculateTileSplit(info.tile_mode, info.array_mode,
                                                              micro_tile_mode, info.num_bits)));
        defines.emplace_back(
            fmt::format("MACRO_TILE_ASPECT={}", AmdGpu::GetMacrotileAspect(macro_tile_mode)));
    }
    if (is_tiler) {
        defines.emplace_back(fmt::format("IS_TILER=1"));
    }

    static int t3728_thin1d8_logged = 0;
    const bool trace_thin1d8 =
        !is_tiler && info.tile_mode == AmdGpu::TileMode::Thin1DThin && info.num_bits == 8 &&
        lift_terminal_values != nullptr &&
        __atomic_exchange_n(&t3728_thin1d8_logged, 1, __ATOMIC_ACQ_REL) == 0;
    if (trace_thin1d8) {
        lift_terminal_values("t3728_thin1d8_compile_enter", pl_id, info.num_bits,
                             u64(info.array_mode), u64(micro_tile_mode));
    }

    const auto& module = Vulkan::Compile(HostShaders::TILING_COMP,
                                         vk::ShaderStageFlagBits::eCompute, device, defines);
    const uint64_t module_handle =
        static_cast<uint64_t>(reinterpret_cast<uintptr_t>(static_cast<VkShaderModule>(module)));
    if (trace_thin1d8) {
        lift_terminal_values("t3728_thin1d8_compile_leave", pl_id, module_handle, defines.size(),
                             0);
    }
    const auto module_name = fmt::format("{}_{} {}", magic_enum::enum_name(info.tile_mode),
                                         info.num_bits, is_tiler ? "tiler" : "detiler");
    static unsigned me2_tm_cnt = 0;
    const unsigned me2_tm_id = ++me2_tm_cnt;
    if (me2_tm_id <= 6 && me2_rlog_line) {
        char mb[96];
        std::snprintf(mb, sizeof mb, "ME2_TM #%u pipeline_enter %s", me2_tm_id, module_name.c_str());
        me2_rlog_line(mb);
    }
    LOG_INFO(Render_Vulkan, "Compiling shader {}", module_name);
    for (const auto& def : defines) {
        LOG_INFO(Render_Vulkan, "#define {}", def);
    }
    if (trace_thin1d8) {
        const uint64_t device_handle =
            static_cast<uint64_t>(reinterpret_cast<uintptr_t>(static_cast<VkDevice>(device)));
        lift_terminal_values("t3728_thin1d8_setname_enter", pl_id, module_handle, device_handle, 0);
    }
    Vulkan::SetObjectName(device, module, module_name);
    if (trace_thin1d8) {
        lift_terminal_values("t3728_thin1d8_setname_leave", pl_id, module_handle, 0, 0);
    }
    const vk::PipelineShaderStageCreateInfo shader_ci = {
        .stage = vk::ShaderStageFlagBits::eCompute,
        .module = module,
        .pName = "main",
    };
    const vk::ComputePipelineCreateInfo compute_pipeline_ci = {
        .stage = shader_ci,
        .layout = *pl_layout,
    };
    if (trace_thin1d8) {
        const uint64_t layout_handle = static_cast<uint64_t>(
            reinterpret_cast<uintptr_t>(static_cast<VkPipelineLayout>(*pl_layout)));
        lift_terminal_values("t3728_thin1d8_pipeline_enter", pl_id, module_handle, layout_handle,
                             0);
    }
#if T8_TILER_PCACHE
    const vk::PipelineCache pcache = Vulkan::GetSharedPipelineCache(device);
#else
    const vk::PipelineCache pcache = VK_NULL_HANDLE;
#endif
    auto [result, pipeline] =
        device.createComputePipelineUnique(pcache, compute_pipeline_ci);
    if (trace_thin1d8) {
        const uint64_t pipeline_handle = static_cast<uint64_t>(
            reinterpret_cast<uintptr_t>(static_cast<VkPipeline>(*pipeline)));
        lift_terminal_values("t3728_thin1d8_pipeline_leave", pl_id,
                             static_cast<uint64_t>(static_cast<int64_t>(static_cast<int32_t>(result))),
                             pipeline_handle, 0);
    }
    ASSERT_MSG(result == vk::Result::eSuccess, "Detiler pipeline creation failed {}",
               vk::to_string(result));
    if (me2_tm_id <= 6 && me2_rlog_line) {
        char mb[96];
        std::snprintf(mb, sizeof mb, "ME2_TM #%u pipeline_ok %s", me2_tm_id, module_name.c_str());
        me2_rlog_line(mb);
    }
    tiling_pipelines[pl_id] = std::move(pipeline);
    device.destroyShaderModule(module);
    if (trace_thin1d8) {
        lift_terminal_values("t3754_thin1d8_destroy_leave", pl_id, module_handle, 0, 0);
    }
    PRESENT_TRACE("present_pipeline_leave", present_slot(), present_frame(), pl_id, 0);
    return *tiling_pipelines[pl_id];
}

TileManager::Result TileManager::DetileImage(vk::Buffer in_buffer, u32 in_offset,
                                             const ImageInfo& info, bool stencil) {
    if (stencil) { scheduler.EndRendering(); T487::BeginCategory(scheduler, T487::Category::StencilDetile); }
    if (!info.props.is_tiled) {
        if (stencil) T487::EndCategory(scheduler);
        return {in_buffer, in_offset};
    }

    TilingInfo params{};
    params.bank_swizzle = info.bank_swizzle;
    params.num_slices = info.props.is_volume ? info.size.depth : info.resources.layers;
    params.num_mips = info.resources.levels;
    for (u32 mip = 0; mip < params.num_mips; ++mip) {
        auto& mip_info = params.mips[mip];
        mip_info = info.mips_layout[mip];
        if (info.props.is_block) {
            mip_info.pitch = std::max((mip_info.pitch + 3) / 4, 1U);
            mip_info.height = std::max((mip_info.height + 3) / 4, 1U);
        }
    }

    const vk::DescriptorBufferInfo params_buffer_info{
        .buffer = stream_buffer.Handle(),
        .offset = stream_buffer.Copy(&params, sizeof(params), instance.UniformMinAlignment()),
        .range = sizeof(params),
    };

    const auto [out_buffer, out_allocation] = GetScratchBuffer(info.guest_size);

    scheduler.EndRendering();

    static int t3754_thin1d8_detile_logged = 0;
    const bool trace_thin1d8_detile =
        info.tile_mode == AmdGpu::TileMode::Thin1DThin && info.num_bits == 8 &&
        lift_terminal_values != nullptr &&
        __atomic_exchange_n(&t3754_thin1d8_detile_logged, 1, __ATOMIC_ACQ_REL) == 0;

    const auto cmdbuf = scheduler.CommandBuffer();
    cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, GetTilingPipeline(info, false));

    const vk::DescriptorBufferInfo tiled_buffer_info{
        .buffer = in_buffer,
        .offset = in_offset,
        .range = info.guest_size,
    };

    const vk::DescriptorBufferInfo linear_buffer_info{
        .buffer = out_buffer,
        .offset = 0,
        .range = info.guest_size,
    };

    const std::array<vk::WriteDescriptorSet, 3> set_writes = {{
        {
            .dstSet = VK_NULL_HANDLE,
            .dstBinding = 0,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo = &tiled_buffer_info,
        },
        {
            .dstSet = VK_NULL_HANDLE,
            .dstBinding = 1,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo = &linear_buffer_info,
        },
        {
            .dstSet = VK_NULL_HANDLE,
            .dstBinding = 2,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eUniformBuffer,
            .pBufferInfo = &params_buffer_info,
        },
    }};
    if (trace_thin1d8_detile) {
        lift_terminal_values("t3754_thin1d8_pushdesc_enter", info.guest_size,
                             uint64_t(reinterpret_cast<uintptr_t>(VkCommandBuffer(cmdbuf))),
                             uint64_t(reinterpret_cast<uintptr_t>(VkPipelineLayout(*pl_layout))),
                             0);
    }
    Vulkan::Pipeline::InvalidateDescriptorSetCache();
    cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *pl_layout, 0, set_writes);

    const auto texels_per_thread = info.num_bits == 8 ? 4u : 1u;
    const auto texels = info.guest_size / (info.num_bits / 8);
    const auto group_texels = 64 * texels_per_thread;
    const auto dim_x = (texels + group_texels - 1) / group_texels;
    cmdbuf.dispatch(dim_x, 1, 1);
    {
        static unsigned me2_det_cnt = 0;
        if (++me2_det_cnt <= 8 && me2_rlog_line) {
            char mb[96];
            std::snprintf(mb, sizeof mb, "ME2_TM detile_leave #%u mode=%d bits=%u dim_x=%u",
                          me2_det_cnt, (int)info.tile_mode, info.num_bits, dim_x);
            me2_rlog_line(mb);
        }
    }
    if (trace_thin1d8_detile) {
        lift_terminal_values("t3754_thin1d8_dispatch_leave", info.guest_size, dim_x, 0, 0);
    }
    if (stencil) T487::EndCategory(scheduler);
    return {out_buffer, 0};
}

void TileManager::TileImage(Image& in_image, std::span<vk::BufferImageCopy> buffer_copies,
                            vk::Buffer out_buffer, u32 out_offset, u32 copy_size) {
    const auto& info = in_image.info;
    if (!info.props.is_tiled) {
        for (auto& copy : buffer_copies) {
            copy.bufferOffset += out_offset;
        }
        in_image.Download(buffer_copies, out_buffer, out_offset, copy_size);
        return;
    }

    TilingInfo params{};
    params.bank_swizzle = info.bank_swizzle;
    params.num_slices = info.props.is_volume ? info.size.depth : info.resources.layers;
    params.num_mips = static_cast<u32>(buffer_copies.size());
    for (u32 mip = 0; mip < params.num_mips; ++mip) {
        auto& mip_info = params.mips[mip];
        mip_info = info.mips_layout[mip];
        if (info.props.is_block) {
            mip_info.pitch = std::max((mip_info.pitch + 3) / 4, 1U);
            mip_info.height = std::max((mip_info.height + 3) / 4, 1U);
        }
    }

    const vk::DescriptorBufferInfo params_buffer_info{
        .buffer = stream_buffer.Handle(),
        .offset = stream_buffer.Copy(&params, sizeof(params), instance.UniformMinAlignment()),
        .range = sizeof(params),
    };

    const auto [temp_buffer, temp_allocation] = GetScratchBuffer(info.guest_size);

    const auto cmdbuf = scheduler.CommandBuffer();
    in_image.Download(buffer_copies, temp_buffer, 0, copy_size);

    cmdbuf.bindPipeline(vk::PipelineBindPoint::eCompute, GetTilingPipeline(info, true));

    const vk::DescriptorBufferInfo tiled_buffer_info{
        .buffer = out_buffer,
        .offset = out_offset,
        .range = info.guest_size,
    };

    const vk::DescriptorBufferInfo linear_buffer_info{
        .buffer = temp_buffer,
        .offset = 0,
        .range = info.guest_size,
    };

    const std::array<vk::WriteDescriptorSet, 3> set_writes = {{
        {
            .dstSet = VK_NULL_HANDLE,
            .dstBinding = 0,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo = &tiled_buffer_info,
        },
        {
            .dstSet = VK_NULL_HANDLE,
            .dstBinding = 1,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eStorageBuffer,
            .pBufferInfo = &linear_buffer_info,
        },
        {
            .dstSet = VK_NULL_HANDLE,
            .dstBinding = 2,
            .dstArrayElement = 0,
            .descriptorCount = 1,
            .descriptorType = vk::DescriptorType::eUniformBuffer,
            .pBufferInfo = &params_buffer_info,
        },
    }};
    Vulkan::Pipeline::InvalidateDescriptorSetCache();
    cmdbuf.pushDescriptorSetKHR(vk::PipelineBindPoint::eCompute, *pl_layout, 0, set_writes);

    const auto dim_x = (info.guest_size / (info.num_bits / 8)) / 64;
    cmdbuf.dispatch(dim_x, 1, 1);
    {
        static unsigned me2_det_cnt = 0;
        if (++me2_det_cnt <= 8 && me2_rlog_line) {
            char mb[96];
            std::snprintf(mb, sizeof mb, "ME2_TM detile_leave #%u mode=%d bits=%u dim_x=%u",
                          me2_det_cnt, (int)info.tile_mode, info.num_bits, dim_x);
            me2_rlog_line(mb);
        }
    }
}

} // namespace VideoCore
