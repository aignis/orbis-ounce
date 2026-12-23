// Bridge to shadPS4's liverpool_to_vk tables (see shadps4_formats.h). GPL-2.0-or-later.
#include "shadps4_formats.h"

#include "video_core/amdgpu/pixel_format.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"

VkFormat shadps4_surface_format(uint8_t data_format, uint8_t num_format) {
    namespace L = Vulkan::LiverpoolToVK;
    if (data_format >= (1u << L::amd_gpu_data_format_bit_size) ||
        num_format >= (1u << L::amd_gpu_number_format_bit_size))
        return VK_FORMAT_UNDEFINED;
    const auto result = L::surface_format_table[L::GetSurfaceFormatTableIndex(
        static_cast<AmdGpu::DataFormat>(data_format), static_cast<AmdGpu::NumberFormat>(num_format))];
    return static_cast<VkFormat>(result);
}

VkComponentMapping shadps4_image_swizzle(uint8_t data_format, const uint8_t dst_sel[4]) {
    AmdGpu::CompMapping mapping{static_cast<AmdGpu::CompSwizzle>(dst_sel[0]), static_cast<AmdGpu::CompSwizzle>(dst_sel[1]),
                                static_cast<AmdGpu::CompSwizzle>(dst_sel[2]), static_cast<AmdGpu::CompSwizzle>(dst_sel[3])};
    mapping = AmdGpu::RemapSwizzle(static_cast<AmdGpu::DataFormat>(data_format), mapping);
    const vk::ComponentMapping out = Vulkan::LiverpoolToVK::ComponentMapping(mapping);
    return {static_cast<VkComponentSwizzle>(out.r), static_cast<VkComponentSwizzle>(out.g),
            static_cast<VkComponentSwizzle>(out.b), static_cast<VkComponentSwizzle>(out.a)};
}

uint32_t shadps4_bits_per_element(uint8_t data_format) {
    return AmdGpu::NumBitsPerElement(static_cast<AmdGpu::DataFormat>(data_format));
}

bool shadps4_is_block_coded(uint8_t data_format) {
    return AmdGpu::IsBlockCoded(static_cast<AmdGpu::DataFormat>(data_format));
}

uint32_t shadps4_mapped_format_count() {
    uint32_t n = 0;
    for (const auto f : Vulkan::LiverpoolToVK::surface_format_table)
        n += f != vk::Format::eUndefined;
    return n;
}
