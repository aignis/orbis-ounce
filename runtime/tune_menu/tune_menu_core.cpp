#include "tune_menu_core.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <sstream>

#ifdef _WIN32
#include <direct.h>
#else
#include <sys/stat.h>
#endif

namespace tune_menu {

namespace {

std::string trim_copy(const std::string& s) {
    size_t start = 0;
    while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) {
        ++start;
    }
    size_t end = s.size();
    while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) {
        --end;
    }
    return s.substr(start, end - start);
}

std::string to_lower_copy(const std::string& s) {
    std::string out = s;
    for (char& ch : out) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return out;
}

bool make_single_dir(const std::string& dir) {
    if (dir.empty()) {
        return true;
    }
    // Skip drive/scheme prefixes like "sdmc:" or "C:"
    if (dir.back() == ':') {
        return true;
    }
#ifdef _WIN32
    int rc = _mkdir(dir.c_str());
#else
    int rc = mkdir(dir.c_str(), 0755);
#endif
    return rc == 0 || errno == EEXIST;
}

bool ensure_parent_dir(const std::string& file_path) {
    const size_t slash = file_path.find_last_of("/\\");
    if (slash == std::string::npos || slash == 0) {
        return true;
    }
    const std::string parent = file_path.substr(0, slash);
    size_t pos = 0;
    // Handle device prefix such as "sdmc:/..." or leading "/"
    if (parent.size() >= 1 && (parent[0] == '/' || parent[0] == '\\')) {
        pos = 1;
    } else {
        const size_t colon = parent.find(':');
        if (colon != std::string::npos) {
            pos = colon + 1;
            if (pos < parent.size() && (parent[pos] == '/' || parent[pos] == '\\')) {
                ++pos;
            }
        }
    }
    while (pos < parent.size()) {
        const size_t next = parent.find_first_of("/\\", pos);
        const std::string sub = (next == std::string::npos) ? parent : parent.substr(0, next);
        if (!make_single_dir(sub)) {
            return false;
        }
        if (next == std::string::npos) {
            break;
        }
        pos = next + 1;
    }
    return true;
}

bool write_file_atomic(const std::string& path, const std::string& content) {
    if (path.empty()) {
        return false;
    }
    if (!ensure_parent_dir(path)) {
        return false;
    }
    const std::string tmp_path = path + ".tmp";
    std::FILE* fp = std::fopen(tmp_path.c_str(), "wb");
    if (!fp) {
        return false;
    }
    bool ok = true;
    if (!content.empty()) {
        const size_t written = std::fwrite(content.data(), 1, content.size(), fp);
        if (written != content.size()) {
            ok = false;
        }
    }
    if (ok && std::fflush(fp) != 0) {
        ok = false;
    }
    if (std::fclose(fp) != 0) {
        ok = false;
    }
    if (!ok) {
        std::remove(tmp_path.c_str());
        return false;
    }
    if (std::rename(tmp_path.c_str(), path.c_str()) != 0) {
        std::remove(path.c_str());
        if (std::rename(tmp_path.c_str(), path.c_str()) != 0) {
            std::remove(tmp_path.c_str());
            return false;
        }
    }
    return true;
}

bool parse_bool(const std::string& raw, bool& out) {
    const std::string low = to_lower_copy(trim_copy(raw));
    if (low == "1" || low == "true" || low == "yes" || low == "on") {
        out = true;
        return true;
    }
    if (low == "0" || low == "false" || low == "no" || low == "off") {
        out = false;
        return true;
    }
    return false;
}

