#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace tune_menu {

enum class SettingKind : uint8_t {
    Bool = 0,
    Enum = 1,
    Float = 2,
};

enum class PresetKind : uint8_t {
    Original = 0,
    Quality = 1,
    Calidad = 1,
    Balanced = 2,
    Equilibrado = 2,
    Performance = 3,
    Ligero = 3,
    Handheld = 4,
    Portatil = 4,
    Custom = 5,
};

enum Button : uint32_t {
    Btn_None = 0,
    Btn_L = 1u << 0,
    Btn_R = 1u << 1,
    Btn_Minus = 1u << 2,
    Btn_Plus = 1u << 3,
    Btn_A = 1u << 4,
    Btn_B = 1u << 5,
    Btn_X = 1u << 6,
    Btn_Y = 1u << 7,
    Btn_DpadUp = 1u << 8,
    Btn_DpadDown = 1u << 9,
    Btn_DpadLeft = 1u << 10,
    Btn_DpadRight = 1u << 11,
    Btn_StickL = 1u << 12,
    Btn_StickR = 1u << 13,
};

constexpr uint32_t kToggleComboMask = Btn_StickL | Btn_StickR;

struct SettingValue {
    SettingKind kind = SettingKind::Bool;
    bool b = false;
    int32_t i = 0;
    float f = 0.0f;

    static SettingValue make_bool(bool value);
    static SettingValue make_enum(int32_t value);
    static SettingValue make_float(float value);
};

bool values_equal(const SettingValue& a, const SettingValue& b, float float_eps = 1e-5f);

struct EnumOption {
    int32_t value = 0;
    std::string label;
};

struct SectionDesc {
    std::string id;
    std::string title;
};

struct SettingDesc {
    std::string key;
    std::string section_id;
    std::string label;
    std::string description;
    SettingKind kind = SettingKind::Bool;
    bool hot_apply = true;

    SettingValue original_value{};
    SettingValue quality_value{};
    bool has_quality_value = false;
    SettingValue balanced_value{};
    bool has_balanced_value = false;
    SettingValue performance_value{};
    SettingValue handheld_value{};
    bool has_handheld_value = false;
    SettingValue portable_value{};
    bool has_portable_value = false;
    SettingValue current_value{};
    SettingValue boot_value{};

    std::vector<EnumOption> enum_options;
    float float_min = 0.0f;
    float float_max = 1.0f;
    float float_step = 0.1f;
    std::string float_unit;
};

struct TelemetrySample {
    double time_s = 0.0;
    float ms = 0.0f;
    uint32_t draws = 0;
    float cpu_main_ms = 0.0f;
    float cpu_cp_ms = 0.0f;
    float gpu_ms = 0.0f;
};

struct TelemetryStats {
    size_t sample_count = 0;
    double avg_ms = 0.0;
    double avg_draws = 0.0;
    double avg_cpu_main_ms = 0.0;
    double avg_cpu_cp_ms = 0.0;
    double avg_gpu_ms = 0.0;
};

struct TelemetryDelta {
    double ms = 0.0;
    double draws = 0.0;
    double cpu_main_ms = 0.0;
    double cpu_cp_ms = 0.0;
    double gpu_ms = 0.0;
};

struct ChangeMarker {
    double time_s = 0.0;
    std::string key;
    TelemetryStats before_2s{};
    TelemetryStats after_2s{};
    TelemetryDelta delta{};
    bool after_ready = false;
};

struct MenuConfig {
    std::string config_path = "/me1/tune.cfg";
    std::string manual_flag_path = "/switch/tanda/manual.flag";
    double heartbeat_interval_s = 30.0;
    double telemetry_window_s = 10.0;
    double moving_avg_window_s = 2.0;
    double repeat_delay_s = 0.40;
    double repeat_interval_s = 0.12;
};

/// Game-agnostic interactive tuning menu core: descriptors, presets,
/// controller state machine, safe config persistence, heartbeat, and telemetry.
class TuneMenuCore {
public:
    static constexpr size_t kTelemetryCapacity = 2048;
    static constexpr size_t kMaxChangeMarkers = 32;

    using ChangeCallback = std::function<void(const SettingDesc&)>;

    explicit TuneMenuCore(MenuConfig cfg = {});

    const MenuConfig& config() const { return config_; }

    // Descriptor registration
    void add_section(SectionDesc section);
    void add_setting(SettingDesc setting);
    void capture_boot_values();

