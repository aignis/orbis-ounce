// Minimal replacement for shadPS4's video_core/renderer_vulkan/vk_common.h (GPL-2.0-or-later, shadPS4 Emulator Project):
// only what liverpool_to_vk needs - Vulkan-Hpp types without exceptions or dynamic dispatch.
#pragma once
#define VULKAN_HPP_NO_EXCEPTIONS
#define VULKAN_HPP_NO_CONSTRUCTORS
#define VULKAN_HPP_NO_STRUCT_SETTERS
#include <vulkan/vulkan.hpp>
