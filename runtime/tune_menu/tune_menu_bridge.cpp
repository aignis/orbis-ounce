#include "tune_menu_bridge.h"

#include "o2o_tune_hooks.h"
#include "tune_menu_core.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

extern "C" __attribute__((weak)) int o2o_get_docked_mode(void);

namespace {

const tune_menu::O2oTuneGameHooks& game_hooks() {
    static const tune_menu::O2oTuneGameHooks kEmpty{};
    if (o2o_tune_get_game_hooks) {
        if (const auto* h = o2o_tune_get_game_hooks()) {
            return *h;
        }
    }
    return kEmpty;
}

std::mutex g_mutex;
std::atomic<bool> g_open{false};
std::atomic<bool> g_hud_only{false};
std::atomic<bool> g_captures{false};
std::atomic<bool> g_sweep_active{false};
std::atomic<int> g_last_docked_mode{-1};
// 0 = Hidden, 1 = Minimal (FPS + res + version), 2 = Debug (full 3-line overlay)
std::atomic<int> g_hud_mode_override{1};
double g_last_telem_pub_s = -1.0;

std::string mode_cfg_path(const std::string& base_path, int docked) {
    if (base_path.empty() || (docked != 0 && docked != 1)) return base_path;
    const char* suffix = (docked == 1) ? "-docked.cfg" : "-handheld.cfg";
    if (base_path.size() > 4 && base_path.compare(base_path.size() - 4, 4, ".cfg") == 0) {
        return base_path.substr(0, base_path.size() - 4) + suffix;
    }
    return base_path + suffix;
}
std::atomic<bool> g_show_flag_active{false};
std::atomic<bool> g_suppress_manual_flag{false};
#ifdef ME1_TUNE_MENU
std::atomic<bool> g_auto_show_pending{false};
double g_auto_show_ready_s = -1.0;

const char* default_show_flag_path() {
#ifdef __SWITCH__
    return "sdmc:/switch/tanda/tune-show.flag";
#else
    return "/switch/tanda/tune-show.flag";
#endif
}

bool show_flag_exists(const char* path) {
    if (!path || path[0] == '\0') return false;
    std::FILE* fp = std::fopen(path, "rb");
    if (!fp) return false;
    std::fclose(fp);
    return true;
}
#endif
std::atomic<uint64_t> g_revision{1};

struct BridgeState {
    tune_menu::MenuConfig cfg;
    std::unique_ptr<tune_menu::TuneMenuCore> core;
    std::string scene = "IDLE";
    uint32_t prev_buttons = 0;
    bool config_save_error = false;

    std::string last_change_key;
    double last_change_time_s = -100.0;
    double last_change_pre_ms = 0.0;
    bool last_change_has_pre_ms = false;

    // Strict 1 Hz cache for right-panel telemetry & graph so moving in the menu
    // or high-rate input polling never makes FPS/ms/graph jitter every frame.
    double cached_telem_s = -1.0;
    uint8_t cached_has_avg = 0;
    double cached_avg_ms = 0.0;
    double cached_avg_fps = 0.0;
    double cached_avg_draws = 0.0;
    double cached_avg_cpu_main_ms = 0.0;
    double cached_avg_cpu_cp_ms = 0.0;
    double cached_avg_gpu_ms = 0.0;
    uint8_t cached_has_baseline = 0;
    double cached_baseline_ms = 0.0;
    uint8_t cached_has_delta_ms = 0;
    double cached_delta_ms = 0.0;
    double cached_delta_ms_pct = 0.0;
    uint8_t cached_has_delta_draws = 0;
    double cached_delta_draws_pct = 0.0;
    uint32_t cached_point_count = 0;
    TuneMenuUiPoint cached_points[TUNE_MENU_MAX_POINTS]{};
    uint32_t cached_marker_count = 0;
    TuneMenuUiMarker cached_markers[TUNE_MENU_MAX_MARKERS]{};

