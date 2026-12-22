// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <cstdint>
#include <cstdio>
#include <string_view>

namespace Vulkan::SubmitDrawConfig {
inline bool Parse(std::string_view text, uint32_t& result) {
    result = 0;
    if (text.ends_with("\r\n")) text.remove_suffix(2);
    else if (text.ends_with('\n')) text.remove_suffix(1);
    if (text.empty()) return false;
    uint32_t value = 0;
    for (char ch : text) {
        if (ch < '0' || ch > '9') return false;
        const uint32_t digit = ch - '0';
        if (value > (UINT32_MAX - digit) / 10) return false;
        value = value * 10 + digit;
    }
    result = value;
    return true;
}
// Per-game settings adapter, read once into a const rasterizer member.
inline uint32_t Load(std::string_view serial) {
    uint32_t value = 0;
    const char* status = "invalid_game";
    char path[160]{};
    bool valid = !serial.empty() && serial.size() <= 32;
    for (char ch : serial) valid &= (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9');
    if (valid) {
#ifdef __SWITCH__
        constexpr const char* root = "sdmc:/switch/";
#else
        constexpr const char* root = "./";
#endif
        std::snprintf(path, sizeof(path), "%s%.*s-submit-draw-interval.cfg", root, int(serial.size()), serial.data());
        status = "absent";
        if (auto* file = std::fopen(path, "rb")) {
            char text[32];
            const auto length = std::fread(text, 1, sizeof(text), file);
            const bool failed = std::ferror(file) != 0;
            std::fclose(file);
            const bool parsed = !failed && length < sizeof(text) && Parse({text, length}, value);
            status = parsed ? "loaded" : "malformed";
            if (!parsed) value = 0;
        }
    }
    std::fprintf(stderr, "T5572 frozen game=%.*s submit_draw_interval=%u status=%s path=%s default=0 restart_required=1\n",
                 int(serial.size()), serial.data(), value, status, path);
    return value;
}
} // namespace Vulkan::SubmitDrawConfig