bool parse_int32(const std::string& raw, int32_t& out) {
    const std::string trimmed = trim_copy(raw);
    if (trimmed.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const long val = std::strtol(trimmed.c_str(), &end, 10);
    if (errno != 0 || end == trimmed.c_str() || *end != '\0') {
        return false;
    }
    out = static_cast<int32_t>(val);
    return true;
}

bool parse_float(const std::string& raw, float& out) {
    const std::string trimmed = trim_copy(raw);
    if (trimmed.empty()) {
        return false;
    }
    char* end = nullptr;
    errno = 0;
    const float val = std::strtof(trimmed.c_str(), &end);
    if (errno != 0 || end == trimmed.c_str() || *end != '\0' || !std::isfinite(val)) {
        return false;
    }
    out = val;
    return true;
}

const char* preset_name(PresetKind p) {
    switch (p) {
        case PresetKind::Original: return "Original";
        case PresetKind::Quality: return "Quality";
        case PresetKind::Balanced: return "Balanced";
        case PresetKind::Performance: return "Performance";
        case PresetKind::Handheld: return "Handheld";
        case PresetKind::Custom: return "Custom";
    }
    return "Custom";
}

TelemetryStats compute_stats(const std::vector<const TelemetrySample*>& samples) {
    TelemetryStats stats;
    if (samples.empty()) {
        return stats;
    }
    double sum_ms = 0.0;
    double sum_draws = 0.0;
    double sum_main = 0.0;
    double sum_cp = 0.0;
    double sum_gpu = 0.0;
    for (const TelemetrySample* s : samples) {
        sum_ms += static_cast<double>(s->ms);
        sum_draws += static_cast<double>(s->draws);
        sum_main += static_cast<double>(s->cpu_main_ms);
        sum_cp += static_cast<double>(s->cpu_cp_ms);
        sum_gpu += static_cast<double>(s->gpu_ms);
    }
    const double n = static_cast<double>(samples.size());
    stats.sample_count = samples.size();
    stats.avg_ms = sum_ms / n;
    stats.avg_draws = sum_draws / n;
    stats.avg_cpu_main_ms = sum_main / n;
    stats.avg_cpu_cp_ms = sum_cp / n;
    stats.avg_gpu_ms = sum_gpu / n;
    return stats;
}

}  // namespace

SettingValue SettingValue::make_bool(bool value) {
    SettingValue v;
    v.kind = SettingKind::Bool;
    v.b = value;
    return v;
}

SettingValue SettingValue::make_enum(int32_t value) {
    SettingValue v;
    v.kind = SettingKind::Enum;
    v.i = value;
    return v;
}

SettingValue SettingValue::make_float(float value) {
    SettingValue v;
    v.kind = SettingKind::Float;
    v.f = value;
    return v;
}

bool values_equal(const SettingValue& a, const SettingValue& b, float float_eps) {
    if (a.kind != b.kind) {
        return false;
    }
    switch (a.kind) {
        case SettingKind::Bool:
            return a.b == b.b;
        case SettingKind::Enum:
            return a.i == b.i;
        case SettingKind::Float:
            return std::fabs(a.f - b.f) <= float_eps;
    }
    return false;
}

TuneMenuCore::TuneMenuCore(MenuConfig cfg) : config_(std::move(cfg)) {}

void TuneMenuCore::add_section(SectionDesc section) {
    sections_.push_back(std::move(section));
    clamp_selection();
}

void TuneMenuCore::add_setting(SettingDesc setting) {
    setting.original_value = sanitize_value(setting, setting.original_value);
    setting.performance_value = sanitize_value(setting, setting.performance_value);
    setting.current_value = sanitize_value(setting, setting.current_value);
    setting.boot_value = setting.current_value;
    settings_.push_back(std::move(setting));
    clamp_selection();
}

void TuneMenuCore::capture_boot_values() {
    for (auto& s : settings_) {
        s.boot_value = s.current_value;
    }
}

std::vector<size_t> TuneMenuCore::setting_indices_for_section(size_t section_index) const {
    std::vector<size_t> indices;
    if (section_index >= sections_.size()) {
        return indices;
    }
    const std::string& sid = sections_[section_index].id;
    for (size_t i = 0; i < settings_.size(); ++i) {
        if (settings_[i].section_id == sid) {
            indices.push_back(i);
        }
    }
    return indices;
}

const SettingDesc* TuneMenuCore::find_setting(const std::string& key) const {
    for (const auto& s : settings_) {
        if (s.key == key) {
            return &s;
        }
    }
    return nullptr;
}

SettingDesc* TuneMenuCore::find_setting_mut(const std::string& key) {
    for (auto& s : settings_) {
        if (s.key == key) {
            return &s;
        }
    }
    return nullptr;
}