    BridgeState() {
        cfg.config_path = "/me1/tune.cfg";
        cfg.manual_flag_path = "/switch/tanda/manual.flag";
        cfg.heartbeat_interval_s = 30.0;
        cfg.telemetry_window_s = 10.0;
        cfg.moving_avg_window_s = 2.0;
        rebuild_core();
    }

    void rebuild_core() {
        core = std::make_unique<tune_menu::TuneMenuCore>(cfg);
        const auto& hooks = game_hooks();
        if (hooks.register_settings) {
            hooks.register_settings(*core);
        }

        core->set_on_change([this](const tune_menu::SettingDesc& changed) {
            if (game_hooks().enqueue_write) {
                game_hooks().enqueue_write(changed.key, changed.current_value);
            }
            const auto avg = core->moving_average(core->config().moving_avg_window_s);
            last_change_key = changed.key;
            last_change_has_pre_ms = avg.sample_count > 0;
            last_change_pre_ms = avg.avg_ms;
            const auto win = core->telemetry_window();
            if (!win.empty()) {
                last_change_time_s = win.back().time_s;
            }
        });
    }
};

BridgeState& state() {
    static BridgeState s;
    return s;
}

void copy_str(char* dst, size_t cap, const std::string& src) {
    if (!dst || cap == 0) return;
    std::snprintf(dst, cap, "%s", src.c_str());
}

void sync_atomics(const BridgeState& s) {
    g_open.store(s.core->is_open(), std::memory_order_relaxed);
    g_captures.store(s.core->captures_input(), std::memory_order_relaxed);
}

void bump_rev() {
    g_revision.fetch_add(1, std::memory_order_relaxed);
}

bool values_diff(const tune_menu::SettingDesc& s, const tune_menu::SettingValue& a,
                 const tune_menu::SettingValue& b) {
    if (a.kind != b.kind) return true;
    const float eps = (s.kind == tune_menu::SettingKind::Float && s.float_step > 0.0f)
                          ? std::max(1e-5f, s.float_step * 1e-3f)
                          : 1e-5f;
    return !tune_menu::values_equal(a, b, eps);
}

}  // namespace

// Both publishers hold g_mutex. Keep sampling every frame for accurate averages.
static void publish_telemetry_if_due(double now_s) {
    if (g_last_telem_pub_s < 0.0 || now_s < g_last_telem_pub_s || now_s - g_last_telem_pub_s >= 1.0) {
        g_last_telem_pub_s = now_s;
        bump_rev();
    }
}

extern "C" {

int o2o_get_hud_mode_override(void) {
    return g_hud_mode_override.load(std::memory_order_relaxed);
}

void tune_menu_bridge_init(const char* config_path, const char* heartbeat_path) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& s = state();
    if (config_path && config_path[0] != '\0') {
        s.cfg.config_path = config_path;
    }
    if (heartbeat_path && heartbeat_path[0] != '\0') {
        s.cfg.manual_flag_path = heartbeat_path;
    }
    s.rebuild_core();
    s.cached_telem_s = -1.0;
    g_last_telem_pub_s = -1.0;
    g_last_docked_mode.store(-1, std::memory_order_relaxed);
    const auto& hooks = game_hooks();
    if (hooks.clear_pending_writes) {
        hooks.clear_pending_writes();
    }
    if (hooks.load_extra_config) {
        hooks.load_extra_config();
    }
    // Load a single authoritative config: prefer hot cfg when present so
    // two config files can never diverge and merge stale settings at boot.
    bool found_hot = false;
    const char* hot_path = hooks.default_hot_cfg_path ? hooks.default_hot_cfg_path() : "";
    if (hot_path && hot_path[0] != '\0') {
        (void)s.core->load_config(hot_path, &found_hot);
    }
    if (!found_hot) {
        bool found_base = false;
        (void)s.core->load_config("", &found_base);
    }
    if (hooks.enqueue_modified) {
        hooks.enqueue_modified(*s.core);
    }
    s.core->capture_boot_values();
    if (hooks.sweep_init) {
        hooks.sweep_init();
    }
    const bool sweep_active = hooks.sweep_is_active ? hooks.sweep_is_active() : false;
    g_sweep_active.store(sweep_active, std::memory_order_relaxed);
#ifdef ME1_TUNE_MENU
    g_auto_show_ready_s = -1.0;
    const bool show_flag = show_flag_exists(default_show_flag_path());
    g_auto_show_pending.store(show_flag, std::memory_order_relaxed);
    g_show_flag_active.store(show_flag, std::memory_order_relaxed);
    g_suppress_manual_flag.store(show_flag || sweep_active, std::memory_order_relaxed);
#else
    g_show_flag_active.store(false, std::memory_order_relaxed);
    g_suppress_manual_flag.store(sweep_active, std::memory_order_relaxed);
#endif
    s.config_save_error = false;
    sync_atomics(s);
    bump_rev();
}

