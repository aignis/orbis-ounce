#pragma once

#include "tune_menu_core.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace tune_menu {

// Optional game-provided hooks registered via o2o_tune_get_game_hooks().
// Any null function pointer falls back to a safe no-op in tune_menu_bridge.cpp.
struct O2oTuneGameHooks {
    void (*register_settings)(TuneMenuCore& core) = nullptr;
    void (*enqueue_write)(const std::string& key, const SettingValue& value) = nullptr;
    void (*enqueue_modified)(const TuneMenuCore& core) = nullptr;
    void (*clear_pending_writes)() = nullptr;
    bool (*flush_pending_writes)(uint64_t pub_seq) = nullptr;

    void (*load_extra_config)() = nullptr;
    const char* (*default_hot_cfg_path)() = nullptr;
    bool (*save_hot_config)(const TuneMenuCore& core) = nullptr;

    void (*dynres_feed_tick)(double frame_ms, uint64_t pub_seq) = nullptr;

    uint8_t (*effective_ui_lang_is_es)() = nullptr;
    void (*localize_ui_text)(bool es, const char* key,
                             char* label, size_t label_cap,
                             char* desc, size_t desc_cap,
                             char enum_labels[][24], int32_t enum_count) = nullptr;

    void (*sweep_init)() = nullptr;
    void (*sweep_tick)(TuneMenuCore& core, uint64_t pub_seq, double now_s,
                       double ms, double draws) = nullptr;
    bool (*sweep_is_active)() = nullptr;
    bool (*sweep_is_finished)() = nullptr;
};

}  // namespace tune_menu

// Weak hook implemented by game repos (e.g. orbis-ounce-mele).
extern "C" __attribute__((weak))
const tune_menu::O2oTuneGameHooks* o2o_tune_get_game_hooks(void);