    const std::vector<SectionDesc>& sections() const { return sections_; }
    const std::vector<SettingDesc>& settings() const { return settings_; }
    std::vector<size_t> setting_indices_for_section(size_t section_index) const;
    const SettingDesc* find_setting(const std::string& key) const;
    SettingDesc* find_setting_mut(const std::string& key);

    void set_on_change(ChangeCallback cb) { on_change_ = std::move(cb); }

    // Controller input state machine
    void update_input(uint32_t buttons_held, double now_s);
    bool is_open() const { return open_; }
    void set_open(bool open) { open_ = open; }
    bool captures_input() const { return open_; }

    size_t active_section_index() const { return active_section_; }
    size_t active_item_index() const { return active_item_; }
    const SettingDesc* active_setting() const;

    // Value manipulation and presets
    bool set_value(const std::string& key, const SettingValue& value, double now_s = -1.0);
    bool restore_setting(const std::string& key, double now_s = -1.0);
    PresetKind active_preset() const;
    size_t diff_from_original_count() const;
    void apply_preset(PresetKind preset, double now_s = -1.0);
    void cycle_preset(double now_s = -1.0);

    bool needs_reload() const { return pending_reload_count() > 0; }
    size_t pending_reload_count() const;

    // Persistence (/me1/tune.cfg)
    bool load_config(const std::string& path = "", bool* file_found = nullptr);
    bool save_config(const std::string& path = "") const;
    bool config_dirty() const { return config_dirty_; }
    void clear_config_dirty() { config_dirty_ = false; }
    static std::string serialize_config(const std::vector<SettingDesc>& settings);

    // Manual mode heartbeat (/switch/tanda/manual.flag)
    static std::string format_manual_flag(int64_t utc_epoch_s, int64_t uptime_s);
    bool tick_heartbeat(int64_t utc_epoch_s, double uptime_s, bool force = false);
    bool clear_heartbeat();
    bool heartbeat_written() const { return heartbeat_written_; }
    double last_heartbeat_uptime_s() const { return last_heartbeat_uptime_s_; }

    // Telemetry ring buffer (~10s) and 2s moving average / before-after delta
    void push_telemetry(const TelemetrySample& sample);
    size_t telemetry_count() const { return telemetry_count_; }
    std::vector<TelemetrySample> telemetry_window() const;
    TelemetryStats moving_average(double window_s = 2.0) const;
    TelemetryStats moving_average_range(double start_s, double end_s, bool strict_start = false) const;

    void capture_original_baseline();
    void set_original_baseline(const TelemetryStats& stats);
    bool has_original_baseline() const { return has_original_baseline_; }
    const TelemetryStats& original_baseline() const { return original_baseline_; }
    TelemetryDelta delta_vs_original() const;

    void record_change_marker(const std::string& key, double now_s);
    const std::vector<ChangeMarker>& change_markers() const { return change_markers_; }
    const ChangeMarker* latest_change_marker() const;
    std::vector<ChangeMarker> visible_change_markers(double now_s) const;

private:
    enum class StepDir : int8_t { Negative = -1, Positive = 1 };

    void clamp_selection();
    bool step_setting(SettingDesc& s, StepDir dir, bool wrap_bool_and_enum, double now_s);
    bool apply_setting_value(SettingDesc& s, const SettingValue& raw, double now_s, bool emit_marker);
    SettingValue sanitize_value(const SettingDesc& s, const SettingValue& raw) const;
    void save_custom_snapshot();
    double resolve_marker_time(double now_s) const;
    void update_pending_markers(const TelemetrySample& latest);
    void maybe_update_original_baseline(double now_s);
    bool dpad_triggered(uint32_t btn, uint32_t buttons_held, uint32_t rising, double now_s);

    MenuConfig config_;
    std::vector<SectionDesc> sections_;
    std::vector<SettingDesc> settings_;
    std::vector<SettingValue> custom_snapshot_;
    bool has_custom_snapshot_ = false;
    ChangeCallback on_change_;

    bool open_ = false;
    size_t active_section_ = 0;
    size_t active_item_ = 0;
    uint32_t prev_buttons_ = 0;
    uint32_t repeat_btn_ = 0;
    double repeat_next_time_s_ = 0.0;
    mutable bool config_dirty_ = false;

    bool heartbeat_written_ = false;
    double last_heartbeat_uptime_s_ = 0.0;

    std::array<TelemetrySample, kTelemetryCapacity> telemetry_{};
    size_t telemetry_head_ = 0;
    size_t telemetry_count_ = 0;

    bool has_original_baseline_ = false;
    TelemetryStats original_baseline_{};
    std::vector<ChangeMarker> change_markers_;
};

}  // namespace tune_menu
