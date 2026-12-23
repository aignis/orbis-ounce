// C-style bridge to shadPS4's GNM -> Vulkan format tables for me1_replay.cpp.
//
// The tables live in shadps4/video_core/renderer_vulkan/liverpool_to_vk.{h,cpp}, copied unchanged from
// https://github.com/shadps4-emu/shadPS4 (src/video_core/renderer_vulkan/liverpool_to_vk.*, GPL-2.0-or-later,
// Copyright 2024-2026 shadPS4 Emulator Project). This bridge only exposes them with plain Vulkan C types so the
// replay does not need Vulkan-Hpp in its own translation unit.
#pragma once
#include <cstdint>
#include <vulkan/vulkan.h>

// AmdGpu::DataFormat / NumberFormat -> VkFormat; VK_FORMAT_UNDEFINED when shadPS4 has no mapping (no assert).
VkFormat shadps4_surface_format(uint8_t data_format, uint8_t num_format);
// CompSwizzle selectors of a T# (0 = 0, 1 = 1, 4..7 = R,G,B,A) after shadPS4's per-format RemapSwizzle.
VkComponentMapping shadps4_image_swizzle(uint8_t data_format, const uint8_t dst_sel[4]);
// AmdGpu::NumBitsPerElement / IsBlockCoded of a data format.
uint32_t shadps4_bits_per_element(uint8_t data_format);
bool shadps4_is_block_coded(uint8_t data_format);
// Number of (data, number) pairs shadPS4 maps (for the progress panel / tests).
uint32_t shadps4_mapped_format_count();
