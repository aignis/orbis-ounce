# Code copied from shadPS4

Files in this directory are copied unchanged from https://github.com/shadps4-emu/shadPS4 (branch `main`, fetched 2026-11-21),
Copyright shadPS4 Emulator Project, **GPL-2.0-or-later**; each keeps its SPDX header. The project is GPL, so they are used as they are.

| file | origin | used by |
|---|---|---|
| `video_core/renderer_vulkan/liverpool_to_vk.{h,cpp}` | `src/video_core/renderer_vulkan/` | `../shadps4_formats.cpp` (GNM data/number format -> VkFormat table, component mapping, sampler/blend/depth enum maps) |
| `common/number_utils.{h,cpp}` | `src/common/` | link dependency of liverpool_to_vk (colour clear values) |
| `video_core/amdgpu/tiling.cpp` | `src/video_core/amdgpu/` | `../shadps4_tiling.cpp` (tile mode -> micro/macro tile parameters; header `tiling.h` is the vendored one) |
| `video_core/host_shaders/tiling.comp` | `src/video_core/host_shaders/` | compiled by `tools/gen_tiling_spv.py` into `../tiling_spv.h`; dispatched by `gpu_tiling_run` in `me1_replay.cpp` (GPU de-tiling of captured textures, modes 0/8/13/14; `--test-gpu-detile`; `ME1_CPU_DETILE=1` forces the CPU path) |
| `common/half.hpp` | https://github.com/ROCm/half (shadPS4's `externals/half`, MIT) | number_utils |

Not from shadPS4 (local shim): `video_core/renderer_vulkan/vk_common.h` (just Vulkan-Hpp without exceptions/dispatch).
The remaining headers (`video_core/amdgpu/*`, `common/assert.h`, `common/types.h`, magic_enum, fmt) come from the vendored recompiler,
`third_party/shadps4_shader`. Build: `scripts/build-me1-replay.ps1` compiles these as C++23 objects and links them into `me1_replay`.
