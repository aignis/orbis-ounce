#include "me1_system_settings_table.h"
#include "../../renderer/base133/layers/01/switch_icons_data.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>
#include <sys/stat.h>
#include <unordered_map>

#ifdef __SWITCH__
#include <switch.h>
#endif

extern "C" {
#ifdef __SWITCH__
extern uint8_t* guest;
#else
__attribute__((weak)) uint8_t* guest = nullptr;
#endif
__attribute__((weak)) int lift_scene_loaded_world_package(char* out, size_t out_cap);
__attribute__((weak)) void ue3_bp_shadow_set_dyn_mask(uint32_t mask);
__attribute__((weak)) void ue3_native_depth_set_bias(float constant, float slope);
__attribute__((weak)) void lift_overlay_set_fps_limit(unsigned fps);
__attribute__((weak)) void lift_session_log_line(const char* line);
}

namespace tune_menu {
namespace {

constexpr uint64_t kGuestArenaSize = 3584ull * 1024ull * 1024ull;

struct Me1SettingSpec {
    const char* key;
    const char* section_id;
    const char* label;
    const char* description;
    uint32_t offset;
    SettingKind kind;
    bool is_sweep_key;
    bool visible;
    bool orig_b;
    bool perf_b;
    bool port_b;
    int32_t orig_i;
    int32_t perf_i;
    int32_t port_i;
    float orig_f;
    float perf_f;
    float port_f;
    float f_min;
    float f_max;
    float f_step;
    std::array<int32_t, 4> enum_vals;
    std::array<const char*, 4> enum_labels;
    size_t enum_count;
};

constexpr Me1SettingSpec make_bool(const char* key, const char* sec, const char* label,
                                   const char* desc, uint32_t off, bool orig, bool perf,
                                   bool port, bool sweep = false, bool visible = true) {
    return {key, sec, label, desc, off, SettingKind::Bool, sweep, visible,
            orig, perf, port, 0, 0, 0, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, {}, {}, 0};
}

constexpr Me1SettingSpec make_enum(const char* key, const char* sec, const char* label,
                                   const char* desc, uint32_t off, int32_t orig, int32_t perf,
                                   int32_t port, std::array<int32_t, 4> vals,
                                   std::array<const char*, 4> labels, size_t count,
                                   bool sweep = false, bool visible = true) {
    return {key, sec, label, desc, off, SettingKind::Enum, sweep, visible,
            false, false, false, orig, perf, port, 0.f, 0.f, 0.f, 0.f, 0.f, 0.f, vals, labels, count};
}

constexpr Me1SettingSpec make_float(const char* key, const char* sec, const char* label,
                                    const char* desc, uint32_t off, float orig, float perf,
                                    float port, float mn, float mx, float step,
                                    bool sweep = false, bool visible = true) {
    return {key, sec, label, desc, off, SettingKind::Float, sweep, visible,
            false, false, false, 0, 0, 0, orig, perf, port, mn, mx, step, {}, {}, 0};
}

const std::array<Me1SettingSpec, 36> kMe1Settings = {{
    // Sombras (4 visibles + 3 ocultos)
    make_bool("DynamicShadows", "sombras", "Dynamic shadows",
              "Real-time shadows for characters and objects", 0x3e4u, true, true, true, true, true),
    make_bool("LightEnvironmentShadows", "sombras", "Ambient shadows",
              "Soft shadows cast by environment lighting", 0x3e8u, true, false, true, true, true),
    make_enum("MaxShadowResolution", "sombras", "Shadow quality",
              "Shadow map resolution; lowering to 512 saves GPU time", 0x3f8u, 1280, 512, 512,
              {{256, 512, 1024, 1280}}, {{"256", "512", "1024", "1280"}}, 4, true, true),
    make_enum("ShadowFilterQualityBias", "sombras", "ShadowFilterBias",
              "PCF shadow filter quality bias", 0x3ecu, 0, -1, 0,
              {{-1, 0, 1, 0}}, {{"-1", "0", "1", ""}}, 3, false, false),
    make_bool("bAllowWholeSceneDominantShadows", "sombras", "Distant shadows",
              "Long-range directional shadows (high outdoor cost)", 0x41cu, true, false, false, true, true),
    make_float("ShadowTexelsPerPixel", "sombras", "ShadowTexel/Px",
               "Shadow texel density per pixel", 0x400u, 1.27f, 0.50f, 1.00f, 0.50f, 2.00f, 0.10f, false, false),
    make_enum("ShadowFadeResolution", "sombras", "ShadowFadeRes",
              "Minimum size in px before shadow fade-out", 0x428u, 128, 256, 128,
              {{32, 64, 128, 256}}, {{"32", "64", "128", "256"}}, 4, false, false),

    // Scene (5 visible + 7 hidden)
    make_enum("DetailMode", "escena", "Scene detail",
              "UE3 geometric detail and world effects level", 0x00u, 2, 1, 1,
              {{0, 1, 2, 0}}, {{"Low", "Med", "High", ""}}, 3, true, true),
    make_bool("DynamicLights", "escena", "DynamicLights",
              "Per-scene dynamic lights (always enabled)", 0x1cu, true, true, true, false, false),
    make_bool("StaticDecals", "escena", "StaticDecals",
              "Static world decals", 0x0cu, true, false, true, false, false),
    make_bool("DynamicDecals", "escena", "DynamicDecals",
              "Dynamic impact decals", 0x10u, true, false, true, false, false),
    make_float("DecalCullDistanceScale", "escena", "DecalCullScale",
               "Decal cull distance scale", 0x18u, 1.0f, 0.25f, 0.75f, 0.25f, 1.50f, 0.25f, false, false),
    make_float("FoliageDrawRadiusMultiplier", "escena", "Foliage distance",
               "Draw distance for outdoor grass and foliage", 0x3acu, 1.0f, 0.50f, 0.75f, 0.25f, 1.50f, 0.25f, false, true),
    make_bool("SpeedTreeLeaves", "escena", "SpeedTreeLeaves",
              "SpeedTree leaf rendering", 0x04u, true, true, true, false, false),
    make_enum("ParticleLODBias", "escena", "Particle quality",
              "Sparks, smoke, and explosion detail (0=max, 3=min)", 0x6cu, 0, 2, 1,
              {{0, 1, 2, 3}}, {{"High", "Med", "Low", "Min"}}, 4, false, true),
    make_bool("DropParticleDistortion", "escena", "DropPartDistort",
              "Skip particle distortion pass", 0x54u, false, true, false, false, false),
    make_bool("FogVolumes", "efectos", "Volumetric fog",
              "Atmospheric fog and smoke layers in the scene", 0x5cu, true, false, true, true, true),
    make_float("NumFracturedPartsScale", "escena", "FracturedScale",
               "Fractured debris scale", 0x440u, 1.0f, 0.0f, 1.0f, 0.0f, 1.0f, 0.25f, false, false),

    // Effects (5 visible + 3 hidden; + FogVolumes = 6 visible)
    make_bool("Bloom", "efectos", "Bloom",
              "Light glow halo", 0x40u, true, true, true, true, true),
    make_bool("DepthOfField", "efectos", "Depth of field",
              "Cinematic background blur in cutscenes and dialog", 0x38u, true, false, false, true, true),
    make_bool("MotionBlur", "efectos", "Motion blur",
              "Camera and movement blur trail", 0x2cu, true, false, false, true, true),
    make_bool("LensFlares", "efectos", "LensFlares",
              "Lens flares", 0x58u, true, false, true, false, false),
    make_bool("bAllowLightShafts", "efectos", "Light shafts",
              "Volumetric sun and lamp beams across the scene", 0x48u, true, false, true, false, true),
    make_bool("Distortion", "efectos", "Distortion",
              "Post-process refraction and distortion", 0x4cu, true, false, true, false, false),
    make_bool("AllowRadialBlur", "efectos", "RadialBlur",
              "Radial camera blur", 0x74u, true, false, true, false, false),
    make_bool("FilmGrain", "efectos", "Film grain",
              "Cinematic film grain overlay across the image", 0x78u, true, false, false, false, true),

    // Models/textures (in Scene tab)
    make_enum("SkeletalMeshLODBias", "escena", "Model detail",
              "Character and enemy mesh detail (0=max, 3=min)", 0x68u, 0, 1, 0,
              {{0, 1, 2, 3}}, {{"High", "Med", "Low", "Min"}}, 4, false, true),
    make_enum("MaxAnisotropy", "escena", "Texture filter",
              "Sharpness of floors and walls at oblique angles", 0x3a0u, 2, 1, 2,
              {{1, 2, 4, 8}}, {{"1x", "2x", "4x", "8x"}}, 4, true, true),
    make_bool("OnlyStreamInTextures", "escena", "OnlyStreamInTex",
              "Restrict texture streaming", 0x39cu, false, false, false, false, false),

    // Display (3 visible + 4 hidden; + sw2.fps_limit = 4 visible)
    make_bool("AntiAliasing", "pantalla", "Anti-aliasing",
              "Smooths jagged edges at a moderate GPU cost", 0xa4u, true, false, true, true, true),
    make_enum("MaxMultisamples", "pantalla", "MaxMultisamples",
              "Max MSAA samples", 0x3e0u, 1, 1, 1,
              {{1, 2, 4, 0}}, {{"1", "2", "4", ""}}, 3, false, false),
    make_bool("DynResEnabled", "pantalla", "DynResEnabled",
              "Dynamic resolution enabled", 0x588u, true, true, true, false, false),
    make_bool("DynResUseFixedScale", "pantalla", "Fixed scale",
              "ON=lock to chosen percent; OFF=automatic (50-100%)", 0x57cu, false, true, true, true, true),
    make_float("DynResFixedPct", "pantalla", "Resolution %",
               "Fixed internal percent (50%=540p, 67%=720p, 100%=1080p)", 0x580u, 100.0f, 66.66f, 66.66f, 50.0f, 100.0f, 8.33f, true, true),
    make_float("DynResMaxPct", "pantalla", "DynResMaxPct",
               "Dynamic resolution max percent", 0x568u, 100.0f, 100.0f, 100.0f, 50.0f, 100.0f, 5.0f, false, false),
    make_float("DynResMaxPctQuality", "pantalla", "DynResMaxPctQual",
               "Dynamic resolution max quality percent", 0x560u, 100.0f, 100.0f, 100.0f, 50.0f, 100.0f, 5.0f, false, false),
}};

struct PendingWrite {
    std::string key;
    uint32_t offset = 0;
    SettingValue value;
};

struct AppliedRecord {
    uint64_t pub_seq = 0;
    uint64_t generation = 0;
};

struct DynResRuntimeState {
    bool use_fixed = false;
    int32_t fps_limit = 0;
    bool has_file_target_ms = false;
    float file_target_ms = 33.333f;
    float cur_min_pct = kDynResDefaultCurMinPct;
    float max_pct = kDynResHardMaxPct;
    bool has_wait_frames = false;
    int32_t wait_frames = 8;
    bool has_hysteresis_pct = false;
    float hysteresis_pct = 2.0f;
    bool ema_init = false;
    double ema_ms = 0.0;
    double sec_per_cycle_override = 0.0;
    uint64_t feed_ticks = 0;
    uint64_t resync_count = 0;
    uint32_t last_cycles = 0;
};

struct QueueState {
    std::mutex mu;
    std::vector<PendingWrite> pending;
    std::unordered_map<std::string, AppliedRecord> applied;
    uint64_t generation = 0;
    uint8_t* guest_override = nullptr;
    size_t guest_override_size = 0;
    DynResRuntimeState dynres;
};

float compute_dynres_target_ms_locked(const DynResRuntimeState& dr) {
    if (dr.has_file_target_ms) {
        return std::clamp(dr.file_target_ms, 8.0f, 100.0f);
    }
    switch (dr.fps_limit) {
        case 60: return 16.667f;
        case 40: return 25.0f;
        case 30: return 33.333f;
        default: return 33.333f; // Docked Original (eff 0.9x = 30.0ms)
    }
}

void enqueue_raw_locked(QueueState& qs, const char* rkey, uint32_t roff, const SettingValue& rval) {
    for (auto& item : qs.pending) {
        if (item.key == rkey) {
            item.offset = roff;
            item.value = rval;
            return;
        }
    }
    qs.pending.push_back(PendingWrite{rkey, roff, rval});
}

void enqueue_dynres_auto_params_locked(QueueState& qs) {
    const float cur_min = std::clamp(qs.dynres.cur_min_pct, kDynResDefaultCurMinPct, kDynResHardMaxPct);
    const float max_pct = std::clamp(qs.dynres.max_pct, cur_min, kDynResHardMaxPct);
    const float target_ms = compute_dynres_target_ms_locked(qs.dynres);
    enqueue_raw_locked(qs, "_DynResCurMinPct", kDynResCurMinPctOffset, SettingValue::make_float(cur_min));
    enqueue_raw_locked(qs, "_DynResCurMaxPct", kDynResCurMaxPctOffset, SettingValue::make_float(max_pct));
    enqueue_raw_locked(qs, "_DynResMinPctPerf", kDynResMinPctPerfOffset, SettingValue::make_float(cur_min));
    enqueue_raw_locked(qs, "_DynResMaxPctPerf", kDynResMaxPctPerfOffset, SettingValue::make_float(max_pct));
    enqueue_raw_locked(qs, "_DynResMinPctQual", kDynResMinPctQualOffset, SettingValue::make_float(cur_min));
    enqueue_raw_locked(qs, "_DynResMaxPctQual", kDynResMaxPctQualOffset, SettingValue::make_float(max_pct));
    enqueue_raw_locked(qs, "_DynResTargetMs", kDynResTargetMsOffset, SettingValue::make_float(target_ms));
    if (qs.dynres.has_wait_frames) {
        enqueue_raw_locked(qs, "_DynResWaitFrames", kDynResWaitFramesOffset,
                           SettingValue::make_enum(std::clamp(qs.dynres.wait_frames, 1, 60)));
    }
    if (qs.dynres.has_hysteresis_pct) {
        enqueue_raw_locked(qs, "_DynResHysteresisPct", kDynResHysteresisPctOffset,
                           SettingValue::make_float(std::clamp(qs.dynres.hysteresis_pct, 0.5f, 10.0f)));
    }
}

QueueState& queue_state() {
    static QueueState s;
    return s;
}

const Me1SettingSpec* find_spec(const std::string& key) {
    for (const auto& s : kMe1Settings) {
        if (key == s.key) {
            return &s;
        }
    }
    return nullptr;
}

bool values_close(const SettingValue& a, const SettingValue& b) {
    if (a.kind != b.kind) {
        return false;
    }
    switch (a.kind) {
        case SettingKind::Bool: return a.b == b.b;
        case SettingKind::Enum: return a.i == b.i;
        case SettingKind::Float: return std::fabs(a.f - b.f) <= 1e-4f;
    }
    return false;
}

std::string format_value_text(const SettingValue& v) {
    switch (v.kind) {
        case SettingKind::Bool: return v.b ? "true" : "false";
        case SettingKind::Enum: return std::to_string(v.i);
        case SettingKind::Float: {
            char buf[32]{};
            std::snprintf(buf, sizeof(buf), "%.4g", static_cast<double>(v.f));
            return buf;
        }
    }
    return {};
}

// Guest RAM safety check matching lift_scene_read_guest (Perm_R for read, Perm_RW for write).
bool guest_access(uint64_t at, void* buf, size_t n, bool write) {
    QueueState& qs = queue_state();
    if (qs.guest_override != nullptr) {
        if (at < kFSystemSettingsDataAddr) {
            return false;
        }
        const uint64_t rel = at - kFSystemSettingsDataAddr;
        if (rel >= qs.guest_override_size || n > qs.guest_override_size - rel) {
            return false;
        }
        if (write) {
            std::memcpy(qs.guest_override + rel, buf, n);
        } else {
            std::memcpy(buf, qs.guest_override + rel, n);
        }
        return true;
    }

    if (!guest || !at || at >= kGuestArenaSize || n > kGuestArenaSize - at) {
        return false;
    }
    uintptr_t p = reinterpret_cast<uintptr_t>(guest) + static_cast<uintptr_t>(at);
    if (p < reinterpret_cast<uintptr_t>(guest)) {
        return false;
    }

#ifdef __SWITCH__
    unsigned regions = 0;
    auto* bytes = static_cast<unsigned char*>(buf);
    uintptr_t probe = p;
    size_t left = n;
    while (left > 0) {
        MemoryInfo mi{};
        u32 page = 0;
        if (++regions > 4 || R_FAILED(svcQueryMemory(&mi, &page, probe))) {
            return false;
        }
        const u32 need_perm = write ? (Perm_R | Perm_W) : Perm_R;
        if ((mi.perm & need_perm) != need_perm || mi.addr > probe || mi.size <= probe - mi.addr) {
            return false;
        }
        const uint64_t avail = mi.size - (probe - mi.addr);
        const size_t step = avail < left ? static_cast<size_t>(avail) : left;
        if (write) {
            std::memcpy(reinterpret_cast<void*>(probe), bytes, step);
        } else {
            std::memcpy(bytes, reinterpret_cast<const void*>(probe), step);
        }
        bytes += step;
        probe += step;
        left -= step;
    }
    return true;
#else
    if (write) {
        std::memcpy(reinterpret_cast<void*>(p), buf, n);
    } else {
        std::memcpy(buf, reinterpret_cast<const void*>(p), n);
    }
    return true;
#endif
}

bool check_guest_range_writable(uint64_t at, size_t n) {
    QueueState& qs = queue_state();
    if (qs.guest_override != nullptr) {
        if (at < kFSystemSettingsDataAddr) {
            return false;
        }
        const uint64_t rel = at - kFSystemSettingsDataAddr;
        return rel < qs.guest_override_size && n <= qs.guest_override_size - rel;
    }
    if (!guest || !at || at >= kGuestArenaSize || n > kGuestArenaSize - at) {
        return false;
    }
    uintptr_t p = reinterpret_cast<uintptr_t>(guest) + static_cast<uintptr_t>(at);
    if (p < reinterpret_cast<uintptr_t>(guest)) {
        return false;
    }
#ifdef __SWITCH__
    unsigned regions = 0;
    size_t left = n;
    while (left > 0) {
        MemoryInfo mi{};
        u32 page = 0;
        if (++regions > 4 || R_FAILED(svcQueryMemory(&mi, &page, p))) {
            return false;
        }
        const u32 need_perm = Perm_R | Perm_W;
        if ((mi.perm & need_perm) != need_perm || mi.addr > p || mi.size <= p - mi.addr) {
            return false;
        }
        const uint64_t avail = mi.size - (p - mi.addr);
        const size_t step = avail < left ? static_cast<size_t>(avail) : left;
        p += step;
        left -= step;
    }
#endif
    return true;
}

bool write_setting_guest(uint32_t offset, const SettingValue& val) {
    uint32_t raw = 0;
    switch (val.kind) {
        case SettingKind::Bool: raw = val.b ? 1u : 0u; break;
        case SettingKind::Enum: std::memcpy(&raw, &val.i, 4); break;
        case SettingKind::Float: std::memcpy(&raw, &val.f, 4); break;
    }
    return guest_access(kFSystemSettingsDataAddr + offset, &raw, sizeof(raw), true);
}

bool file_exists(const std::string& path) {
    if (path.empty()) {
        return false;
    }
    std::FILE* fp = std::fopen(path.c_str(), "rb");
    if (!fp) {
        return false;
    }
    std::fclose(fp);
    return true;
}

void ensure_parent_dir(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    if (slash == std::string::npos || slash == 0) {
        return;
    }
    std::string dir = path.substr(0, slash);
    size_t start = 0;
    if (dir.rfind("sdmc:/", 0) == 0) {
        start = 6;
    } else if (!dir.empty() && dir[0] == '/') {
        start = 1;
    }
    for (size_t i = start; i <= dir.size(); ++i) {
        if (i == dir.size() || dir[i] == '/') {
            const std::string sub = dir.substr(0, i);
            if (!sub.empty() && sub != "sdmc:") {
                ::mkdir(sub.c_str(), 0755);
            }
        }
    }
}

bool write_file_atomic_local(const std::string& path, const std::string& content) {
    if (path.empty()) {
        return false;
    }
    ensure_parent_dir(path);
    const std::string tmp = path + ".tmp";
    std::FILE* fp = std::fopen(tmp.c_str(), "wb");
    if (!fp) {
        return false;
    }
    bool ok = true;
    if (!content.empty()) {
        ok = (std::fwrite(content.data(), 1, content.size(), fp) == content.size());
    }
    if (ok && std::fflush(fp) != 0) {
        ok = false;
    }
    if (std::fclose(fp) != 0) {
        ok = false;
    }
    if (!ok) {
        std::remove(tmp.c_str());
        return false;
    }
    if (std::rename(tmp.c_str(), path.c_str()) != 0) {
        std::remove(path.c_str());
        if (std::rename(tmp.c_str(), path.c_str()) != 0) {
            std::remove(tmp.c_str());
            return false;
        }
    }
    return true;
}

bool is_gameplay_scene_ready() {
    if (!lift_scene_loaded_world_package) {
        return true;
    }
    char pkg[128] = {0};
    if (!lift_scene_loaded_world_package(pkg, sizeof(pkg)) || pkg[0] == '\0') {
        return false;
    }
    std::string low(pkg);
    for (char& ch : low) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return low.find("entrymenu") == std::string::npos;
}

std::vector<const Me1SettingSpec*> sweep_candidates() {
    std::vector<const Me1SettingSpec*> out;
    for (const auto& s : kMe1Settings) {
        if (s.is_sweep_key) {
            out.push_back(&s);
        }
    }
    return out;
}

SettingValue spec_perf_value(const Me1SettingSpec& s) {
    switch (s.kind) {
        case SettingKind::Bool: return SettingValue::make_bool(s.perf_b);
        case SettingKind::Enum: return SettingValue::make_enum(s.perf_i);
        case SettingKind::Float: return SettingValue::make_float(s.perf_f);
    }
    return SettingValue{};
}

}  // namespace

const char* me1_default_hot_cfg_path() {
#ifdef __SWITCH__
    return "sdmc:/me1/tune-hot.cfg";
#else
    return "/me1/tune-hot.cfg";
#endif
}

const char* me1_default_sweep_flag_path() {
#ifdef __SWITCH__
    return "sdmc:/switch/tanda/tune-sweep.flag";
#else
    return "/switch/tanda/tune-sweep.flag";
#endif
}

const char* me1_default_sweep_output_path() {
#ifdef __SWITCH__
    return "sdmc:/me1/tune-sweep.txt";
#else
    return "/me1/tune-sweep.txt";
#endif
}

const char* me1_default_dynres_cfg_path() {
#ifdef __SWITCH__
    return "sdmc:/me1/tune-dynres.cfg";
#else
    return "/me1/tune-dynres.cfg";
#endif
}

const char* me1_default_lang_cfg_path() {
#ifdef __SWITCH__
    return "sdmc:/me1/lang.cfg";
#else
    return "/me1/lang.cfg";
#endif
}

namespace {

int g_system_lang_test_override = -1;
int g_manual_lang_orbis_override = -1; // -1 = follow system / cfg

int parse_lang_code_to_orbis(const char* raw) {
    if (!raw) return -1;
    std::string s(raw);
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n')) s.erase(s.begin());
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n')) s.pop_back();
    for (char& ch : s) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (s.empty() || s == "auto") return -1;
    if (s == "es" || s == "es-es" || s == "3") return 3;
    if (s == "es-419" || s == "es-la" || s == "20") return 20;
    if (s == "en" || s == "en-us" || s == "1") return 1;
    if (s == "en-gb" || s == "18") return 18;
    if (s == "fr" || s == "fr-ca" || s == "2") return 2;
    if (s == "de" || s == "4") return 4;
    if (s == "it" || s == "5") return 5;
    if (s == "nl" || s == "6") return 6;
    if (s == "pt" || s == "7") return 7;
    if (s == "pt-br" || s == "17") return 17;
    if (s == "ru" || s == "8") return 8;
    if (s == "ko" || s == "9") return 9;
    if (s == "zh-hant" || s == "10") return 10;
    if (s == "zh-hans" || s == "11") return 11;
    if (s == "pl" || s == "16") return 16;
    if (s == "ja" || s == "0") return 0;
    return -1;
}

const char* orbis_lang_to_cfg_str(int orbis_lang) {
    switch (orbis_lang) {
        case 1: return "en\n";
        case 2: return "fr\n";
        case 3: return "es\n";
        case 20: return "es-419\n";
        default: return "auto\n";
    }
}

int detect_switch_system_lang_orbis() {
    if (g_system_lang_test_override >= 0) {
        return g_system_lang_test_override;
    }
#ifdef __SWITCH__
    if (R_SUCCEEDED(setInitialize())) {
        u64 lang_code = 0;
        const Result rc = setGetSystemLanguage(&lang_code);
        setExit();
        if (R_SUCCEEDED(rc)) {
            char code[9]{};
            std::memcpy(code, &lang_code, 8);
            const int mapped = parse_lang_code_to_orbis(code);
            if (mapped >= 0) return mapped;
            if (std::strncmp(code, "es", 2) == 0) return 3;
            if (std::strncmp(code, "en", 2) == 0) return 1;
            if (std::strncmp(code, "fr", 2) == 0) return 2;
            if (std::strncmp(code, "de", 2) == 0) return 4;
            if (std::strncmp(code, "it", 2) == 0) return 5;
            if (std::strncmp(code, "pt", 2) == 0) return 7;
            if (std::strncmp(code, "ja", 2) == 0) return 0;
            if (std::strncmp(code, "ko", 2) == 0) return 9;
            if (std::strncmp(code, "ru", 2) == 0) return 8;
            if (std::strncmp(code, "pl", 2) == 0) return 16;
            if (std::strncmp(code, "nl", 2) == 0) return 6;
            if (std::strncmp(code, "zh", 2) == 0) return 11;
        }
    }
#endif
    return 1; // English US default
}

}  // namespace

void me1_set_system_lang_override_for_test(int orbis_lang) {
    g_system_lang_test_override = orbis_lang;
}

int me1_resolve_lang_orbis(const std::string& cfg_path) {
    const std::string target = cfg_path.empty() ? std::string(me1_default_lang_cfg_path()) : cfg_path;
    if (std::FILE* fp = std::fopen(target.c_str(), "rb")) {
        char buf[64]{};
        const size_t n = std::fread(buf, 1, sizeof(buf) - 1, fp);
        std::fclose(fp);
        buf[n] = '\0';
        const int parsed = parse_lang_code_to_orbis(buf);
        if (parsed >= 0) {
            return parsed;
        }
    }
    return detect_switch_system_lang_orbis();
}

uint8_t me1_effective_ui_lang_is_es() {
    const int eff = (g_manual_lang_orbis_override >= 0)
                        ? g_manual_lang_orbis_override
                        : me1_resolve_lang_orbis();
    return (eff == 3 || eff == 20) ? 1u : 0u;
}

extern "C" int me1_get_system_lang_orbis(void) {
    return me1_resolve_lang_orbis();
}

extern "C" bool o2o_replace_texture_in_place(uint8_t* guest_px, uint32_t w, uint32_t h, uint32_t mip0_bytes) {
    return Me1SwitchIcons::MaybeReplaceInPlace(guest_px, w, h, mip0_bytes);
}

void me1_localize_ui_text(bool es, const char* key,
                          char* label, size_t label_cap,
                          char* desc, size_t desc_cap,
                          char enum_labels[][24], int32_t enum_count) {
    if (!es || !key) return;
    struct LocEntry { const char* key; const char* label; const char* desc; };
    static constexpr LocEntry kEs[] = {
        {"sw2.fps_limit", "Limite FPS", "Limita FPS para fluidez y bateria (40 ideal 120Hz VRR)"},
        {"sw2.language", "Idioma juego", "Auto sigue el idioma de la Switch (requiere reiniciar)"},
        {"DynamicShadows", "Sombras dinamicas", "Activa sombras en tiempo real para personajes y objetos"},
        {"LightEnvironmentShadows", "Sombras entorno", "Sombras suaves proyectadas por la luz ambiental"},
        {"MaxShadowResolution", "Calidad sombras", "Resolucion de sombras; bajar a 512 ahorra bastante GPU"},
        {"bAllowWholeSceneDominantShadows", "Sombras lejanas", "Sombras direccionales de larga distancia (alto coste exterior)"},
        {"DetailMode", "Detalle escena", "Nivel de detalle geometrico y efectos del motor UE3"},
        {"FoliageDrawRadiusMultiplier", "Distancia hierba", "Distancia a la que se dibuja la vegetacion en exteriores"},
        {"ParticleLODBias", "Calidad particulas", "Detalle de chispas, humo y explosiones (0=maximo, 3=minimo)"},
        {"FogVolumes", "Niebla volumetrica", "Capas atmosfericas de niebla y humo en escena"},
        {"Bloom", "Bloom", "Halo luminoso"},
        {"DepthOfField", "Profundidad campo", "Desenfoque cinematografico del fondo en dialogos y escenas"},
        {"MotionBlur", "Desenfoque mov.", "Estela de desenfoque al girar la camara o moverse rapido"},
        {"bAllowLightShafts", "Rayos de luz", "Haces volumetricos de sol y focos atravesando el escenario"},
        {"FilmGrain", "Grano filmico", "Filtro de grano cinematografico sobre toda la pantalla"},
        {"SkeletalMeshLODBias", "Detalle modelos", "Nivel de detalle de personajes y enemigos (0=maximo, 3=minimo)"},
        {"MaxAnisotropy", "Filtro texturas", "Nitidez de suelos y paredes vistos en angulo oblicuo"},
        {"AntiAliasing", "Antialiasing", "Suaviza bordes dentados con un coste moderado de GPU"},
        {"DynResUseFixedScale", "Escala fija", "ON=fija al porcentaje elegido; OFF=automatica (50-100%)"},
        {"DynResFixedPct", "Resolucion %", "Porcentaje interno fijo (50%=540p, 67%=720p, 100%=1080p)"},
    };
    for (const auto& e : kEs) {
        if (std::strcmp(key, e.key) == 0) {
            if (label && label_cap) std::snprintf(label, label_cap, "%s", e.label);
            if (desc && desc_cap) std::snprintf(desc, desc_cap, "%s", e.desc);
            break;
        }
    }
    if (enum_labels && enum_count > 0) {
        if (std::strcmp(key, "DetailMode") == 0 && enum_count >= 3) {
            std::snprintf(enum_labels[0], 24, "Bajo");
            std::snprintf(enum_labels[1], 24, "Medio");
            std::snprintf(enum_labels[2], 24, "Alto");
        } else if ((std::strcmp(key, "ParticleLODBias") == 0 || std::strcmp(key, "SkeletalMeshLODBias") == 0) && enum_count >= 4) {
            std::snprintf(enum_labels[0], 24, "Alto");
            std::snprintf(enum_labels[1], 24, "Med");
            std::snprintf(enum_labels[2], 24, "Bajo");
            std::snprintf(enum_labels[3], 24, "Min");
        }
    }
}

bool me1_load_dynres_config(const std::string& path) {
    const std::string target = path.empty() ? std::string(me1_default_dynres_cfg_path()) : path;
    std::FILE* fp = std::fopen(target.c_str(), "rb");
    if (!fp) {
        return false;
    }
    bool has_target = false;
    float target_ms = 33.333f;
    float min_eff = kDynResHardMinEffPct;
    float max_pct = kDynResHardMaxPct;
    bool has_wait = false;
    int32_t wait_frames = 8;
    bool has_hyst = false;
    float hyst_pct = 2.0f;
    char line[160]{};
    while (std::fgets(line, sizeof(line), fp)) {
        char* p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (*p == '\0' || *p == '#' || *p == '\r' || *p == '\n') continue;
        char* eq = std::strchr(p, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k_end = eq;
        while (k_end > p && (k_end[-1] == ' ' || k_end[-1] == '\t')) *--k_end = '\0';
        char* val = eq + 1;
        while (*val == ' ' || *val == '\t') ++val;
        if (std::strcmp(p, "target_ms") == 0) {
            float v = static_cast<float>(std::strtod(val, nullptr));
            if (std::isfinite(v) && v > 0.0f) {
                target_ms = std::clamp(v, 8.0f, 100.0f);
                has_target = true;
            }
        } else if (std::strcmp(p, "target_fps") == 0) {
            float fps = static_cast<float>(std::strtod(val, nullptr));
            if (std::isfinite(fps) && fps >= 10.0f && fps <= 120.0f) {
                target_ms = std::clamp(1000.0f / fps, 8.0f, 100.0f);
                has_target = true;
            }
        } else if (std::strcmp(p, "min_pct") == 0) {
            float v = static_cast<float>(std::strtod(val, nullptr));
            if (std::isfinite(v)) {
                min_eff = std::clamp(v, kDynResHardMinEffPct, kDynResHardMaxPct);
            }
        } else if (std::strcmp(p, "max_pct") == 0) {
            float v = static_cast<float>(std::strtod(val, nullptr));
            if (std::isfinite(v)) {
                max_pct = std::clamp(v, kDynResHardMinEffPct, kDynResHardMaxPct);
            }
        } else if (std::strcmp(p, "wait_frames") == 0) {
            wait_frames = std::clamp<int32_t>(static_cast<int32_t>(std::strtol(val, nullptr, 10)), 1, 60);
            has_wait = true;
        } else if (std::strcmp(p, "hysteresis_pct") == 0) {
            float v = static_cast<float>(std::strtod(val, nullptr));
            if (std::isfinite(v)) {
                hyst_pct = std::clamp(v, 0.5f, 10.0f);
                has_hyst = true;
            }
        }
    }
    std::fclose(fp);
    const float clamped_max = std::clamp(max_pct, min_eff, kDynResHardMaxPct);
    const float cur_min = std::clamp(min_eff / 0.9f, kDynResDefaultCurMinPct, clamped_max);
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    qs.dynres.has_file_target_ms = has_target;
    if (has_target) qs.dynres.file_target_ms = target_ms;
    qs.dynres.cur_min_pct = cur_min;
    qs.dynres.max_pct = clamped_max;
    qs.dynres.has_wait_frames = has_wait;
    qs.dynres.wait_frames = wait_frames;
    qs.dynres.has_hysteresis_pct = has_hyst;
    qs.dynres.hysteresis_pct = hyst_pct;
    return true;
}

size_t me1_system_settings_count() {
    return kMe1Settings.size();
}

void me1_register_system_settings(TuneMenuCore& core) {
    core.add_section({"pantalla", "Display"});
    core.add_section({"sombras", "Shadows"});
    core.add_section({"efectos", "Effects"});
    core.add_section({"escena", "Scene"});

    // FPS limit (reuses existing lift_overlay per-flip frame pacer).
    {
        SettingDesc d;
        d.key = "sw2.fps_limit";
        d.section_id = "pantalla";
        d.label = "FPS limit";
        d.description = "Caps FPS for smoother pacing and battery life (40 ideal for 120Hz VRR)";
        d.kind = SettingKind::Enum;
        d.hot_apply = true;
        d.original_value = SettingValue::make_enum(0);
        d.performance_value = SettingValue::make_enum(0);
        d.portable_value = SettingValue::make_enum(40);
        d.has_portable_value = true;
        d.enum_options = {{0, "Off"}, {60, "60"}, {40, "40"}, {30, "30"}};
        d.current_value = d.original_value;
        core.add_setting(d);
    }

    // Game language (Auto follows Switch 2 system language; saved to /me1/lang.cfg).
    {
        SettingDesc d;
        d.key = "sw2.language";
        d.section_id = "pantalla";
        d.label = "Game language";
        d.description = "Auto follows Switch language (restart to apply to game)";
        d.kind = SettingKind::Enum;
        d.hot_apply = false;
        d.original_value = SettingValue::make_enum(-1);
        d.performance_value = SettingValue::make_enum(-1);
        d.portable_value = SettingValue::make_enum(-1);
        d.has_portable_value = false;
        d.enum_options = {{-1, "Auto"}, {1, "EN"}, {3, "ES"}, {2, "FR"}};
        d.current_value = d.original_value;
        core.add_setting(d);
    }

    for (const auto& sp : kMe1Settings) {
        if (!sp.visible) {
            continue;
        }
        SettingDesc d;
        d.key = sp.key;
        d.section_id = sp.section_id;
        d.label = sp.label;
        d.description = sp.description;
        d.kind = sp.kind;
        d.hot_apply = true;
        d.has_portable_value = true;

        switch (sp.kind) {
            case SettingKind::Bool:
                d.original_value = SettingValue::make_bool(sp.orig_b);
                d.performance_value = SettingValue::make_bool(sp.perf_b);
                d.portable_value = SettingValue::make_bool(sp.port_b);
                break;
            case SettingKind::Enum:
                d.original_value = SettingValue::make_enum(sp.orig_i);
                d.performance_value = SettingValue::make_enum(sp.perf_i);
                d.portable_value = SettingValue::make_enum(sp.port_i);
                for (size_t i = 0; i < sp.enum_count; ++i) {
                    const int32_t v = sp.enum_vals[i];
                    const char* lbl = sp.enum_labels[i];
                    d.enum_options.push_back({v, (lbl && lbl[0] != '\0') ? std::string(lbl) : std::to_string(v)});
                }
                break;
            case SettingKind::Float:
                d.original_value = SettingValue::make_float(sp.orig_f);
                d.performance_value = SettingValue::make_float(sp.perf_f);
                d.portable_value = SettingValue::make_float(sp.port_f);
                d.float_min = sp.f_min;
                d.float_max = sp.f_max;
                d.float_step = sp.f_step;
                break;
        }
        d.current_value = d.original_value;
        core.add_setting(d);
    }

    core.capture_boot_values();
}

static void write_cfg_file(const char* path, const char* text) {
#ifdef __SWITCH__
    if (std::FILE* fp = std::fopen(path, "w")) {
        std::fputs(text, fp);
        std::fclose(fp);
    }
#else
    (void)path;
    (void)text;
#endif
}

static float g_sw2_nd_const = 4.0f;
static float g_sw2_nd_slope = 1.0f;

void me1_enqueue_setting_write(const std::string& key, const SettingValue& value) {
    if (key == "sw2.fps_limit") {
        if (lift_overlay_set_fps_limit) {
            lift_overlay_set_fps_limit(static_cast<unsigned>(value.i));
        }
        QueueState& qs = queue_state();
        std::lock_guard<std::mutex> lock(qs.mu);
        qs.dynres.fps_limit = value.i;
        if (!qs.dynres.use_fixed && !qs.dynres.has_file_target_ms) {
            enqueue_raw_locked(qs, "_DynResTargetMs", kDynResTargetMsOffset,
                               SettingValue::make_float(compute_dynres_target_ms_locked(qs.dynres)));
        }
        return;
    }
    if (key == "sw2.language") {
        g_manual_lang_orbis_override = value.i;
        write_cfg_file(me1_default_lang_cfg_path(), orbis_lang_to_cfg_str(value.i));
        return;
    }
    if (key == "sw2.dyn_mask") {
        const uint32_t m = static_cast<uint32_t>(value.i) & 0x7u;
        if (ue3_bp_shadow_set_dyn_mask) ue3_bp_shadow_set_dyn_mask(m);
        char buf[32];
        std::snprintf(buf, sizeof(buf), "0x%x\n", m);
        write_cfg_file("sdmc:/switch/me1-dyn-mask.cfg", buf);
        return;
    }
    if (key == "sw2.cb_blob_mb") {
        const int mb = (value.i == 4 || value.i == 8 || value.i == 16) ? value.i : 16;
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%d\n", mb);
        write_cfg_file("sdmc:/switch/me1-cb-blob-mb.cfg", buf);
        return;
    }
    if (key == "sw2.nd_bias_const" || key == "sw2.nd_bias_slope") {
        if (key == "sw2.nd_bias_const") g_sw2_nd_const = value.f;
        else g_sw2_nd_slope = value.f;
        if (ue3_native_depth_set_bias) ue3_native_depth_set_bias(g_sw2_nd_const, g_sw2_nd_slope);
        char buf[48];
        std::snprintf(buf, sizeof(buf), "%.2f %.2f\n", g_sw2_nd_const, g_sw2_nd_slope);
        write_cfg_file("sdmc:/switch/me1-nd-bias.cfg", buf);
        return;
    }
    const Me1SettingSpec* sp = find_spec(key);
    if (!sp) {
        return;
    }
    SettingValue typed = value;
    typed.kind = sp->kind;
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    // Keep the public key for sweep acknowledgements and readback. Fixed mode
    // uses DynResFixedPct; auto mode (DynResUseFixedScale=false) drives the
    // native controller at 0xe48dd5 with the safe bounds enqueued below.
    if (key == "DynResFixedPct") {
        typed.f = std::clamp(typed.f, kDynResHardMinEffPct, kDynResHardMaxPct);
        if (typed.f >= 99.95f) typed.f = 100.0f;
    }
    enqueue_raw_locked(qs, key.c_str(), sp->offset, typed);
    if (key == "DynResUseFixedScale") {
        qs.dynres.use_fixed = typed.b;
        if (!typed.b) {
            enqueue_dynres_auto_params_locked(qs);
        }
    }
}

void me1_enqueue_modified_settings(const TuneMenuCore& core) {
    // Set sw2.fps_limit first so DynRes target_ms reflects the loaded limit
    // before DynResUseFixedScale enqueues the auto-mode parameters.
    if (const auto* fps = core.find_setting("sw2.fps_limit")) {
        me1_enqueue_setting_write(fps->key, fps->current_value);
    }
    // Enqueue every visible setting (not only diffs vs original) so guest RAM
    // always matches the menu state even if Orbis-BIOEngine.ini or an earlier
    // preset/session left stale values behind.
    for (const auto& s : core.settings()) {
        if (s.key == "sw2.fps_limit") {
            continue;
        }
        me1_enqueue_setting_write(s.key, s.current_value);
    }
    // Always sync DynRes mode and fixed percentage so guest defaults never
    // mask the active preset (Original=auto, Ligero/Portatil=fixed).
    // DynResEnabled is hidden (visible=false) so it is not in core.settings().
    me1_enqueue_setting_write("DynResEnabled", SettingValue::make_bool(true));
    for (const char* key : {"DynResUseFixedScale", "DynResFixedPct"}) {
        if (const auto* setting = core.find_setting(key))
            me1_enqueue_setting_write(key, setting->current_value);
    }
}

size_t me1_pending_write_count() {
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    return qs.pending.size();
}

void me1_clear_pending_writes() {
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    qs.pending.clear();
}

bool me1_guest_settings_writable() {
    return check_guest_range_writable(kFSystemSettingsDataAddr, kFSystemSettingsDataSize);
}

size_t me1_flush_pending_writes(uint64_t pub_seq) {
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    if (qs.pending.empty()) {
        return 0;
    }
    if (!check_guest_range_writable(kFSystemSettingsDataAddr, kFSystemSettingsDataSize)) {
        return 0;
    }
    size_t applied = 0;
    ++qs.generation;
    for (const auto& item : qs.pending) {
        if (write_setting_guest(item.offset, item.value)) {
            qs.applied[item.key] = AppliedRecord{pub_seq, qs.generation};
            ++applied;
        }
    }
    qs.pending.clear();
    return applied;
}

bool me1_lookup_applied_pub(const std::string& key, uint64_t& pub_seq, uint64_t& generation) {
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    const auto it = qs.applied.find(key);
    if (it == qs.applied.end()) {
        return false;
    }
    pub_seq = it->second.pub_seq;
    generation = it->second.generation;
    return true;
}

bool me1_read_guest_setting(const std::string& key, SettingValue& out_value) {
    const Me1SettingSpec* sp = find_spec(key);
    if (!sp) {
        return false;
    }
    uint32_t raw = 0;
    if (!guest_access(kFSystemSettingsDataAddr + sp->offset, &raw, sizeof(raw), false)) {
        return false;
    }
    out_value.kind = sp->kind;
    switch (sp->kind) {
        case SettingKind::Bool:
            out_value.b = (raw != 0);
            break;
        case SettingKind::Enum:
            std::memcpy(&out_value.i, &raw, 4);
            break;
        case SettingKind::Float:
            std::memcpy(&out_value.f, &raw, 4);
            break;
    }
    return true;
}

void me1_set_guest_override(uint8_t* buffer, size_t size_bytes) {
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    qs.guest_override = buffer;
    qs.guest_override_size = size_bytes;
}

bool me1_dynres_is_auto_mode() {
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    return !qs.dynres.use_fixed;
}

float me1_dynres_target_ms() {
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    return compute_dynres_target_ms_locked(qs.dynres);
}

void me1_dynres_set_sec_per_cycle_override(double sec_per_cycle) {
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    qs.dynres.sec_per_cycle_override = sec_per_cycle;
}

void me1_dynres_reset_state_for_test() {
    QueueState& qs = queue_state();
    std::lock_guard<std::mutex> lock(qs.mu);
    qs.dynres = DynResRuntimeState{};
}

void me1_dynres_feed_tick(double frame_ms, uint64_t pub_seq) {
    if (!(frame_ms > 0.0) || !std::isfinite(frame_ms)) {
        return;
    }
    bool auto_mode = false;
    double sec_per_cycle_override = 0.0;
    double ema_ms = 0.0;
    float cur_min_pct = kDynResDefaultCurMinPct;
    float max_pct = kDynResHardMaxPct;
    float target_ms = 33.333f;
    bool has_wait_frames = false;
    int32_t wait_frames = 8;
    bool has_hysteresis_pct = false;
    float hysteresis_pct = 2.0f;
    uint64_t tick = 0;
    {
        QueueState& qs = queue_state();
        std::lock_guard<std::mutex> lock(qs.mu);
        auto_mode = !qs.dynres.use_fixed;
        if (!auto_mode) {
            qs.dynres.ema_init = false;
            return;
        }
        const double clamped_ms = std::clamp(frame_ms, 1.0, 100.0);
        if (!qs.dynres.ema_init) {
            qs.dynres.ema_ms = clamped_ms;
            qs.dynres.ema_init = true;
        } else {
            qs.dynres.ema_ms = 0.75 * qs.dynres.ema_ms + 0.25 * clamped_ms;
        }
        ema_ms = qs.dynres.ema_ms;
        sec_per_cycle_override = qs.dynres.sec_per_cycle_override;
        cur_min_pct = std::clamp(qs.dynres.cur_min_pct, kDynResDefaultCurMinPct, kDynResHardMaxPct);
        max_pct = std::clamp(qs.dynres.max_pct, cur_min_pct, kDynResHardMaxPct);
        target_ms = compute_dynres_target_ms_locked(qs.dynres);
        has_wait_frames = qs.dynres.has_wait_frames;
        wait_frames = std::clamp(qs.dynres.wait_frames, 1, 60);
        has_hysteresis_pct = qs.dynres.has_hysteresis_pct;
        hysteresis_pct = std::clamp(qs.dynres.hysteresis_pct, 0.5f, 10.0f);
        tick = ++qs.dynres.feed_ticks;
    }
    if (!check_guest_range_writable(kFSystemSettingsDataAddr + kDynResCurMinPctOffset,
                                    (kDynResHostFeedCyclesOffset + 4u) - kDynResCurMinPctOffset)) {
        return;
    }
    // Guard against UE3 (0x16c65c7..0x16c666a) resetting TargetGpuFrameTimeMs or
    // Min/MaxPct during level/settings init: keep guest RAM aligned with auto state.
    bool did_resync = false;
    auto ensure_guest_f32 = [&](uint32_t off, float want) {
        float cur = 0.0f;
        if (!guest_access(kFSystemSettingsDataAddr + off, &cur, sizeof(cur), false)) {
            return;
        }
        if (!std::isfinite(cur) || std::fabs(cur - want) > 0.05f) {
            if (guest_access(kFSystemSettingsDataAddr + off, &want, sizeof(want), true)) {
                did_resync = true;
            }
        }
    };
    auto ensure_guest_i32 = [&](uint32_t off, int32_t want) {
        int32_t cur = 0;
        if (!guest_access(kFSystemSettingsDataAddr + off, &cur, sizeof(cur), false)) {
            return;
        }
        if (cur != want) {
            if (guest_access(kFSystemSettingsDataAddr + off, &want, sizeof(want), true)) {
                did_resync = true;
            }
        }
    };
    ensure_guest_f32(kDynResCurMinPctOffset, cur_min_pct);
    ensure_guest_f32(kDynResCurMaxPctOffset, max_pct);
    ensure_guest_f32(kDynResMinPctPerfOffset, cur_min_pct);
    ensure_guest_f32(kDynResMaxPctPerfOffset, max_pct);
    ensure_guest_f32(kDynResMinPctQualOffset, cur_min_pct);
    ensure_guest_f32(kDynResMaxPctQualOffset, max_pct);
    ensure_guest_f32(kDynResTargetMsOffset, target_ms);
    if (has_wait_frames) {
        ensure_guest_i32(kDynResWaitFramesOffset, wait_frames);
    }
    if (has_hysteresis_pct) {
        ensure_guest_f32(kDynResHysteresisPctOffset, hysteresis_pct);
    }

    double sec_per_cycle = sec_per_cycle_override;
    if (!(sec_per_cycle > 0.0)) {
        if (!guest_access(kGuestSecondsPerCycleAddr, &sec_per_cycle, sizeof(sec_per_cycle), false)) {
            return;
        }
    }
    if (!std::isfinite(sec_per_cycle) || sec_per_cycle <= 1e-12 || sec_per_cycle >= 1.0) {
        return;
    }
    const double cycles_d = std::clamp(ema_ms / (sec_per_cycle * 1000.0), 1.0, 2.0e9);
    uint32_t cycles = static_cast<uint32_t>(cycles_d);
    if (!guest_access(kFSystemSettingsDataAddr + kDynResHostFeedCyclesOffset, &cycles, sizeof(cycles), true)) {
        return;
    }
    uint64_t resyncs = 0;
    {
        QueueState& qs = queue_state();
        std::lock_guard<std::mutex> lock(qs.mu);
        qs.dynres.last_cycles = cycles;
        if (did_resync) {
            ++qs.dynres.resync_count;
        }
        resyncs = qs.dynres.resync_count;
    }
    if (lift_session_log_line && (did_resync || tick == 1 || (tick % 120) == 0)) {
        char log[224]{};
        std::snprintf(log, sizeof(log),
                      "DYNRES_AUTO pub=%llu ema_ms=%.2f target_ms=%.2f min=%.1f max=%.1f cycles=%u resync=%llu",
                      static_cast<unsigned long long>(pub_seq), ema_ms, target_ms,
                      cur_min_pct, max_pct, cycles, static_cast<unsigned long long>(resyncs));
        lift_session_log_line(log);
    }
}

bool me1_load_hot_config(TuneMenuCore& core, const std::string& path) {
    const std::string target = path.empty() ? std::string(me1_default_hot_cfg_path()) : path;
    bool found = false;
    const bool ok = core.load_config(target, &found);
    if (ok && found) {
        me1_enqueue_modified_settings(core);
    }
    return ok;
}

bool me1_save_hot_config(const TuneMenuCore& core, const std::string& path) {
    const std::string target = path.empty() ? std::string(me1_default_hot_cfg_path()) : path;
    return core.save_config(target);
}

namespace {

struct SweepPassState {
    int pass = 1;
    bool initial_a1 = false;
    double a1_draws = 0.0;
    double a1_ms = 0.0;
    double b_draws = 0.0;
    double b_ms = 0.0;
    uint64_t b_pub_seq = 0;
    std::string b_value_text;
    std::vector<int> result_passes;
    std::vector<std::pair<double, double>> b_results;
};

std::unordered_map<const Me1SweepController*, SweepPassState>& sweep_pass_map() {
    static std::unordered_map<const Me1SweepController*, SweepPassState> m;
    return m;
}

const Me1SettingSpec* sweep_candidate_at(const std::vector<const Me1SettingSpec*>& candidates,
                                         int pass,
                                         size_t idx) {
    if (pass == 2) {
        return candidates[candidates.size() - 1 - idx];
    }
    return candidates[idx];
}

}  // namespace

void Me1SweepController::init(const Me1SweepConfig& cfg) {
    cfg_ = cfg;
    if (cfg_.candidate_duration_s == 5.0) {
        cfg_.candidate_duration_s = 8.0;
    }
    if (cfg_.baseline_window_s == 2.0) {
        cfg_.baseline_window_s = 8.0;
    }
    if (cfg_.sweep_flag_path.empty()) {
        cfg_.sweep_flag_path = me1_default_sweep_flag_path();
    }
    if (cfg_.sweep_output_path.empty()) {
        cfg_.sweep_output_path = me1_default_sweep_output_path();
    }
    if (cfg_.hot_cfg_path.empty()) {
        cfg_.hot_cfg_path = me1_default_hot_cfg_path();
    }
    results_.clear();
    sweep_pass_map()[this] = SweepPassState{};
    phase_start_s_ = -1.0;
    scene_ready_s_ = -1.0;
    scene_samples_ = 0;
    candidate_idx_ = 0;
    wait_prev_gen_ = 0;
    active_pub_seq_ = 0;
    active_draws_antes_ = 0.0;
    active_ms_antes_ = 0.0;

    bool enabled = cfg_.force_enable;
#ifdef ME1_TUNE_MENU
    if (!enabled) {
        enabled = file_exists(cfg_.sweep_flag_path);
    }
#endif
    phase_ = enabled ? Phase::WaitScene : Phase::Disabled;
}

bool Me1SweepController::is_active() const {
    return phase_ != Phase::Disabled && phase_ != Phase::Finished;
}

bool Me1SweepController::is_finished() const {
    return phase_ == Phase::Finished;
}

namespace {
uint32_t g_last_rt_w = 0;
uint32_t g_last_rt_h = 0;
uint32_t g_last_vp_w = 0;
uint32_t g_last_vp_h = 0;
} // namespace

extern "C" void me1_tune_set_frame_resolution(uint32_t rt_w, uint32_t rt_h, uint32_t vp_w, uint32_t vp_h) {
    g_last_rt_w = rt_w;
    g_last_rt_h = rt_h;
    g_last_vp_w = vp_w;
    g_last_vp_h = vp_h;
}

bool Me1SweepController::write_sweep_report() const {
    std::ostringstream oss;
    oss << "# ME1 tune sweep (FSystemSettingsData=0x276FDA8, GSystemSettings=0x276FDA0)\n";
    const auto it = sweep_pass_map().find(this);
    const std::vector<int>* passes = (it != sweep_pass_map().end()) ? &it->second.result_passes : nullptr;
    const std::vector<std::pair<double, double>>* b_res =
        (it != sweep_pass_map().end()) ? &it->second.b_results : nullptr;
    for (size_t i = 0; i < results_.size(); ++i) {
        const auto& r = results_[i];
        const int pass = (passes && i < passes->size()) ? (*passes)[i] : 1;
        const double b_draws = (b_res && i < b_res->size()) ? (*b_res)[i].first : r.draws_despues;
        const double b_ms = (b_res && i < b_res->size()) ? (*b_res)[i].second : r.ms_despues;
        char line[360]{};
        std::snprintf(line, sizeof(line),
                      "pasada=%d clave=%s val=%s pub=%llu draws_antes=%.1f draws_durante=%.1f draws_despues=%.1f ms_antes=%.2f ms_durante=%.2f ms_despues=%.2f rt=%ux%u vp=%ux%u\n",
                      pass,
                      r.key.c_str(),
                      r.value_text.c_str(),
                      static_cast<unsigned long long>(r.applied_pub_seq),
                      r.draws_antes,
                      b_draws,
                      r.draws_despues,
                      r.ms_antes,
                      b_ms,
                      r.ms_despues,
                      g_last_rt_w,
                      g_last_rt_h,
                      g_last_vp_w,
                      g_last_vp_h);
        oss << line;
    }
    return write_file_atomic_local(cfg_.sweep_output_path, oss.str());
}

void Me1SweepController::finish_and_save(TuneMenuCore& core) {
    core.apply_preset(PresetKind::Original, -1.0);
    const auto it = sweep_pass_map().find(this);
    const std::vector<std::pair<double, double>>* b_res =
        (it != sweep_pass_map().end()) ? &it->second.b_results : nullptr;
    for (size_t i = 0; i < results_.size(); ++i) {
        const auto& r = results_[i];
        const double b_ms = (b_res && i < b_res->size()) ? (*b_res)[i].second : r.ms_despues;
        const double base_ms = 0.5 * (r.ms_antes + r.ms_despues);
        if (base_ms > 0.0 && (base_ms - b_ms) >= 0.5 &&
            (base_ms - b_ms) / base_ms >= 0.01) {
            const Me1SettingSpec* sp = find_spec(r.key);
            if (sp) {
                core.set_value(sp->key, spec_perf_value(*sp), -1.0);
            }
        }
    }
    (void)write_sweep_report();
    (void)me1_save_hot_config(core, cfg_.hot_cfg_path);
    phase_ = Phase::Finished;
}

void Me1SweepController::tick(TuneMenuCore& core, double now_s, double draws, double ms, uint64_t pub_seq) {
    (void)pub_seq;
    if (!is_active() || ms <= 0.0) {
        return;
    }

    const auto candidates = sweep_candidates();
    if (candidates.empty()) {
        phase_ = Phase::Finished;
        return;
    }

    switch (phase_) {
        case Phase::Disabled:
        case Phase::Finished:
            return;

        case Phase::WaitScene: {
#ifdef ME1_TUNE_MENU
            const bool draws_ready = draws > 1200.0;
#else
            const bool draws_ready = draws > 0.0;
#endif
            if (!me1_guest_settings_writable() || !draws_ready || !is_gameplay_scene_ready()) {
                scene_ready_s_ = -1.0;
                scene_samples_ = 0;
                return;
            }
            if (scene_ready_s_ < 0.0) {
                scene_ready_s_ = now_s;
                scene_samples_ = 1;
                core.apply_preset(PresetKind::Original, now_s);
                return;
            }
            ++scene_samples_;
            if ((now_s - scene_ready_s_) >= cfg_.scene_stabilize_s &&
                scene_samples_ >= cfg_.min_samples) {
                auto& st = sweep_pass_map()[this];
                st.initial_a1 = true;
                candidate_idx_ = 0;
                phase_start_s_ = now_s;
                phase_ = Phase::SettleOriginal;
            }
            return;
        }

        case Phase::ApplyCandidate: {
            auto& st = sweep_pass_map()[this];
            if (candidate_idx_ >= candidates.size()) {
                if (st.pass < 2) {
                    st.pass = 2;
                    candidate_idx_ = 0;
                } else {
                    finish_and_save(core);
                    return;
                }
            }
            const Me1SettingSpec* sp = sweep_candidate_at(candidates, st.pass, candidate_idx_);
            active_draws_antes_ = st.a1_draws;
            active_ms_antes_ = st.a1_ms;

            uint64_t prev_pub = 0;
            uint64_t prev_gen = 0;
            me1_lookup_applied_pub(sp->key, prev_pub, prev_gen);
            wait_prev_gen_ = prev_gen;

            if (!core.set_value(sp->key, spec_perf_value(*sp), now_s)) {
                me1_enqueue_setting_write(sp->key, spec_perf_value(*sp));
            }
            phase_ = Phase::WaitCandidateFlush;
            return;
        }

        case Phase::WaitCandidateFlush: {
            const auto& st = sweep_pass_map()[this];
            const Me1SettingSpec* sp = sweep_candidate_at(candidates, st.pass, candidate_idx_);
            uint64_t applied_pub = 0;
            uint64_t gen = 0;
            if (me1_lookup_applied_pub(sp->key, applied_pub, gen) && gen > wait_prev_gen_) {
                active_pub_seq_ = applied_pub;
                phase_start_s_ = now_s;
                phase_ = Phase::MeasureCandidate;
            }
            return;
        }

        case Phase::MeasureCandidate: {
            if ((now_s - phase_start_s_) < cfg_.candidate_duration_s) {
                return;
            }
            auto& st = sweep_pass_map()[this];
            const Me1SettingSpec* sp = sweep_candidate_at(candidates, st.pass, candidate_idx_);
            const double settle_skip = std::min(1.5, cfg_.candidate_duration_s * 0.3);
            TelemetryStats after = core.moving_average_range(
                phase_start_s_ + settle_skip, now_s, true);
            if (after.sample_count == 0) {
                after = core.moving_average_range(phase_start_s_, now_s, true);
            }

            st.b_value_text = format_value_text(spec_perf_value(*sp));
            st.b_pub_seq = active_pub_seq_;
            st.b_draws = after.avg_draws;
            st.b_ms = after.avg_ms;

            uint64_t prev_pub = 0;
            uint64_t prev_gen = 0;
            me1_lookup_applied_pub(sp->key, prev_pub, prev_gen);
            wait_prev_gen_ = prev_gen;
            if (!core.restore_setting(sp->key, now_s)) {
                const SettingValue orig = (sp->kind == SettingKind::Bool)
                                              ? SettingValue::make_bool(sp->orig_b)
                                              : (sp->kind == SettingKind::Enum)
                                                    ? SettingValue::make_enum(sp->orig_i)
                                                    : SettingValue::make_float(sp->orig_f);
                me1_enqueue_setting_write(sp->key, orig);
            }
            phase_ = Phase::WaitRestoreFlush;
            return;
        }

        case Phase::WaitRestoreFlush: {
            const auto& st = sweep_pass_map()[this];
            const Me1SettingSpec* sp = sweep_candidate_at(candidates, st.pass, candidate_idx_);
            uint64_t applied_pub = 0;
            uint64_t gen = 0;
            if (me1_lookup_applied_pub(sp->key, applied_pub, gen) && gen > wait_prev_gen_) {
                phase_start_s_ = now_s;
                phase_ = Phase::SettleOriginal;
            }
            return;
        }

        case Phase::SettleOriginal: {
            if ((now_s - phase_start_s_) < cfg_.baseline_window_s) {
                return;
            }
            auto& st = sweep_pass_map()[this];
            const double settle_skip = std::min(1.5, cfg_.baseline_window_s * 0.3);
            TelemetryStats a_stats = core.moving_average_range(
                phase_start_s_ + settle_skip, now_s, true);
            if (a_stats.sample_count == 0) {
                a_stats = core.moving_average_range(phase_start_s_, now_s, true);
            }
            if (st.initial_a1) {
                st.initial_a1 = false;
                st.a1_draws = a_stats.avg_draws;
                st.a1_ms = a_stats.avg_ms;
                candidate_idx_ = 0;
                phase_ = Phase::ApplyCandidate;
                return;
            }

            const Me1SettingSpec* sp = sweep_candidate_at(candidates, st.pass, candidate_idx_);
            Me1SweepResult rec;
            rec.key = sp->key;
            rec.value_text = st.b_value_text;
            rec.applied_pub_seq = st.b_pub_seq;
            rec.draws_antes = st.a1_draws;
            rec.draws_despues = a_stats.avg_draws;
            rec.ms_antes = st.a1_ms;
            rec.ms_despues = a_stats.avg_ms;
            results_.push_back(std::move(rec));
            st.result_passes.push_back(st.pass);
            st.b_results.emplace_back(st.b_draws, st.b_ms);
            (void)write_sweep_report();

            st.a1_draws = a_stats.avg_draws;
            st.a1_ms = a_stats.avg_ms;

            ++candidate_idx_;
            if (candidate_idx_ >= candidates.size()) {
                if (st.pass < 2) {
                    st.pass = 2;
                    candidate_idx_ = 0;
                    phase_ = Phase::ApplyCandidate;
                } else {
                    finish_and_save(core);
                }
            } else {
                phase_ = Phase::ApplyCandidate;
            }
            return;
        }
    }
}

}  // namespace tune_menu
