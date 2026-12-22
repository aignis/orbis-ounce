#pragma once

namespace Vulkan {
class Instance;
class Scheduler;
} // namespace Vulkan

namespace VideoCore {
struct Image;
} // namespace VideoCore

namespace Me1Host {

/// Replaces D32(S8) -> R32 intermediate-buffer copy with a single compute pass.
/// Returns true if the copy was performed, or false to fall back to CopyImageWithBuffer.
bool TryDepthToR32Pass(const Vulkan::Instance& instance, Vulkan::Scheduler& scheduler,
                        VideoCore::Image& src_image, VideoCore::Image& dst_image);

/// Notifies frame/submit boundary to emit periodic [ME1_DEPTH_TO_R32_PASS] telemetry every 600 frames.
void OnDepthToR32Frame();

/// Releases cached Vulkan pipeline and image views before device destruction.
void ShutdownDepthToR32Pass();

} // namespace Me1Host