void tune_menu_bridge_input(uint32_t buttons_held, double now_s) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& s = state();
    const uint32_t hud_combo = TUNE_MENU_BTN_L | TUNE_MENU_BTN_R | TUNE_MENU_BTN_PLUS;
    const bool hud_now = (buttons_held & hud_combo) == hud_combo;
    const bool hud_prev = (s.prev_buttons & hud_combo) == hud_combo;
    if (hud_now && !hud_prev) {
        // Cycle overlay mode: Minimal (1) -> Debug (2) -> Hidden (0) -> Minimal (1)
        const int cur_hud = g_hud_mode_override.load(std::memory_order_relaxed);
        const int next_hud = (cur_hud == 1) ? 2 : (cur_hud == 2 ? 0 : 1);
        g_hud_mode_override.store(next_hud, std::memory_order_relaxed);
        g_hud_only.store(next_hud != 0, std::memory_order_relaxed);
        bump_rev();
    }
    s.prev_buttons = buttons_held;

    const bool was_open = s.core->is_open();
    const size_t prev_sec = s.core->active_section_index();
    const size_t prev_item = s.core->active_item_index();

    uint32_t mapped = buttons_held & 0x3FFFu;
    if (s.core->is_open()) {
        const auto* active = s.core->active_setting();
        const auto* fixed = s.core->find_setting("DynResUseFixedScale");
        if (active && active->key == "DynResFixedPct" && fixed && !fixed->current_value.b) {
            mapped &= ~(TUNE_MENU_BTN_A | TUNE_MENU_BTN_DPAD_LEFT | TUNE_MENU_BTN_DPAD_RIGHT);
        }
    }
    const std::string prev_changed_key = s.last_change_key;
    s.core->update_input(mapped, now_s);
    if (s.last_change_key != prev_changed_key || s.core->config_dirty()) {
        s.last_change_time_s = now_s;
    }
    if (s.core->config_dirty()) {
        s.config_save_error = !s.core->save_config();
        if (game_hooks().save_hot_config) {
            (void)game_hooks().save_hot_config(*s.core);
        }
    }
    sync_atomics(s);

    if (was_open != s.core->is_open() || (s.core->is_open() && mapped != 0) ||
        prev_sec != s.core->active_section_index() ||
        prev_item != s.core->active_item_index()) {
        bump_rev();
    }
}

bool tune_menu_bridge_save_favorite(bool docked) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& s = state();
    const std::string path = mode_cfg_path(s.cfg.config_path, docked ? 1 : 0);
    const bool ok = s.core->save_config(path);
    s.config_save_error = !ok;
    bump_rev();
    return ok;
}