const SettingDesc* TuneMenuCore::active_setting() const {
    const auto indices = setting_indices_for_section(active_section_);
    if (active_item_ >= indices.size()) {
        return nullptr;
    }
    return &settings_[indices[active_item_]];
}

void TuneMenuCore::clamp_selection() {
    if (sections_.empty()) {
        active_section_ = 0;
        active_item_ = 0;
        return;
    }
    if (active_section_ >= sections_.size()) {
        active_section_ = 0;
    }
    const auto indices = setting_indices_for_section(active_section_);
    if (indices.empty()) {
        active_item_ = 0;
    } else if (active_item_ >= indices.size()) {
        active_item_ = indices.size() - 1;
    }
}

bool TuneMenuCore::dpad_triggered(uint32_t btn, uint32_t buttons_held, uint32_t rising, double now_s) {
    if ((rising & btn) != 0) {
        repeat_btn_ = btn;
        repeat_next_time_s_ = now_s + config_.repeat_delay_s;
        return true;
    }
    if (repeat_btn_ == btn && (buttons_held & btn) != 0 && now_s >= repeat_next_time_s_) {
        repeat_next_time_s_ = now_s + config_.repeat_interval_s;
        return true;
    }
    return false;
}

void TuneMenuCore::update_input(uint32_t buttons_held, double now_s) {
    const uint32_t rising = buttons_held & ~prev_buttons_;
    const bool combo_now = (buttons_held & kToggleComboMask) == kToggleComboMask;
    const bool combo_prev = (prev_buttons_ & kToggleComboMask) == kToggleComboMask;

    if (repeat_btn_ != 0 && (buttons_held & repeat_btn_) == 0) {
        repeat_btn_ = 0;
    }

    if (combo_now && !combo_prev) {
        open_ = !open_;
        repeat_btn_ = 0;
        prev_buttons_ = buttons_held;
        return;
    }

    if (!open_) {
        prev_buttons_ = buttons_held;
        return;
    }

    // Tab switching (L / R) suppressed while combo buttons are held together
    if (!combo_now && !sections_.empty()) {
        if ((rising & Btn_L) != 0) {
            active_section_ = (active_section_ + sections_.size() - 1) % sections_.size();
            active_item_ = 0;
            clamp_selection();
        } else if ((rising & Btn_R) != 0) {
            active_section_ = (active_section_ + 1) % sections_.size();
            active_item_ = 0;
            clamp_selection();
        }
    }

    // Vertical navigation within active section
    const auto indices = setting_indices_for_section(active_section_);
    if (!indices.empty()) {
        if (dpad_triggered(Btn_DpadUp, buttons_held, rising, now_s)) {
            active_item_ = (active_item_ + indices.size() - 1) % indices.size();
        } else if (dpad_triggered(Btn_DpadDown, buttons_held, rising, now_s)) {
            active_item_ = (active_item_ + 1) % indices.size();
        }
    }

    // Value edit / restore / preset cycle
    if ((rising & Btn_X) != 0) {
        cycle_preset(now_s);
    } else if (!indices.empty() && active_item_ < indices.size()) {
        SettingDesc& item = settings_[indices[active_item_]];
        if ((rising & Btn_Y) != 0) {
            apply_setting_value(item, item.original_value, now_s, true);
        } else if ((rising & Btn_A) != 0) {
            step_setting(item, StepDir::Positive, /*wrap_bool_and_enum=*/true, now_s);
        } else if (dpad_triggered(Btn_DpadLeft, buttons_held, rising, now_s)) {
            step_setting(item, StepDir::Negative, /*wrap_bool_and_enum=*/false, now_s);
        } else if (dpad_triggered(Btn_DpadRight, buttons_held, rising, now_s)) {
            step_setting(item, StepDir::Positive, /*wrap_bool_and_enum=*/false, now_s);
        }
    }

    prev_buttons_ = buttons_held;
}

