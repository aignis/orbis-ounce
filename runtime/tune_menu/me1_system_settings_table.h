#pragma once

#include "tune_menu_core.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace tune_menu {

constexpr uint64_t kGSystemSettingsAddr = 0x276FDA0ull;
constexpr uint64_t kFSystemSettingsDataAddr = 0x276FDA8ull;
constexpr uint64_t kFSystemSettingsDataSize = 0x590ull;
constexpr uint64_t kGuestSecondsPerCycleAddr = 0x2686590ull;

// Native DynRes controller fields inside FSystemSettingsData (RE'd from 0xe48dd5..0xe49154).
constexpr uint32_t kDynResCurMinPctOffset = 0x554u;
constexpr uint32_t kDynResCurMaxPctOffset = 0x558u;
constexpr uint32_t kDynResMinPctPerfOffset = 0x55cu;
constexpr uint32_t kDynResMaxPctPerfOffset = 0x560u;
constexpr uint32_t kDynResMinPctQualOffset = 0x564u;
constexpr uint32_t kDynResMaxPctQualOffset = 0x568u;
constexpr uint32_t kDynResTargetMsOffset = 0x56cu;
constexpr uint32_t kDynResWaitFramesOffset = 0x570u;
constexpr uint32_t kDynResHysteresisPctOffset = 0x574u;
constexpr uint32_t kDynResMinHistoryOffset = 0x578u;
constexpr uint32_t kDynResHostFeedCyclesOffset = 0x584u;

// In-game check 0x1c78e80() applies a 0.9x multiplier to CurMinPct (0xe49073).
// 56.0f * 0.9f = 50.4% >= 50.0% hard minimum.
constexpr float kDynResDefaultCurMinPct = 56.0f;
constexpr float kDynResHardMinEffPct = 50.0f;
constexpr float kDynResHardMaxPct = 100.0f;

struct Me1SweepConfig {
    bool force_enable = false;
    std::string sweep_flag_path;
    std::string sweep_output_path;
    std::string hot_cfg_path;
    double scene_stabilize_s = 5.0;
    double candidate_duration_s = 5.0;
    double restore_settle_s = 3.0;
    double baseline_window_s = 2.0;
    size_t min_samples = 10;
};

struct Me1SweepResult {
    std::string key;
    std::string value_text;
    uint64_t applied_pub_seq = 0;
    double draws_antes = 0.0;
    double draws_despues = 0.0;
    double ms_antes = 0.0;
    double ms_despues = 0.0;
};

const char* me1_default_hot_cfg_path();
const char* me1_default_sweep_flag_path();
const char* me1_default_sweep_output_path();
const char* me1_default_dynres_cfg_path();
const char* me1_default_lang_cfg_path();

// Effective game language (Orbis SCE_SYSTEM_PARAM_LANG_*):
// checks /me1/lang.cfg override first, otherwise maps Switch 2 system language
// (defaults to 1 = English US).
int me1_resolve_lang_orbis(const std::string& cfg_path = {});
// Returns 1 if tune_menu UI should render in Spanish, 0 for English (any other lang).
uint8_t me1_effective_ui_lang_is_es();
void me1_set_system_lang_override_for_test(int orbis_lang);
void me1_localize_ui_text(bool es, const char* key,
                          char* label, size_t label_cap,
                          char* desc, size_t desc_cap,
                          char enum_labels[][24], int32_t enum_count);

void me1_register_system_settings(TuneMenuCore& core);
size_t me1_system_settings_count();

bool me1_load_hot_config(TuneMenuCore& core, const std::string& path = {});
bool me1_save_hot_config(const TuneMenuCore& core, const std::string& path = {});
bool me1_load_dynres_config(const std::string& path = {});

void me1_enqueue_setting_write(const std::string& key, const SettingValue& value);
void me1_enqueue_modified_settings(const TuneMenuCore& core);
size_t me1_pending_write_count();
void me1_clear_pending_writes();

// Publishes smoothed host frame time (in guest cycles) to 0x277032c for the native DynRes controller.
void me1_dynres_feed_tick(double frame_ms, uint64_t pub_seq = 0);
bool me1_dynres_is_auto_mode();
float me1_dynres_target_ms();
void me1_dynres_set_sec_per_cycle_override(double sec_per_cycle);
void me1_dynres_reset_state_for_test();

// Applies all queued writes atomically at the inter-frame flip/present hook.
size_t me1_flush_pending_writes(uint64_t pub_seq);
bool me1_lookup_applied_pub(const std::string& key, uint64_t& pub_seq, uint64_t& generation);

bool me1_guest_settings_writable();
bool me1_read_guest_setting(const std::string& key, SettingValue& out_value);

// Host/unit-test helpers (optional guest RAM override).
void me1_set_guest_override(uint8_t* buffer, size_t size_bytes);

class Me1SweepController {
public:
    void init(const Me1SweepConfig& cfg = Me1SweepConfig{});
    bool is_active() const;
    bool is_finished() const;
    const std::vector<Me1SweepResult>& results() const { return results_; }

    void tick(TuneMenuCore& core, double now_s, double draws, double ms, uint64_t pub_seq);

private:
    enum class Phase {
        Disabled,
        WaitScene,
        ApplyCandidate,
        WaitCandidateFlush,
        MeasureCandidate,
        WaitRestoreFlush,
        SettleOriginal,
        Finished
    };

    bool write_sweep_report() const;
    void finish_and_save(TuneMenuCore& core);

    Me1SweepConfig cfg_;
    Phase phase_ = Phase::Disabled;
    double phase_start_s_ = -1.0;
    double scene_ready_s_ = -1.0;
    size_t scene_samples_ = 0;
    size_t candidate_idx_ = 0;
    uint64_t wait_prev_gen_ = 0;
    uint64_t active_pub_seq_ = 0;
    double active_draws_antes_ = 0.0;
    double active_ms_antes_ = 0.0;
    std::vector<Me1SweepResult> results_;
};

}  // namespace tune_menu