void tune_menu_bridge_restore_defaults(void) {
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& s = state();
    const int mode = g_last_docked_mode.load(std::memory_order_relaxed);
    s.core->apply_preset(mode == 0 ? tune_menu::PresetKind::Handheld
                                   : tune_menu::PresetKind::Original);
    s.config_save_error = !s.core->save_config();
    if (game_hooks().enqueue_modified) game_hooks().enqueue_modified(*s.core);
    if (game_hooks().save_hot_config) (void)game_hooks().save_hot_config(*s.core);
    bump_rev();
}

bool tune_menu_bridge_captures_input(void) {
    return g_captures.load(std::memory_order_relaxed);
}

bool tune_menu_bridge_is_open(void) {
    return g_open.load(std::memory_order_relaxed);
}

bool tune_menu_bridge_hud_only(void) {
    return g_hud_only.load(std::memory_order_relaxed);
}

void tune_menu_bridge_set_hud_only(bool enabled) {
    const bool prev = g_hud_only.exchange(enabled, std::memory_order_relaxed);
    if (prev != enabled) {
        bump_rev();
    }
}

bool tune_menu_bridge_is_visible(void) {
    return g_open.load(std::memory_order_relaxed) || g_hud_only.load(std::memory_order_relaxed);
}

bool tune_menu_bridge_show_flag_active(void) {
    return g_show_flag_active.load(std::memory_order_relaxed);
}

void tune_menu_bridge_tick_heartbeat(uint64_t utc_epoch_s, double uptime_s, bool force) {
    if (g_suppress_manual_flag.load(std::memory_order_relaxed)) return;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& s = state();
    (void)s.core->tick_heartbeat(static_cast<int64_t>(utc_epoch_s), uptime_s, force);
}

void tune_menu_bridge_set_scene(const char* scene_name) {
    if (!scene_name || scene_name[0] == '\0') return;
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& s = state();
    const std::string next(scene_name);
    if (s.scene != next) {
        s.scene = next;
        bump_rev();
    }
}

void tune_menu_bridge_push_telemetry(double now_s, double ms, double draws,
                                     double cpu_main_ms, double cpu_cp_ms, double gpu_ms) {
    if (!tune_menu_bridge_is_visible() && !g_sweep_active.load(std::memory_order_relaxed)) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& s = state();
    tune_menu::TelemetrySample sample;
    sample.time_s = now_s;
    sample.ms = static_cast<float>(ms);
    sample.draws = static_cast<uint32_t>(std::max(0.0, std::round(draws)));
    sample.cpu_main_ms = static_cast<float>(cpu_main_ms);
    sample.cpu_cp_ms = static_cast<float>(cpu_cp_ms);
    sample.gpu_ms = static_cast<float>(gpu_ms);
    s.core->push_telemetry(sample);
    if (tune_menu_bridge_is_visible()) publish_telemetry_if_due(now_s);
}

int me1_tune_sweep_is_active(void) {
    return g_sweep_active.load(std::memory_order_relaxed) ? 1 : 0;
}

int me1_tune_sweep_is_finished(void) {
    std::lock_guard<std::mutex> lock(g_mutex);
    return game_hooks().sweep_is_finished ? (game_hooks().sweep_is_finished() ? 1 : 0) : 1;
}