SettingValue TuneMenuCore::sanitize_value(const SettingDesc& s, const SettingValue& raw) const {
    SettingValue out = raw;
    out.kind = s.kind;
    switch (s.kind) {
        case SettingKind::Bool:
            break;
        case SettingKind::Enum: {
            if (!s.enum_options.empty()) {
                bool found = false;
                for (const auto& opt : s.enum_options) {
                    if (opt.value == out.i) {
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    out.i = s.enum_options.front().value;
                }
            }
            break;
        }
        case SettingKind::Float: {
            float lo = std::min(s.float_min, s.float_max);
            float hi = std::max(s.float_min, s.float_max);
            float v = std::clamp(out.f, lo, hi);
            if (s.float_step > 0.0f) {
                const float steps = std::round((v - lo) / s.float_step);
                v = std::clamp(lo + steps * s.float_step, lo, hi);
            }
            out.f = v;
            break;
        }
    }
    return out;
}

bool TuneMenuCore::apply_setting_value(SettingDesc& s, const SettingValue& raw, double now_s, bool emit_marker) {
    const SettingValue next = sanitize_value(s, raw);
    const float eps = (s.kind == SettingKind::Float && s.float_step > 0.0f)
                          ? std::max(1e-5f, s.float_step * 1e-3f)
                          : 1e-5f;
    if (values_equal(s.current_value, next, eps)) {
        return false;
    }
    s.current_value = next;
    config_dirty_ = true;
    if (emit_marker) {
        const double t = resolve_marker_time(now_s);
        if (t >= 0.0) {
            record_change_marker(s.key, t);
        }
    }
    if (on_change_) {
        on_change_(s);
    }
    return true;
}

bool TuneMenuCore::step_setting(SettingDesc& s, StepDir dir, bool wrap_bool_and_enum, double now_s) {
    SettingValue next = s.current_value;
    switch (s.kind) {
        case SettingKind::Bool: {
            if (wrap_bool_and_enum) {
                next.b = !s.current_value.b;
            } else {
                next.b = (dir == StepDir::Positive);
            }
            break;
        }
        case SettingKind::Enum: {
            if (s.enum_options.empty()) {
                return false;
            }
            size_t idx = 0;
            for (size_t i = 0; i < s.enum_options.size(); ++i) {
                if (s.enum_options[i].value == s.current_value.i) {
                    idx = i;
                    break;
                }
            }
            const size_t n = s.enum_options.size();
            if (wrap_bool_and_enum) {
                idx = (idx + 1) % n;
            } else if (dir == StepDir::Positive) {
                idx = (idx + 1 < n) ? (idx + 1) : idx;
            } else {
                idx = (idx > 0) ? (idx - 1) : 0;
            }
            next.i = s.enum_options[idx].value;
            break;
        }
        case SettingKind::Float: {
            const float step = (s.float_step > 0.0f) ? s.float_step : 0.1f;
            const float lo = std::min(s.float_min, s.float_max);
            const float hi = std::max(s.float_min, s.float_max);
            const float eps = std::max(1e-5f, step * 1e-3f);
            if (wrap_bool_and_enum && s.current_value.f >= hi - eps) {
                next.f = lo;
            } else {
                next.f = s.current_value.f + static_cast<float>(static_cast<int>(dir)) * step;
            }
            break;
        }
    }
    return apply_setting_value(s, next, now_s, true);
}

bool TuneMenuCore::set_value(const std::string& key, const SettingValue& value, double now_s) {
    SettingDesc* s = find_setting_mut(key);
    if (!s) {
        return false;
    }
    return apply_setting_value(*s, value, now_s, true);
}

bool TuneMenuCore::restore_setting(const std::string& key, double now_s) {
    SettingDesc* s = find_setting_mut(key);
    if (!s) {
        return false;
    }
    return apply_setting_value(*s, s->original_value, now_s, true);
}

PresetKind TuneMenuCore::active_preset() const {
    bool all_original = true;
    bool all_quality = true;
    bool all_balanced = true;
    bool all_perf = true;
    bool all_handheld = true;
    for (const auto& s : settings_) {
        const float eps = (s.kind == SettingKind::Float && s.float_step > 0.0f)
                              ? std::max(1e-5f, s.float_step * 1e-3f)
                              : 1e-5f;
        if (!values_equal(s.current_value, s.original_value, eps)) {
            all_original = false;
        }
        const SettingValue& qv = s.has_quality_value ? s.quality_value : s.original_value;
        const SettingValue& bv = s.has_balanced_value ? s.balanced_value : s.original_value;
        const SettingValue& hv = s.has_handheld_value ? s.handheld_value
            : (s.has_portable_value ? s.portable_value : s.original_value);
        if (!values_equal(s.current_value, qv, eps)) all_quality = false;
        if (!values_equal(s.current_value, bv, eps)) all_balanced = false;
        if (!values_equal(s.current_value, s.performance_value, eps)) {
            all_perf = false;
        }
        if (!values_equal(s.current_value, hv, eps)) all_handheld = false;
    }
    if (all_original) {
        return PresetKind::Original;
    }
    if (all_quality) return PresetKind::Quality;
    if (all_balanced) return PresetKind::Balanced;
    if (all_perf) return PresetKind::Performance;
    if (all_handheld) return PresetKind::Handheld;
    return PresetKind::Custom;
}

size_t TuneMenuCore::diff_from_original_count() const {
    size_t count = 0;
    for (const auto& s : settings_) {
        const float eps = (s.kind == SettingKind::Float && s.float_step > 0.0f)
                              ? std::max(1e-5f, s.float_step * 1e-3f)
                              : 1e-5f;
        if (!values_equal(s.current_value, s.original_value, eps)) {
            ++count;
        }
    }
    return count;
}

void TuneMenuCore::save_custom_snapshot() {
    custom_snapshot_.clear();
    custom_snapshot_.reserve(settings_.size());
    for (const auto& s : settings_) {
        custom_snapshot_.push_back(s.current_value);
    }
    has_custom_snapshot_ = !custom_snapshot_.empty();
}

void TuneMenuCore::apply_preset(PresetKind preset, double now_s) {
    if (active_preset() == PresetKind::Custom && preset != PresetKind::Custom) {
        save_custom_snapshot();
    }
    bool any_changed = false;
    for (size_t i = 0; i < settings_.size(); ++i) {
        SettingDesc& s = settings_[i];
        SettingValue target = s.current_value;
        if (preset == PresetKind::Original) {
            target = s.original_value;
        } else if (preset == PresetKind::Quality) {
            target = s.has_quality_value ? s.quality_value : s.original_value;
        } else if (preset == PresetKind::Balanced) {
            target = s.has_balanced_value ? s.balanced_value : s.original_value;
        } else if (preset == PresetKind::Performance) {
            target = s.performance_value;
        } else if (preset == PresetKind::Handheld) {
            target = s.has_handheld_value ? s.handheld_value
                : (s.has_portable_value ? s.portable_value : s.original_value);
        } else if (preset == PresetKind::Custom) {
            if (!has_custom_snapshot_ || i >= custom_snapshot_.size()) {
                continue;
            }
            target = custom_snapshot_[i];
        }
        if (apply_setting_value(s, target, now_s, false)) {
            any_changed = true;
        }
    }
    if (any_changed) {
        const double t = resolve_marker_time(now_s);
        if (t >= 0.0) {
            record_change_marker(std::string("preset:") + preset_name(preset), t);
        }
    }
}

void TuneMenuCore::cycle_preset(double now_s) {
    const PresetKind cur = active_preset();
    switch (cur) {
        case PresetKind::Original: apply_preset(PresetKind::Quality, now_s); break;
        case PresetKind::Quality: apply_preset(PresetKind::Balanced, now_s); break;
        case PresetKind::Balanced: apply_preset(PresetKind::Performance, now_s); break;
        case PresetKind::Performance: apply_preset(PresetKind::Handheld, now_s); break;
        case PresetKind::Handheld: apply_preset(PresetKind::Original, now_s); break;
        case PresetKind::Custom: apply_preset(PresetKind::Original, now_s); break;
    }
}

size_t TuneMenuCore::pending_reload_count() const {
    size_t count = 0;
    for (const auto& s : settings_) {
        if (s.hot_apply) {
            continue;
        }
        const float eps = (s.kind == SettingKind::Float && s.float_step > 0.0f)
                              ? std::max(1e-5f, s.float_step * 1e-3f)
                              : 1e-5f;
        if (!values_equal(s.current_value, s.boot_value, eps)) {
            ++count;
        }
    }
    return count;
}

std::string TuneMenuCore::serialize_config(const std::vector<SettingDesc>& settings) {
    std::ostringstream out;
    for (const auto& s : settings) {
        out << s.key << '=';
        switch (s.kind) {
            case SettingKind::Bool:
                out << (s.current_value.b ? "true" : "false");
                break;
            case SettingKind::Enum:
                out << s.current_value.i;
                break;
            case SettingKind::Float: {
                char buf[32]{};
                std::snprintf(buf, sizeof(buf), "%.6g", static_cast<double>(s.current_value.f));
                out << buf;
                break;
            }
        }
        out << '\n';
    }
    return out.str();
}

bool TuneMenuCore::load_config(const std::string& path, bool* file_found) {
    const std::string& target = path.empty() ? config_.config_path : path;
    std::FILE* fp = std::fopen(target.c_str(), "rb");
    if (!fp) {
        if (file_found) {
            *file_found = false;
        }
        return false;
    }
    if (file_found) {
        *file_found = true;
    }

    std::string content;
    char buf[1024];
    while (true) {
        const size_t n = std::fread(buf, 1, sizeof(buf), fp);
        if (n > 0) {
            content.append(buf, n);
        }
        if (n < sizeof(buf)) {
            break;
        }
    }
    const bool read_err = (std::ferror(fp) != 0);
    std::fclose(fp);
    if (read_err) {
        return false;
    }

    std::istringstream iss(content);
    std::string line;
    while (std::getline(iss, line)) {
        const std::string trimmed = trim_copy(line);
        if (trimmed.empty() || trimmed[0] == '#' || trimmed[0] == ';') {
            continue;
        }
        const size_t eq = trimmed.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        const std::string key = trim_copy(trimmed.substr(0, eq));
        const std::string val = trim_copy(trimmed.substr(eq + 1));
        SettingDesc* s = find_setting_mut(key);
        if (!s) {
            continue;
        }
        switch (s->kind) {
            case SettingKind::Bool: {
                bool b = false;
                if (parse_bool(val, b)) {
                    s->current_value = SettingValue::make_bool(b);
                }
                break;
            }
            case SettingKind::Enum: {
                int32_t iv = 0;
                if (parse_int32(val, iv)) {
                    s->current_value = sanitize_value(*s, SettingValue::make_enum(iv));
                } else {
                    const std::string low_val = to_lower_copy(val);
                    for (const auto& opt : s->enum_options) {
                        if (to_lower_copy(opt.label) == low_val) {
                            s->current_value = SettingValue::make_enum(opt.value);
                            break;
                        }
                    }
                }
                break;
            }
            case SettingKind::Float: {
                float fv = 0.0f;
                if (parse_float(val, fv)) {
                    s->current_value = sanitize_value(*s, SettingValue::make_float(fv));
                }
                break;
            }
        }
    }

    capture_boot_values();
    config_dirty_ = false;
    return true;
}

bool TuneMenuCore::save_config(const std::string& path) const {
    const std::string& target = path.empty() ? config_.config_path : path;
    const std::string data = serialize_config(settings_);
    if (!write_file_atomic(target, data)) {
        return false;
    }
    config_dirty_ = false;
    return true;
}

std::string TuneMenuCore::format_manual_flag(int64_t utc_epoch_s, int64_t uptime_s) {
    std::ostringstream out;
    out << "utc=" << utc_epoch_s << "\nuptime_s=" << uptime_s << "\n";
    return out.str();
}

bool TuneMenuCore::tick_heartbeat(int64_t utc_epoch_s, double uptime_s, bool force) {
    const double elapsed = uptime_s - last_heartbeat_uptime_s_;
    if (heartbeat_written_ && !force && elapsed >= 0.0 && elapsed < config_.heartbeat_interval_s) {
        return false;
    }
    const int64_t up_i = static_cast<int64_t>(std::max(0.0, std::floor(uptime_s)));
    const std::string payload = format_manual_flag(utc_epoch_s, up_i);
    if (!write_file_atomic(config_.manual_flag_path, payload)) {
        return false;
    }
    heartbeat_written_ = true;
    last_heartbeat_uptime_s_ = uptime_s;
    return true;
}

bool TuneMenuCore::clear_heartbeat() {
    heartbeat_written_ = false;
    if (config_.manual_flag_path.empty()) {
        return false;
    }
    return std::remove(config_.manual_flag_path.c_str()) == 0 || errno == ENOENT;
}

void TuneMenuCore::push_telemetry(const TelemetrySample& sample) {
    telemetry_[telemetry_head_] = sample;
    telemetry_head_ = (telemetry_head_ + 1) % kTelemetryCapacity;
    if (telemetry_count_ < kTelemetryCapacity) {
        ++telemetry_count_;
    }
    update_pending_markers(sample);
    maybe_update_original_baseline(sample.time_s);
}

std::vector<TelemetrySample> TuneMenuCore::telemetry_window() const {
    std::vector<TelemetrySample> out;
    if (telemetry_count_ == 0) {
        return out;
    }
    const size_t latest_idx = (telemetry_head_ + kTelemetryCapacity - 1) % kTelemetryCapacity;
    const double latest_t = telemetry_[latest_idx].time_s;
    const double min_t = latest_t - config_.telemetry_window_s - 1e-9;

    const size_t start = (telemetry_count_ == kTelemetryCapacity) ? telemetry_head_ : 0;
    out.reserve(telemetry_count_);
    for (size_t i = 0; i < telemetry_count_; ++i) {
        const size_t idx = (start + i) % kTelemetryCapacity;
        if (telemetry_[idx].time_s >= min_t) {
            out.push_back(telemetry_[idx]);
        }
    }
    return out;
}

TelemetryStats TuneMenuCore::moving_average(double window_s) const {
    if (telemetry_count_ == 0) {
        return TelemetryStats{};
    }
    const size_t latest_idx = (telemetry_head_ + kTelemetryCapacity - 1) % kTelemetryCapacity;
    const double latest_t = telemetry_[latest_idx].time_s;
    return moving_average_range(latest_t - window_s, latest_t, window_s > 0.0);
}

TelemetryStats TuneMenuCore::moving_average_range(double start_s, double end_s, bool strict_start) const {
    if (telemetry_count_ == 0) {
        return TelemetryStats{};
    }
    std::vector<const TelemetrySample*> matched;
    const size_t start = (telemetry_count_ == kTelemetryCapacity) ? telemetry_head_ : 0;
    for (size_t i = 0; i < telemetry_count_; ++i) {
        const size_t idx = (start + i) % kTelemetryCapacity;
        const TelemetrySample& s = telemetry_[idx];
        const bool after_start = strict_start ? (s.time_s > start_s + 1e-9) : (s.time_s >= start_s - 1e-9);
        if (after_start && s.time_s <= end_s + 1e-9) {
            matched.push_back(&s);
        }
    }
    return compute_stats(matched);
}

void TuneMenuCore::capture_original_baseline() {
    const TelemetryStats avg = moving_average(config_.moving_avg_window_s);
    if (avg.sample_count > 0) {
        original_baseline_ = avg;
        has_original_baseline_ = true;
    }
}

void TuneMenuCore::set_original_baseline(const TelemetryStats& stats) {
    original_baseline_ = stats;
    has_original_baseline_ = (stats.sample_count > 0);
}

TelemetryDelta TuneMenuCore::delta_vs_original() const {
    TelemetryDelta d;
    if (!has_original_baseline_ || telemetry_count_ == 0) {
        return d;
    }
    const TelemetryStats cur = moving_average(config_.moving_avg_window_s);
    if (cur.sample_count == 0) {
        return d;
    }
    d.ms = cur.avg_ms - original_baseline_.avg_ms;
    d.draws = cur.avg_draws - original_baseline_.avg_draws;
    d.cpu_main_ms = cur.avg_cpu_main_ms - original_baseline_.avg_cpu_main_ms;
    d.cpu_cp_ms = cur.avg_cpu_cp_ms - original_baseline_.avg_cpu_cp_ms;
    d.gpu_ms = cur.avg_gpu_ms - original_baseline_.avg_gpu_ms;
    return d;
}

double TuneMenuCore::resolve_marker_time(double now_s) const {
    if (now_s >= 0.0) {
        return now_s;
    }
    if (telemetry_count_ > 0) {
        const size_t latest_idx = (telemetry_head_ + kTelemetryCapacity - 1) % kTelemetryCapacity;
        return telemetry_[latest_idx].time_s;
    }
    return -1.0;
}

void TuneMenuCore::record_change_marker(const std::string& key, double now_s) {
    ChangeMarker marker;
    marker.time_s = now_s;
    marker.key = key;
    marker.before_2s = moving_average_range(
        now_s - config_.moving_avg_window_s, now_s, config_.moving_avg_window_s > 0.0);
    marker.after_ready = false;

    if (change_markers_.size() >= kMaxChangeMarkers) {
        change_markers_.erase(change_markers_.begin());
    }
    change_markers_.push_back(std::move(marker));
}

void TuneMenuCore::update_pending_markers(const TelemetrySample& latest) {
    for (auto& m : change_markers_) {
        if (m.after_ready) {
            continue;
        }
        const double window_end = m.time_s + config_.moving_avg_window_s;
        if (latest.time_s + 1e-9 >= window_end) {
            TelemetryStats after = moving_average_range(m.time_s, window_end, true);
            if (after.sample_count == 0) {
                after = moving_average_range(m.time_s, latest.time_s, true);
            }
            m.after_2s = after;
            m.after_ready = (after.sample_count > 0);
            if (m.after_ready && m.before_2s.sample_count > 0) {
                m.delta.ms = m.after_2s.avg_ms - m.before_2s.avg_ms;
                m.delta.draws = m.after_2s.avg_draws - m.before_2s.avg_draws;
                m.delta.cpu_main_ms = m.after_2s.avg_cpu_main_ms - m.before_2s.avg_cpu_main_ms;
                m.delta.cpu_cp_ms = m.after_2s.avg_cpu_cp_ms - m.before_2s.avg_cpu_cp_ms;
                m.delta.gpu_ms = m.after_2s.avg_gpu_ms - m.before_2s.avg_gpu_ms;
            }
        }
    }
}

void TuneMenuCore::maybe_update_original_baseline(double now_s) {
    constexpr uint32_t kMinSceneDraws = 100u;
    if (has_original_baseline_ || active_preset() != PresetKind::Original) {
        return;
    }
    if (!change_markers_.empty() && (now_s - change_markers_.back().time_s) < config_.moving_avg_window_s) {
        return;
    }
    if (telemetry_count_ < 2) {
        return;
    }
    // Require the full moving-average window to consist of in-scene samples
    // (draws >= 100) so cold-start frames (draws ~ 1) never pollute Original baseline.
    const double win_start = now_s - config_.moving_avg_window_s;
    const bool strict_start = config_.moving_avg_window_s > 0.0;
    size_t matched_count = 0;
    double first_t = 0.0;
    double last_t = 0.0;
    const size_t start = (telemetry_count_ == kTelemetryCapacity) ? telemetry_head_ : 0;
    for (size_t i = 0; i < telemetry_count_; ++i) {
        const size_t idx = (start + i) % kTelemetryCapacity;
        const TelemetrySample& s = telemetry_[idx];
        const bool after_start = strict_start ? (s.time_s > win_start + 1e-9) : (s.time_s >= win_start - 1e-9);
        if (after_start && s.time_s <= now_s + 1e-9) {
            if (s.draws < kMinSceneDraws) {
                return;
            }
            if (matched_count == 0) {
                first_t = s.time_s;
            }
            last_t = s.time_s;
            ++matched_count;
        }
    }
    if (matched_count < 2) {
        return;
    }
    if ((last_t - first_t) + 1e-9 >= config_.moving_avg_window_s * 0.9) {
        capture_original_baseline();
    }
}

const ChangeMarker* TuneMenuCore::latest_change_marker() const {
    if (change_markers_.empty()) {
        return nullptr;
    }
    return &change_markers_.back();
}

std::vector<ChangeMarker> TuneMenuCore::visible_change_markers(double now_s) const {
    std::vector<ChangeMarker> out;
    const double min_t = now_s - config_.telemetry_window_s - 1e-9;
    for (const auto& m : change_markers_) {
        if (m.time_s >= min_t && m.time_s <= now_s + 1e-9) {
            out.push_back(m);
        }
    }
    return out;
}

}  // namespace tune_menu
