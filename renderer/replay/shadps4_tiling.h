// C-style bridge to shadPS4's tiling configuration (amdgpu/tiling.{h,cpp}) for me1_replay.cpp.
//
// shadps4/video_core/amdgpu/tiling.cpp and shadps4/video_core/host_shaders/tiling.comp are copied unchanged from
// https://github.com/shadps4-emu/shadPS4 (GPL-2.0-or-later, Copyright 2024-2026 shadPS4 Emulator Project).
// The bridge computes the specialization constants shadPS4's TileManager::GetTilingPipeline passes to tiling.comp.
#pragma once
#include <cstdint>

struct Shadps4TilingParams {
    uint32_t spec[12];      // constant_id 0..11 (only the first 4 are used when !macro)
    uint32_t spec_count;    // 4 (micro) or 12 (macro)
    uint32_t macro;         // IS_MACRO_TILED variant
    uint32_t micro_thickness;
    uint32_t macro_height;  // rows per macro tile (0 when !macro); surface heights are padded to it
    uint32_t macro_pitch;   // pixels per macro tile row (0 when !macro)
    uint32_t linear;        // DisplayLinearAligned/General: no (de)tiling needed
};
// False when the tile mode is unknown to shadPS4 (no assert).
bool shadps4_tiling_params(uint32_t tile_mode, uint32_t num_bits, uint32_t num_samples, Shadps4TilingParams* out);