void me1_tune_present_tick(uint64_t pub_seq, double now_s, double ms, double draws,
                           double cpu_main_ms, double cpu_cp_ms, double gpu_ms) {
    const auto& hooks = game_hooks();
    if (hooks.flush_pending_writes) {
        (void)hooks.flush_pending_writes(pub_seq);
    }
    if (hooks.dynres_feed_tick) {
        hooks.dynres_feed_tick(ms, pub_seq);
    }
    if (o2o_get_docked_mode) {
        const int cur_docked = o2o_get_docked_mode();
        const int prev_docked = g_last_docked_mode.exchange(cur_docked, std::memory_order_relaxed);
        if ((cur_docked == 0 || cur_docked == 1) && prev_docked != cur_docked) {
            std::lock_guard<std::mutex> lock(g_mutex);
            auto& s = state();
            const std::string fav_path = mode_cfg_path(s.cfg.config_path, cur_docked);
            bool found_fav = false;
            (void)s.core->load_config(fav_path, &found_fav);
            if (!found_fav) {
                const auto target = (cur_docked == 1)
                    ? tune_menu::PresetKind::Original
                    : tune_menu::PresetKind::Portatil;
                s.core->apply_preset(target);
            }
            if (hooks.enqueue_modified) {
                hooks.enqueue_modified(*s.core);
            }
            if (s.core->config_dirty()) {
                s.config_save_error = !s.core->save_config();
                if (hooks.save_hot_config) {
                    (void)hooks.save_hot_config(*s.core);
                }
            }
            bump_rev();
        }
    }
    const bool visible = tune_menu_bridge_is_visible();
    const bool sweep_active = g_sweep_active.load(std::memory_order_relaxed);
#ifdef ME1_TUNE_MENU
    const bool auto_show = g_auto_show_pending.load(std::memory_order_relaxed);
#else
    const bool auto_show = false;
#endif
    if ((!visible && !sweep_active && !auto_show) || ms <= 0.0) {
        return;
    }
    std::lock_guard<std::mutex> lock(g_mutex);
    auto& s = state();
#ifdef ME1_TUNE_MENU
    if (g_auto_show_pending.load(std::memory_order_relaxed)) {
        if (draws <= 1200.0) {
            g_auto_show_ready_s = -1.0;
        } else if (g_auto_show_ready_s < 0.0) {
            g_auto_show_ready_s = now_s;
        } else if ((now_s - g_auto_show_ready_s) >= 3.0) {
            s.core->set_open(true);
            g_auto_show_pending.store(false, std::memory_order_relaxed);
            sync_atomics(s);
            bump_rev();
        }
    }
#endif
    tune_menu::TelemetrySample sample;
    sample.time_s = now_s;
    sample.ms = static_cast<float>(ms);
    sample.draws = static_cast<uint32_t>(std::max(0.0, std::round(draws)));
    sample.cpu_main_ms = static_cast<float>(cpu_main_ms);
    sample.cpu_cp_ms = static_cast<float>(cpu_cp_ms);
    sample.gpu_ms = static_cast<float>(gpu_ms);
    s.core->push_telemetry(sample);
    if (hooks.sweep_is_active && hooks.sweep_is_active()) {
        if (hooks.sweep_tick) {
            hooks.sweep_tick(*s.core, pub_seq, now_s, ms, draws);
        }
        g_sweep_active.store(hooks.sweep_is_active(), std::memory_order_relaxed);
    }
    if (visible) publish_telemetry_if_due(now_s);
}

