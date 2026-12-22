// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "video_core/renderer_vulkan/vk_common.h"

namespace Vulkan {

vk::PipelineCache GetSharedPipelineCache(vk::Device device) noexcept;

} // namespace Vulkan
