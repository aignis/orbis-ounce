#ifndef ME1_TUNE_MENU_BRIDGE_H
#define ME1_TUNE_MENU_BRIDGE_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

enum {
    TUNE_MENU_BTN_L          = 1u << 0,
    TUNE_MENU_BTN_R          = 1u << 1,
    TUNE_MENU_BTN_MINUS      = 1u << 2,
    TUNE_MENU_BTN_PLUS       = 1u << 3,
    TUNE_MENU_BTN_A          = 1u << 4,
    TUNE_MENU_BTN_B          = 1u << 5,
    TUNE_MENU_BTN_X          = 1u << 6,
    TUNE_MENU_BTN_Y          = 1u << 7,
    TUNE_MENU_BTN_DPAD_UP    = 1u << 8,
    TUNE_MENU_BTN_DPAD_DOWN  = 1u << 9,
    TUNE_MENU_BTN_DPAD_LEFT  = 1u << 10,
    TUNE_MENU_BTN_DPAD_RIGHT = 1u << 11,
    TUNE_MENU_BTN_STICK_L    = 1u << 12,
    TUNE_MENU_BTN_STICK_R    = 1u << 13,
};

enum {
    TUNE_MENU_MAX_SECTIONS   = 8,
    TUNE_MENU_MAX_ITEMS      = 10,
    TUNE_MENU_MAX_ENUM_OPTS  = 4,
    TUNE_MENU_MAX_POINTS     = 128,
    TUNE_MENU_MAX_MARKERS    = 16,
};

enum {
    TUNE_MENU_KIND_BOOL  = 0,
    TUNE_MENU_KIND_ENUM  = 1,
    TUNE_MENU_KIND_FLOAT = 2,
};

enum {
    TUNE_MENU_PRESET_ORIGINAL    = 0,
    TUNE_MENU_PRESET_QUALITY     = 1,
    TUNE_MENU_PRESET_BALANCED    = 2,
    TUNE_MENU_PRESET_PERFORMANCE = 3,
    TUNE_MENU_PRESET_HANDHELD    = 4,
    TUNE_MENU_PRESET_CUSTOM      = 5,
    TUNE_MENU_PRESET_PORTABLE    = TUNE_MENU_PRESET_HANDHELD,
};

typedef struct TuneMenuUiSection {
    char id[32];
    char label[32];
} TuneMenuUiSection;

typedef struct TuneMenuUiItem {
    char key[48];
    char label[64];
    char description[256];
    uint8_t kind;
    uint8_t bool_val;
    uint8_t hot_apply;
    uint8_t verified;
    uint8_t is_modified;
    uint8_t pending_reload;
    uint8_t delta_active;
    int32_t enum_index;
    int32_t enum_count;
    char enum_labels[TUNE_MENU_MAX_ENUM_OPTS][24];
    float float_val;
    float float_min;
    float float_max;
    float float_step;
    char value_str[32];
    char delta_text[24];
} TuneMenuUiItem;

typedef struct TuneMenuUiPoint {
    double t_s;
    float ms;
} TuneMenuUiPoint;

typedef struct TuneMenuUiMarker {
    double t_s;
    char label[32];
} TuneMenuUiMarker;

typedef struct TuneMenuUiSnapshot {
    uint64_t revision;
    double now_s;
    uint8_t open;
    uint8_t hud_only;
    uint8_t active_preset;
    char active_profile[24];
    uint8_t config_error;
    uint8_t ui_lang; /* 0 = English, 1 = Spanish */
    uint32_t diff_from_original_count;
    uint32_t pending_reload_count;

    uint32_t section_count;
    uint32_t active_section;
    TuneMenuUiSection sections[TUNE_MENU_MAX_SECTIONS];

    uint32_t item_count;
    uint32_t active_item;
    TuneMenuUiItem items[TUNE_MENU_MAX_ITEMS];

    char scene[64];
    uint8_t has_avg;
    uint8_t has_baseline;
    uint8_t has_delta_ms;
    uint8_t has_delta_draws;
    double avg_ms;
    double avg_fps;
    double avg_draws;
    double avg_cpu_main_ms;
    double avg_cpu_cp_ms;
    double avg_gpu_ms;
    double baseline_ms;
    double delta_ms;
    double delta_ms_pct;
    double delta_draws_pct;

    uint32_t point_count;
    TuneMenuUiPoint points[TUNE_MENU_MAX_POINTS];

    uint32_t marker_count;
    TuneMenuUiMarker markers[TUNE_MENU_MAX_MARKERS];
} TuneMenuUiSnapshot;

void tune_menu_bridge_init(const char* config_path, const char* heartbeat_path);
void tune_menu_bridge_input(uint32_t buttons_held, double now_s);
bool tune_menu_bridge_save_favorite(bool docked);
void tune_menu_bridge_restore_defaults(void);
bool tune_menu_bridge_captures_input(void);
bool tune_menu_bridge_is_open(void);
bool tune_menu_bridge_hud_only(void);
void tune_menu_bridge_set_hud_only(bool enabled);
bool tune_menu_bridge_is_visible(void);
bool tune_menu_bridge_show_flag_active(void);
void tune_menu_bridge_tick_heartbeat(uint64_t utc_epoch_s, double uptime_s, bool force);
void tune_menu_bridge_set_scene(const char* scene_name);
void tune_menu_bridge_push_telemetry(double now_s, double ms, double draws,
                                     double cpu_main_ms, double cpu_cp_ms, double gpu_ms);
bool tune_menu_bridge_snapshot(TuneMenuUiSnapshot* out, double now_s);

#ifdef __cplusplus
}
#endif

#endif /* ME1_TUNE_MENU_BRIDGE_H */