bool tune_menu_bridge_snapshot(TuneMenuUiSnapshot* out, double now_s) {
    if (!out) return false;
    std::memset(out, 0, sizeof(*out));
    out->revision = g_revision.load(std::memory_order_relaxed);
    out->now_s = now_s;

    if (!tune_menu_bridge_is_visible()) {
        return false;
    }

    std::lock_guard<std::mutex> lock(g_mutex);
    auto& s = state();
    const auto& core = *s.core;

    out->open = core.is_open() ? 1u : 0u;
    out->hud_only = g_hud_only.load(std::memory_order_relaxed) ? 1u : 0u;
    if (!out->open && !out->hud_only) {
        return false;
    }

    switch (core.active_preset()) {
        case tune_menu::PresetKind::Original: out->active_preset = TUNE_MENU_PRESET_ORIGINAL; break;
        case tune_menu::PresetKind::Quality: out->active_preset = TUNE_MENU_PRESET_QUALITY; break;
        case tune_menu::PresetKind::Balanced: out->active_preset = TUNE_MENU_PRESET_BALANCED; break;
        case tune_menu::PresetKind::Performance: out->active_preset = TUNE_MENU_PRESET_PERFORMANCE; break;
        case tune_menu::PresetKind::Handheld: out->active_preset = TUNE_MENU_PRESET_HANDHELD; break;
        default: out->active_preset = TUNE_MENU_PRESET_CUSTOM; break;
    }
    out->config_error = s.config_save_error ? 1u : 0u;
    out->ui_lang = game_hooks().effective_ui_lang_is_es ? game_hooks().effective_ui_lang_is_es() : 0u;
    const bool es = (out->ui_lang == 1u);
    const char* profile_label = "Custom";
    switch (core.active_preset()) {
        case tune_menu::PresetKind::Original: profile_label = "Original"; break;
        case tune_menu::PresetKind::Quality: profile_label = es ? "Calidad" : "Quality"; break;
        case tune_menu::PresetKind::Balanced: profile_label = es ? "Equilibrado" : "Balanced"; break;
        case tune_menu::PresetKind::Performance: profile_label = es ? "Rendimiento" : "Performance"; break;
        case tune_menu::PresetKind::Handheld: profile_label = es ? "Portátil" : "Handheld"; break;
        case tune_menu::PresetKind::Custom: profile_label = es ? "Personalizado" : "Custom"; break;
    }
    copy_str(out->active_profile, sizeof(out->active_profile), profile_label);
    out->diff_from_original_count = static_cast<uint32_t>(core.diff_from_original_count());
    out->pending_reload_count = static_cast<uint32_t>(core.pending_reload_count());
    copy_str(out->scene, sizeof(out->scene), (es && s.scene == "IDLE") ? std::string("ESPERA") : s.scene);

    if (out->open) {
        const auto& secs = core.sections();
        out->section_count = static_cast<uint32_t>(std::min<size_t>(secs.size(), TUNE_MENU_MAX_SECTIONS));
        out->active_section = static_cast<uint32_t>(core.active_section_index());
        for (uint32_t i = 0; i < out->section_count; ++i) {
            copy_str(out->sections[i].id, sizeof(out->sections[i].id), secs[i].id);
            const char* sec_lbl = secs[i].title.c_str();
            if (es) {
                if (secs[i].id == "pantalla") sec_lbl = "Pantalla";
                else if (secs[i].id == "sombras") sec_lbl = "Sombras";
                else if (secs[i].id == "efectos") sec_lbl = "Efectos";
                else if (secs[i].id == "escena") sec_lbl = "Escena";
            }
            copy_str(out->sections[i].label, sizeof(out->sections[i].label), sec_lbl);
        }

        const auto indices = core.setting_indices_for_section(core.active_section_index());
        const auto& all = core.settings();
        out->item_count = static_cast<uint32_t>(std::min<size_t>(indices.size(), TUNE_MENU_MAX_ITEMS));
        out->active_item = static_cast<uint32_t>(core.active_item_index());

        for (uint32_t i = 0; i < out->item_count; ++i) {
            const auto& src = all[indices[i]];
            auto& dst = out->items[i];
            copy_str(dst.key, sizeof(dst.key), src.key);
            copy_str(dst.label, sizeof(dst.label), src.label);
            copy_str(dst.description, sizeof(dst.description), src.description);
            dst.hot_apply = src.hot_apply ? 1u : 0u;
            dst.verified = 0u;
            dst.is_modified = values_diff(src, src.current_value, src.original_value) ? 1u : 0u;
            dst.pending_reload = (!src.hot_apply && values_diff(src, src.current_value, src.boot_value)) ? 1u : 0u;

            if (src.kind == tune_menu::SettingKind::Bool) {
                dst.kind = TUNE_MENU_KIND_BOOL;
                dst.bool_val = src.current_value.b ? 1u : 0u;
                copy_str(dst.value_str, sizeof(dst.value_str), src.current_value.b ? "ON" : "OFF");
            } else if (src.kind == tune_menu::SettingKind::Enum) {
                dst.kind = TUNE_MENU_KIND_ENUM;
                dst.enum_count = static_cast<int32_t>(std::min<size_t>(src.enum_options.size(), TUNE_MENU_MAX_ENUM_OPTS));
                dst.enum_index = 0;
                std::string chosen = "?";
                for (int32_t k = 0; k < dst.enum_count; ++k) {
                    copy_str(dst.enum_labels[k], sizeof(dst.enum_labels[k]), src.enum_options[k].label);
                    if (src.enum_options[k].value == src.current_value.i) {
                        dst.enum_index = k;
                        chosen = src.enum_options[k].label;
                    }
                }
                copy_str(dst.value_str, sizeof(dst.value_str), chosen);
            } else {
                const auto* fixed = core.find_setting("DynResUseFixedScale");
                if (src.key == "DynResFixedPct" && fixed && !fixed->current_value.b) {
                    dst.kind = TUNE_MENU_KIND_FLOAT;
                    dst.float_val = src.current_value.f;
                    dst.float_min = src.float_min;
                    dst.float_max = src.float_max;
                    dst.float_step = src.float_step;
                    copy_str(dst.value_str, sizeof(dst.value_str), "AUTO");
                    copy_str(dst.description, sizeof(dst.description),
                             es ? "Controlada automaticamente (50-100%). Activa Escala fija para ajustar."
                                : "Automatically managed (50-100%). Enable Fixed scale to adjust.");
                } else {
                    dst.kind = TUNE_MENU_KIND_FLOAT;
                    dst.float_val = src.current_value.f;
                    dst.float_min = src.float_min;
                    dst.float_max = src.float_max;
                    dst.float_step = src.float_step;
                    std::snprintf(dst.value_str, sizeof(dst.value_str), "%.2f", src.current_value.f);
                }
            }
            if (es && game_hooks().localize_ui_text &&
                !(src.key == "DynResFixedPct" && std::strcmp(dst.value_str, "AUTO") == 0)) {
                game_hooks().localize_ui_text(true, src.key.c_str(),
                                              dst.label, sizeof(dst.label),
                                              dst.description, sizeof(dst.description),
                                              dst.enum_labels, dst.enum_count);
            } else if (es && game_hooks().localize_ui_text) {
                game_hooks().localize_ui_text(true, src.key.c_str(),
                                              dst.label, sizeof(dst.label),
                                              nullptr, 0, nullptr, 0);
            }

            if (s.last_change_key == src.key && (now_s - s.last_change_time_s) >= 0.0 &&
                (now_s - s.last_change_time_s) <= 2.0) {
                dst.delta_active = 1u;
                const auto cur_avg = core.moving_average(core.config().moving_avg_window_s);
                if (s.last_change_has_pre_ms && cur_avg.sample_count > 0 && s.last_change_pre_ms > 0.0) {
                    const double dms = cur_avg.avg_ms - s.last_change_pre_ms;
                    std::snprintf(dst.delta_text, sizeof(dst.delta_text), "%+.1f ms", dms);
                } else {
                    std::snprintf(dst.delta_text, sizeof(dst.delta_text), "%s", es ? "CAMBIADO" : "CHANGED");
                }
            }
        }
    }

    const bool refresh_telem = (s.cached_telem_s < 0.0 || now_s < s.cached_telem_s ||
                              (now_s - s.cached_telem_s) >= 1.0);
    if (refresh_telem) {
        s.cached_telem_s = now_s;
        s.cached_has_avg = 0u;
        s.cached_has_baseline = 0u;
        s.cached_has_delta_ms = 0u;
        s.cached_has_delta_draws = 0u;
        s.cached_point_count = 0u;
        s.cached_marker_count = 0u;

        const auto avg = core.moving_average(core.config().moving_avg_window_s);
        if (avg.sample_count > 0) {
            s.cached_has_avg = 1u;
            s.cached_avg_ms = avg.avg_ms;
            s.cached_avg_fps = (avg.avg_ms > 0.01) ? (1000.0 / avg.avg_ms) : 0.0;
            s.cached_avg_draws = avg.avg_draws;
            s.cached_avg_cpu_main_ms = avg.avg_cpu_main_ms;
            s.cached_avg_cpu_cp_ms = avg.avg_cpu_cp_ms;
            s.cached_avg_gpu_ms = avg.avg_gpu_ms;
        }

        if (core.has_original_baseline()) {
            const auto& base = core.original_baseline();
            s.cached_has_baseline = 1u;
            s.cached_baseline_ms = base.avg_ms;

            if (avg.sample_count > 0) {
                const auto delta = core.delta_vs_original();
                if (base.avg_ms > 0.01) {
                    s.cached_has_delta_ms = 1u;
                    s.cached_delta_ms = delta.ms;
                    s.cached_delta_ms_pct = (delta.ms / base.avg_ms) * 100.0;
                }
                if (base.avg_draws > 0.1) {
                    s.cached_has_delta_draws = 1u;
                    s.cached_delta_draws_pct = (delta.draws / base.avg_draws) * 100.0;
                }
            }
        }

        const auto win = core.telemetry_window();
        if (!win.empty()) {
            const size_t n = win.size();
            const size_t max_pts = TUNE_MENU_MAX_POINTS;
            if (n <= max_pts) {
                s.cached_point_count = static_cast<uint32_t>(n);
                for (size_t i = 0; i < n; ++i) {
                    s.cached_points[i].t_s = win[i].time_s;
                    s.cached_points[i].ms = win[i].ms;
                }
            } else {
                s.cached_point_count = static_cast<uint32_t>(max_pts);
                for (size_t i = 0; i < max_pts; ++i) {
                    const size_t idx = (i * (n - 1)) / (max_pts - 1);
                    s.cached_points[i].t_s = win[idx].time_s;
                    s.cached_points[i].ms = win[idx].ms;
                }
            }
        }

        const auto markers = core.visible_change_markers(now_s);
        s.cached_marker_count = static_cast<uint32_t>(std::min<size_t>(markers.size(), TUNE_MENU_MAX_MARKERS));
        for (uint32_t i = 0; i < s.cached_marker_count; ++i) {
            s.cached_markers[i].t_s = markers[i].time_s;
            copy_str(s.cached_markers[i].label, sizeof(s.cached_markers[i].label), markers[i].key);
        }
    }

    out->now_s = s.cached_telem_s;
    out->has_avg = s.cached_has_avg;
    out->avg_ms = s.cached_avg_ms;
    out->avg_fps = s.cached_avg_fps;
    out->avg_draws = s.cached_avg_draws;
    out->avg_cpu_main_ms = s.cached_avg_cpu_main_ms;
    out->avg_cpu_cp_ms = s.cached_avg_cpu_cp_ms;
    out->avg_gpu_ms = s.cached_avg_gpu_ms;
    out->has_baseline = s.cached_has_baseline;
    out->baseline_ms = s.cached_baseline_ms;
    out->has_delta_ms = s.cached_has_delta_ms;
    out->delta_ms = s.cached_delta_ms;
    out->delta_ms_pct = s.cached_delta_ms_pct;
    out->has_delta_draws = s.cached_has_delta_draws;
    out->delta_draws_pct = s.cached_delta_draws_pct;
    out->point_count = s.cached_point_count;
    if (s.cached_point_count > 0) {
        std::memcpy(out->points, s.cached_points, s.cached_point_count * sizeof(TuneMenuUiPoint));
    }
    out->marker_count = s.cached_marker_count;
    if (s.cached_marker_count > 0) {
        std::memcpy(out->markers, s.cached_markers, s.cached_marker_count * sizeof(TuneMenuUiMarker));
    }

    return true;
}

}  // extern "C"
