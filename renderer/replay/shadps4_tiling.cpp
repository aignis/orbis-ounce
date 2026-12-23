// Bridge to shadPS4's tiling configuration; see shadps4_tiling.h. Logic mirrors TileManager::GetTilingPipeline
// (shadPS4 src/video_core/texture_cache/tile_manager.cpp, GPL-2.0-or-later).
#include "shadps4_tiling.h"

#include <bit>
#include "video_core/amdgpu/tiling.h"

bool shadps4_tiling_params(uint32_t tile_mode_index, uint32_t num_bits, uint32_t num_samples,
                           Shadps4TilingParams* out) {
    using namespace AmdGpu;
    switch (tile_mode_index) {   // the TileMode values shadPS4 defines
    case 0: case 1: case 2: case 3: case 4: case 5: case 6: case 7: case 8: case 9: case 10: case 11:
    case 12: case 13: case 14: case 15: case 16: case 17: case 18: case 19: case 20: case 21: case 22:
    case 23: case 24: case 25: case 26: case 27: case 28: case 29: case 30: case 31: break;
    default: return false;
    }
    const auto tile_mode = static_cast<TileMode>(tile_mode_index);
    const auto array_mode = GetArrayMode(tile_mode);
    *out = {};
    out->linear = array_mode == ArrayMode::ArrayLinearAligned || array_mode == ArrayMode::ArrayLinearGeneral;
    const auto micro = GetMicroTileMode(tile_mode);
    out->macro = IsMacroTiled(array_mode);
    out->micro_thickness = GetMicroTileThickness(array_mode);
    out->spec[0] = num_samples;
    out->spec[1] = static_cast<uint32_t>(micro);
    out->spec[2] = out->micro_thickness;
    out->spec[3] = 0;   // IS_TILER, filled by the caller
    out->spec_count = 4;
    if (out->macro) {
        const auto macro_mode = CalculateMacrotileMode(tile_mode, num_bits, num_samples);
        out->spec[4] = static_cast<uint32_t>(array_mode);
        out->spec[5] = static_cast<uint32_t>(GetPipeConfig(tile_mode));
        out->spec[6] = GetBankWidth(macro_mode);
        out->spec[7] = GetBankHeight(macro_mode);
        out->spec[8] = GetNumBanks(macro_mode);
        out->spec[9] = std::bit_width(out->spec[8]) - 1;
        out->spec[10] = CalculateTileSplit(tile_mode, array_mode, micro, num_bits);
        out->spec[11] = GetMacrotileAspect(macro_mode);
        out->spec_count = 12;
        const uint32_t pipes = GetPipeCount(GetPipeConfig(tile_mode));
        out->macro_pitch = 8 * out->spec[6] * pipes * out->spec[11];
        out->macro_height = 8 * out->spec[7] * out->spec[8] / out->spec[11];
    }
    return true;
}
