#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "t8_fps_hud.h"
#include "../../../../runtime/tune_menu/tune_menu_bridge.h"

namespace T4660::TuneOverlay {

struct Rgba {
    uint8_t r, g, b, a;
};

struct CopyRegion {
    uint32_t buffer_offset = 0;
    int32_t dst_x = 0;
    int32_t dst_y = 0;
    uint32_t width = 0;
    uint32_t height = 0;
};

struct RenderResult {
    bool active = false;
    uint32_t total_bytes = 0;
    uint32_t region_count = 0;
    CopyRegion regions[2]{};
};

inline constexpr int32_t kRefW = 1920;
inline constexpr int32_t kRefH = 1080;
inline constexpr int32_t kLeftX = 56;
inline constexpr int32_t kLeftY = 56;
inline constexpr int32_t kLeftW = 660;
inline constexpr int32_t kLeftH = 968;
inline constexpr int32_t kRightX = 1394;
inline constexpr int32_t kRightY = 56;
inline constexpr int32_t kRightW = 470;
inline constexpr int32_t kRightH = 532;

inline constexpr Rgba kColBg        {8,   14,  22,  214}; // rgba(8,14,22,0.84)
inline constexpr Rgba kColBorder    {120, 190, 230, 56};  // rgba(120,190,230,0.22)
inline constexpr Rgba kColText      {232, 241, 247, 255}; // #E8F1F7
inline constexpr Rgba kColMuted     {143, 166, 182, 255}; // #8FA6B6
inline constexpr Rgba kColCyan      {79,  209, 255, 255}; // #4FD1FF
inline constexpr Rgba kColAmber     {255, 181, 71,  255}; // #FFB547
inline constexpr Rgba kColGreen     {91,  227, 154, 255}; // #5BE39A
inline constexpr Rgba kColRed       {255, 107, 107, 255}; // #FF6B6B
inline constexpr Rgba kColCard      {16,  26,  40,  190};
inline constexpr Rgba kColCardDark  {10,  18,  28,  210};
inline constexpr Rgba kColGraphBg   {6,   11,  18,  210};

inline Rgba BlendPixel(Rgba dst, Rgba src) {
    if (src.a == 255) return src;
    if (src.a == 0) return dst;
    const uint32_t sa = src.a;
    const uint32_t da = 255u - sa;
    return Rgba{
        static_cast<uint8_t>((dst.r * da + src.r * sa + 127u) / 255u),
        static_cast<uint8_t>((dst.g * da + src.g * sa + 127u) / 255u),
        static_cast<uint8_t>((dst.b * da + src.b * sa + 127u) / 255u),
        dst.a,
    };
}

inline Rgba WithAlpha(Rgba c, uint8_t alpha) {
    c.a = alpha;
    return c;
}

inline const uint8_t* ExtraGlyphRows(uint32_t cp) {
    static constexpr uint8_t kPlus[7]   = {0x00, 0x04, 0x04, 0x1F, 0x04, 0x04, 0x00};
    static constexpr uint8_t kComma[7]  = {0x00, 0x00, 0x00, 0x00, 0x0C, 0x04, 0x08};
    static constexpr uint8_t kLess[7]   = {0x02, 0x04, 0x08, 0x10, 0x08, 0x04, 0x02};
    static constexpr uint8_t kEqual[7]  = {0x00, 0x00, 0x1F, 0x00, 0x1F, 0x00, 0x00};
    static constexpr uint8_t kLBrack[7] = {0x0E, 0x08, 0x08, 0x08, 0x08, 0x08, 0x0E};
    static constexpr uint8_t kRBrack[7] = {0x0E, 0x02, 0x02, 0x02, 0x02, 0x02, 0x0E};
    static constexpr uint8_t kMidDot[7] = {0x00, 0x00, 0x00, 0x0C, 0x0C, 0x00, 0x00};
    static constexpr uint8_t kUnder[7]  = {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1F};
    switch (cp) {
        case '+': return kPlus;
        case ',': return kComma;
        case '<': return kLess;
        case '=': return kEqual;
        case '[': return kLBrack;
        case ']': return kRBrack;
        case '*': case 0x00B7u: return kMidDot;
        case '_': return kUnder;
        default: break;
    }
    char ascii = ' ';
    if (cp < 128u) {
        ascii = static_cast<char>(cp);
    } else {
        switch (cp) {
            case 0x00E1u: case 0x00C1u: ascii = 'A'; break;
            case 0x00E9u: case 0x00C9u: ascii = 'E'; break;
            case 0x00EDu: case 0x00CDu: ascii = 'I'; break;
            case 0x00F3u: case 0x00D3u: ascii = 'O'; break;
            case 0x00FAu: case 0x00DAu: case 0x00FCu: case 0x00DCu: ascii = 'U'; break;
            case 0x00F1u: case 0x00D1u: ascii = 'N'; break;
            default: ascii = ' '; break;
        }
    }
    return T8::FpsHud::GlyphRows(ascii);
}

inline uint32_t NextUtf8Codepoint(const char*& p) {
    const uint8_t b0 = static_cast<uint8_t>(*p);
    if (b0 == 0) return 0;
    ++p;
    if ((b0 & 0x80u) == 0u) return b0;
    if ((b0 & 0xE0u) == 0xC0u && p[0] != '\0') {
        const uint8_t b1 = static_cast<uint8_t>(*p++);
        return ((b0 & 0x1Fu) << 6) | (b1 & 0x3Fu);
    }
    if ((b0 & 0xF0u) == 0xE0u && p[0] != '\0' && p[1] != '\0') {
        const uint8_t b1 = static_cast<uint8_t>(*p++);
        const uint8_t b2 = static_cast<uint8_t>(*p++);
        return ((b0 & 0x0Fu) << 12) | ((b1 & 0x3Fu) << 6) | (b2 & 0x3Fu);
    }
    return '?';
}

inline int32_t MeasureTextPx(const char* text, int32_t scale) {
    if (!text || !text[0]) return 0;
    int32_t count = 0;
    const char* p = text;
    while (*p != '\0') {
        (void)NextUtf8Codepoint(p);
        ++count;
    }
    return (count > 0) ? (count * 6 - 1) * scale : 0;
}

class Canvas {
public:
    Canvas(Rgba* buf, int32_t w, int32_t h) : buf_(buf), w_(w), h_(h) {}

    void Clear(Rgba col) {
        std::fill(buf_, buf_ + static_cast<size_t>(w_) * h_, col);
    }

    void PutPixel(int32_t x, int32_t y, Rgba col) {
        if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
        Rgba& dst = buf_[static_cast<size_t>(y) * w_ + x];
        dst = BlendPixel(dst, col);
    }

    void FillRect(int32_t x, int32_t y, int32_t w, int32_t h, Rgba col) {
        const int32_t x0 = std::max<int32_t>(0, x);
        const int32_t y0 = std::max<int32_t>(0, y);
        const int32_t x1 = std::min<int32_t>(w_, x + w);
        const int32_t y1 = std::min<int32_t>(h_, y + h);
        for (int32_t py = y0; py < y1; ++py) {
            Rgba* row = buf_ + static_cast<size_t>(py) * w_;
            for (int32_t px = x0; px < x1; ++px) {
                row[px] = BlendPixel(row[px], col);
            }
        }
    }

    void StrokeRect(int32_t x, int32_t y, int32_t w, int32_t h, Rgba col) {
        if (w <= 0 || h <= 0) return;
        FillRect(x, y, w, 1, col);
        if (h > 1) FillRect(x, y + h - 1, w, 1, col);
        if (h > 2) {
            FillRect(x, y + 1, 1, h - 2, col);
            if (w > 1) FillRect(x + w - 1, y + 1, 1, h - 2, col);
        }
    }

    void DrawLine(int32_t x0, int32_t y0, int32_t x1, int32_t y1, int32_t thickness, Rgba col) {
        const int32_t dx = std::abs(x1 - x0);
        const int32_t dy = std::abs(y1 - y0);
        const int32_t steps = std::max<int32_t>({1, dx, dy});
        const int32_t half = thickness / 2;
        for (int32_t i = 0; i <= steps; ++i) {
            const int32_t px = x0 + ((x1 - x0) * i) / steps;
            const int32_t py = y0 + ((y1 - y0) * i) / steps;
            FillRect(px - half, py - half, thickness, thickness, col);
        }
    }

    void DrawDashedHLine(int32_t x0, int32_t x1, int32_t y, int32_t dash, int32_t gap, Rgba col) {
        if (x1 < x0) std::swap(x0, x1);
        for (int32_t x = x0; x <= x1; x += dash + gap) {
            const int32_t seg = std::min(dash, x1 - x + 1);
            FillRect(x, y, seg, 1, col);
        }
    }

    void DrawDashedVLine(int32_t x, int32_t y0, int32_t y1, int32_t dash, int32_t gap, Rgba col) {
        if (y1 < y0) std::swap(y0, y1);
        for (int32_t y = y0; y <= y1; y += dash + gap) {
            const int32_t seg = std::min(dash, y1 - y + 1);
            FillRect(x, y, 1, seg, col);
        }
    }

    void DrawText(int32_t x, int32_t y, const char* text, int32_t scale, Rgba col, int32_t max_w = 10000) {
        if (!text || scale <= 0) return;
        int32_t cx = x;
        const int32_t limit = x + max_w;
        const char* p = text;
        while (*p != '\0') {
            const uint32_t cp = NextUtf8Codepoint(p);
            if (cx + 5 * scale > limit) break;
            const uint8_t* rows = ExtraGlyphRows(cp);
            for (int32_t gy = 0; gy < 7; ++gy) {
                const uint8_t row = rows[gy];
                for (int32_t gx = 0; gx < 5; ++gx) {
                    if (row & (1u << (4 - gx))) {
                        FillRect(cx + gx * scale, y + gy * scale, scale, scale, col);
                    }
                }
            }
            cx += 6 * scale;
        }
    }

    void DrawTextRight(int32_t right_x, int32_t y, const char* text, int32_t scale, Rgba col) {
        const int32_t tw = MeasureTextPx(text, scale);
        DrawText(right_x - tw, y, text, scale, col);
    }

    void DrawTextWrapped(int32_t x, int32_t y, int32_t max_w, int32_t max_lines,
                         const char* text, int32_t scale, Rgba col) {
        if (!text || scale <= 0 || max_lines <= 0) return;
        const int32_t adv = 6 * scale;
        const int32_t chars_per_line = std::max(1, max_w / adv);
        const int32_t line_h = 9 * scale;
        std::string s(text);
        size_t pos = 0;
        for (int32_t line = 0; line < max_lines && pos < s.size(); ++line) {
            while (pos < s.size() && s[pos] == ' ') ++pos;
            if (pos >= s.size()) break;
            size_t take = 0;
            size_t last_space = std::string::npos;
            size_t scan = pos;
            int32_t glyph_count = 0;
            while (scan < s.size() && glyph_count < chars_per_line) {
                const size_t char_start = scan;
                const char* cp_ptr = s.c_str() + scan;
                (void)NextUtf8Codepoint(cp_ptr);
                scan = static_cast<size_t>(cp_ptr - s.c_str());
                if (s[char_start] == ' ') last_space = char_start;
                ++glyph_count;
                take = scan - pos;
            }
            if (pos + take < s.size() && last_space != std::string::npos && last_space > pos) {
                take = last_space - pos;
            }
            std::string sub = s.substr(pos, take);
            DrawText(x, y + line * line_h, sub.c_str(), scale, col, max_w);
            pos += take;
        }
    }

    void DrawPill(int32_t x, int32_t y, int32_t w, int32_t h, Rgba bg, Rgba border,
                  const char* text, int32_t scale, Rgba fg) {
        FillRect(x, y, w, h, bg);
        StrokeRect(x, y, w, h, border);
        const int32_t tw = MeasureTextPx(text, scale);
        const int32_t tx = x + std::max(2, (w - tw) / 2);
        const int32_t ty = y + std::max(1, (h - 7 * scale) / 2);
        DrawText(tx, ty, text, scale, fg, w - 4);
    }

private:
    Rgba* buf_;
    int32_t w_;
    int32_t h_;
};

inline void DrawLeftPanel(const TuneMenuUiSnapshot& snap, std::vector<Rgba>& buf) {
    buf.resize(static_cast<size_t>(kLeftW) * kLeftH);
    Canvas c(buf.data(), kLeftW, kLeftH);
    c.Clear(kColBg);
    c.StrokeRect(0, 0, kLeftW, kLeftH, kColBorder);

    // Top 6px cyan bar
    c.FillRect(0, 0, kLeftW, 6, kColCyan);

    const bool es = (snap.ui_lang == 1u);

    // Header
    c.DrawText(22, 20, es ? "AJUSTES EN VIVO" : "LIVE SETTINGS", 3, kColText);
    c.DrawText(22, 50, es ? "MASS EFFECT * NRO MANUAL * LOS CAMBIOS NO LLEGAN AL BANCO"
                          : "MASS EFFECT * MANUAL NRO * CHANGES DO NOT AFFECT BENCH", 1, kColMuted, 440);
    c.DrawPill(kLeftW - 156, 22, 134, 28, WithAlpha(kColAmber, 42), WithAlpha(kColAmber, 120),
               es ? "BANCO EN PAUSA" : "BENCH PAUSED", 1, kColAmber);

    c.FillRect(20, 74, kLeftW - 40, 1, kColBorder);

    // L/R Section Tabs
    const int32_t tab_y = 86;
    c.DrawPill(20, tab_y + 4, 28, 24, WithAlpha(kColMuted, 30), WithAlpha(kColMuted, 90), "L", 2, kColMuted);
    c.DrawPill(kLeftW - 48, tab_y + 4, 28, 24, WithAlpha(kColMuted, 30), WithAlpha(kColMuted, 90), "R", 2, kColMuted);
    const int32_t tabs_x0 = 54;
    const int32_t tabs_w = kLeftW - 108;
    const uint32_t sec_n = std::max(1u, snap.section_count);
    const int32_t tab_w = tabs_w / static_cast<int32_t>(sec_n);
    for (uint32_t i = 0; i < snap.section_count; ++i) {
        const int32_t tx = tabs_x0 + static_cast<int32_t>(i) * tab_w;
        const bool active = (i == snap.active_section);
        if (active) {
            c.FillRect(tx + 2, tab_y, tab_w - 4, 32, WithAlpha(kColCyan, 36));
            c.FillRect(tx + 2, tab_y + 30, tab_w - 4, 2, kColCyan);
        }
        const int32_t tw = MeasureTextPx(snap.sections[i].label, 1);
        const int32_t lx = tx + std::max(2, (tab_w - tw) / 2);
        c.DrawText(lx, tab_y + 12, snap.sections[i].label, 1, active ? kColCyan : kColMuted, tab_w - 4);
    }

    // Presets row + modified counter pill
    const int32_t pre_y = 132;
    const char* preset_names_en[4] = {"ORIGINAL", "LIGHT", "HANDHELD", "CUSTOM"};
    const char* preset_names_es[4] = {"ORIGINAL", "LIGERO", "PORTATIL", "PERSONALIZADO"};
    const char* const* preset_names = es ? preset_names_es : preset_names_en;
    int32_t px = 20;
    for (uint8_t p = 0; p < 4; ++p) {
        const bool active = (snap.active_preset == p);
        const int32_t pw = MeasureTextPx(preset_names[p], 1) + 22;
        const Rgba accent = (p == TUNE_MENU_PRESET_ORIGINAL) ? kColText
                            : (p == TUNE_MENU_PRESET_PERFORMANCE) ? kColCyan
                            : (p == TUNE_MENU_PRESET_PORTABLE) ? kColGreen
                            : kColAmber;
        c.DrawPill(px, pre_y, pw, 26,
                   active ? WithAlpha(accent, 48) : WithAlpha(kColCard, 180),
                   active ? WithAlpha(accent, 180) : kColBorder,
                   preset_names[p], 1, active ? accent : kColMuted);
        px += pw + 8;
    }
    char mod_buf[32];
    std::snprintf(mod_buf, sizeof(mod_buf), "%u MOD", snap.diff_from_original_count);
    const bool any_mod = snap.diff_from_original_count > 0;
    c.DrawPill(kLeftW - 96, pre_y, 76, 26,
               any_mod ? WithAlpha(kColCyan, 42) : WithAlpha(kColCard, 180),
               any_mod ? WithAlpha(kColCyan, 160) : kColBorder,
               mod_buf, 1, any_mod ? kColCyan : kColMuted);

    // Settings rows (~62px each)
    const int32_t list_y0 = 174;
    const int32_t row_h = 62;
    const int32_t row_gap = 8;
    const int32_t max_rows = 8;
    uint32_t start_idx = 0;
    if (snap.active_item >= static_cast<uint32_t>(max_rows)) {
        start_idx = snap.active_item - static_cast<uint32_t>(max_rows) + 1;
    }
    for (int32_t r = 0; r < max_rows; ++r) {
        const uint32_t idx = start_idx + static_cast<uint32_t>(r);
        if (idx >= snap.item_count) break;
        const TuneMenuUiItem& it = snap.items[idx];
        const bool sel = (idx == snap.active_item);
        const int32_t ry = list_y0 + r * (row_h + row_gap);
        const int32_t rx = 20;
        const int32_t rw = kLeftW - 40;

        c.FillRect(rx, ry, rw, row_h, sel ? WithAlpha(kColCyan, 28) : kColCard);
        c.StrokeRect(rx, ry, rw, row_h, sel ? WithAlpha(kColCyan, 130) : WithAlpha(kColBorder, 90));
        if (sel) {
            c.FillRect(rx, ry, 4, row_h, kColCyan);
        }

        // Title + cyan dot if modified
        int32_t tx = rx + 14;
        if (it.is_modified) {
            c.FillRect(tx, ry + 16, 7, 7, kColCyan);
            tx += 14;
        }
        c.DrawText(tx, ry + 12, it.label, 2, kColText, 300);

        // Badges row under label
        int32_t bx = rx + 14;
        const int32_t by = ry + 38;
        if (!it.hot_apply) {
            c.DrawPill(bx, by, 92, 16, WithAlpha(kColAmber, 38), WithAlpha(kColAmber, 130),
                       es ? "AL RECARGAR" : "ON RELOAD", 1, kColAmber);
            bx += 98;
        }
        if (!it.verified) {
            c.DrawPill(bx, by, 100, 16, WithAlpha(kColMuted, 28), WithAlpha(kColMuted, 80),
                       es ? "SIN COMPROBAR" : "UNVERIFIED", 1, kColMuted);
            bx += 106;
        }
        if (it.delta_active) {
            const int32_t dw = MeasureTextPx(it.delta_text, 1) + 14;
            c.DrawPill(bx, by, dw, 16, WithAlpha(kColGreen, 44), WithAlpha(kColGreen, 160),
                       it.delta_text, 1, kColGreen);
        }

        // Right-side control widget
        const int32_t wx_right = rx + rw - 14;
        if (it.kind == TUNE_MENU_KIND_BOOL) {
            const int32_t sw = 74;
            const int32_t sh = 26;
            const int32_t sx = wx_right - sw;
            const int32_t sy = ry + (row_h - sh) / 2;
            const Rgba track_bg = it.bool_val ? WithAlpha(kColCyan, 56) : WithAlpha(kColMuted, 32);
            const Rgba track_bd = it.bool_val ? WithAlpha(kColCyan, 190) : WithAlpha(kColMuted, 90);
            c.FillRect(sx, sy, sw, sh, track_bg);
            c.StrokeRect(sx, sy, sw, sh, track_bd);
            if (it.bool_val) {
                c.DrawText(sx + 10, sy + 9, "ON", 1, kColCyan);
                c.FillRect(sx + sw - 22, sy + 4, 18, sh - 8, kColCyan);
            } else {
                c.FillRect(sx + 4, sy + 4, 18, sh - 8, kColMuted);
                c.DrawText(sx + 34, sy + 9, "OFF", 1, kColMuted);
            }
        } else if (it.kind == TUNE_MENU_KIND_ENUM) {
            const int32_t nopt = std::clamp<int32_t>(it.enum_count, 1, TUNE_MENU_MAX_ENUM_OPTS);
            const int32_t total_w = 240;
            const int32_t seg_w = total_w / nopt;
            const int32_t sx0 = wx_right - total_w;
            const int32_t sy = ry + 17;
            for (int32_t k = 0; k < nopt; ++k) {
                const bool on = (k == it.enum_index);
                c.DrawPill(sx0 + k * seg_w, sy, seg_w - 3, 28,
                           on ? WithAlpha(kColCyan, 56) : WithAlpha(kColCardDark, 210),
                           on ? WithAlpha(kColCyan, 200) : kColBorder,
                           it.enum_labels[k], 1, on ? kColCyan : kColMuted);
            }
        } else if (std::strcmp(it.key, "DynResFixedPct") == 0 && std::strcmp(it.value_str, "AUTO") == 0) {
            c.DrawPill(wx_right - 130, ry + 17, 130, 28,
                       WithAlpha(kColMuted, 28), WithAlpha(kColMuted, 110),
                       "AUTO (50-100%)", 1, kColMuted);
        } else {
            const int32_t bar_w = 152;
            const int32_t bx0 = wx_right - bar_w - 58;
            const int32_t by0 = ry + 27;
            const float span = std::max(0.0001f, it.float_max - it.float_min);
            const float ratio = std::clamp((it.float_val - it.float_min) / span, 0.0f, 1.0f);
            const int32_t fill_w = static_cast<int32_t>(std::round(ratio * static_cast<float>(bar_w)));
            c.FillRect(bx0, by0, bar_w, 8, WithAlpha(kColMuted, 48));
            if (fill_w > 0) c.FillRect(bx0, by0, fill_w, 8, kColCyan);
            const int32_t thumb_x = std::clamp(bx0 + fill_w - 4, bx0, bx0 + bar_w - 8);
            c.FillRect(thumb_x, by0 - 4, 8, 16, kColText);
            c.DrawTextRight(wx_right, ry + 23, it.value_str, 2, kColText);
        }
    }

    // Description box
    const int32_t desc_y = 758;
    const int32_t desc_h = 136;
    c.FillRect(20, desc_y, kLeftW - 40, desc_h, kColCardDark);
    c.StrokeRect(20, desc_y, kLeftW - 40, desc_h, kColBorder);
    if (snap.active_item < snap.item_count) {
        const TuneMenuUiItem& cur = snap.items[snap.active_item];
        c.DrawText(34, desc_y + 12, cur.label, 2, kColCyan, kLeftW - 68);
        c.DrawTextWrapped(34, desc_y + 36, kLeftW - 68, 3, cur.description, 2, kColText);
    }
    if (snap.pending_reload_count > 0) {
        char pend[64];
        std::snprintf(pend, sizeof(pend),
                      es ? "AL RECARGAR: %u AJUSTE(S) PENDIENTES" : "ON RELOAD: %u PENDING CHANGE(S)",
                      snap.pending_reload_count);
        c.DrawText(34, desc_y + desc_h - 22, pend, 1, kColAmber);
    } else if (snap.config_error) {
        c.DrawText(34, desc_y + desc_h - 22,
                   es ? "AVISO: NO SE PUDO GUARDAR TUNE_MENU.CFG" : "WARNING: FAILED TO SAVE TUNE_MENU.CFG",
                   1, kColRed);
    }

    // Button footer
    const int32_t foot_y = 910;
    c.FillRect(20, foot_y - 8, kLeftW - 40, 1, kColBorder);
    struct Hint { const char* key; const char* act; Rgba col; };
    const Hint hints[5] = {
        {"+", es ? "ELEGIR" : "SELECT", kColText},
        {"A", es ? "CAMBIAR" : "CHANGE", kColCyan},
        {"Y", es ? "RESTAURAR" : "RESET", kColAmber},
        {"X", "PRESETS", kColGreen},
        {"L3+R3", es ? "CERRAR" : "CLOSE", kColMuted},
    };
    int32_t hx = 20;
    for (const auto& h : hints) {
        const int32_t kw = MeasureTextPx(h.key, 1) + 12;
        c.DrawPill(hx, foot_y + 6, kw, 22, WithAlpha(h.col, 32), WithAlpha(h.col, 140), h.key, 1, h.col);
        hx += kw + 6;
        c.DrawText(hx, foot_y + 13, h.act, 1, kColMuted);
        hx += MeasureTextPx(h.act, 1) + 14;
    }
}

inline void DrawRightPanel(const TuneMenuUiSnapshot& snap, std::vector<Rgba>& buf) {
    buf.resize(static_cast<size_t>(kRightW) * kRightH);
    Canvas c(buf.data(), kRightW, kRightH);
    c.Clear(kColBg);
    c.StrokeRect(0, 0, kRightW, kRightH, kColBorder);
    c.FillRect(0, 0, kRightW, 4, kColCyan);

    const bool es = (snap.ui_lang == 1u);

    // Header: LIVE * 2S AVG  +  [green dot] SCENE
    c.DrawText(18, 18, es ? "EN VIVO * MEDIA 2 S" : "LIVE * 2S AVG", 1, kColMuted);
    const int32_t scene_w = MeasureTextPx(snap.scene, 1);
    c.FillRect(kRightW - 28 - scene_w - 14, 17, 8, 8, kColGreen);
    c.DrawTextRight(kRightW - 18, 18, snap.scene, 1, kColText);

    // Big ms + FPS + delta vs Original
    char ms_buf[32] = "--.- MS";
    char fps_buf[32] = "--.- FPS";
    if (snap.has_avg) {
        std::snprintf(ms_buf, sizeof(ms_buf), "%.1f MS", snap.avg_ms);
        std::snprintf(fps_buf, sizeof(fps_buf), "%.1f FPS", snap.avg_fps);
    }
    c.DrawText(18, 42, ms_buf, 4, kColText);
    c.DrawText(18, 80, fps_buf, 2, kColCyan);

    if (snap.has_delta_ms) {
        char d_buf[48];
        std::snprintf(d_buf, sizeof(d_buf), "%+.1f MS (%+.1f%%)", snap.delta_ms, snap.delta_ms_pct);
        const Rgba dcol = (snap.delta_ms <= 0.0) ? kColGreen : kColRed;
        c.DrawTextRight(kRightW - 18, 48, d_buf, 2, dcol);
        c.DrawTextRight(kRightW - 18, 72, "VS ORIGINAL", 1, kColMuted);
    } else if (snap.has_baseline) {
        char b_buf[32];
        std::snprintf(b_buf, sizeof(b_buf), "BASE %.1f MS", snap.baseline_ms);
        c.DrawTextRight(kRightW - 18, 56, b_buf, 1, kColMuted);
    }

    // 10s telemetry graph
    const int32_t gx = 18;
    const int32_t gy = 112;
    const int32_t gw = kRightW - 36;
    const int32_t gh = 186;
    c.FillRect(gx, gy, gw, gh, kColGraphBg);
    c.StrokeRect(gx, gy, gw, gh, kColBorder);

    double y_max = 50.0;
    if (snap.has_baseline) y_max = std::max(y_max, snap.baseline_ms * 1.2);
    for (uint32_t i = 0; i < snap.point_count; ++i) {
        y_max = std::max(y_max, static_cast<double>(snap.points[i].ms) * 1.15);
    }
    y_max = std::min(y_max, 250.0);

    auto map_y = [&](double ms) -> int32_t {
        const double t = std::clamp(ms / y_max, 0.0, 1.0);
        return gy + gh - 8 - static_cast<int32_t>(std::round(t * static_cast<double>(gh - 16)));
    };

    // Grid horizontal lines + 33.3ms reference
    const int32_t y_33 = map_y(33.333);
    c.DrawDashedHLine(gx + 1, gx + gw - 2, y_33, 4, 4, WithAlpha(kColMuted, 95));
    c.DrawText(gx + 6, std::max(gy + 4, y_33 - 10), "33.3", 1, kColMuted);

    // Original baseline white dashed line
    if (snap.has_baseline) {
        const int32_t y_base = map_y(snap.baseline_ms);
        c.DrawDashedHLine(gx + 1, gx + gw - 2, y_base, 6, 4, WithAlpha(kColText, 165));
        c.DrawTextRight(gx + gw - 6, std::max(gy + 4, y_base - 10), "ORIG", 1, WithAlpha(kColText, 200));
    }

    const double t_end = (snap.point_count > 0)
                             ? std::max(snap.now_s, snap.points[snap.point_count - 1].t_s)
                             : snap.now_s;
    const double t_start = t_end - 10.0;
    auto map_x = [&](double t_s) -> int32_t {
        const double u = std::clamp((t_s - t_start) / 10.0, 0.0, 1.0);
        return gx + 4 + static_cast<int32_t>(std::round(u * static_cast<double>(gw - 8)));
    };

    // Change markers (vertical amber lines)
    for (uint32_t i = 0; i < snap.marker_count; ++i) {
        if (snap.markers[i].t_s < t_start || snap.markers[i].t_s > t_end) continue;
        const int32_t mx = map_x(snap.markers[i].t_s);
        c.DrawDashedVLine(mx, gy + 2, gy + gh - 3, 4, 3, WithAlpha(kColAmber, 200));
        c.DrawText(std::clamp(mx + 3, gx + 4, gx + gw - 70), gy + 6 + static_cast<int32_t>(i % 2u) * 10,
                   snap.markers[i].label, 1, kColAmber, 68);
    }

    // Live cyan line
    if (snap.point_count >= 2) {
        for (uint32_t i = 1; i < snap.point_count; ++i) {
            const int32_t x0 = map_x(snap.points[i - 1].t_s);
            const int32_t y0 = map_y(snap.points[i - 1].ms);
            const int32_t x1 = map_x(snap.points[i].t_s);
            const int32_t y1 = map_y(snap.points[i].ms);
            c.DrawLine(x0, y0, x1, y1, 2, kColCyan);
        }
    }
    c.DrawText(gx + 6, gy + gh - 12, "-10 S", 1, kColMuted);
    c.DrawTextRight(gx + gw - 6, gy + gh - 12, es ? "AHORA" : "NOW", 1, kColMuted);

    // 3 Resource bars: CPU main, CPU * CP, GPU with white mark at 33.3ms
    const int32_t bars_y0 = 320;
    const int32_t track_x = 120;
    const int32_t track_w = 240;
    const int32_t bar_h = 16;
    const int32_t bar_step = 42;
    const double bar_max_ms = 45.0;
    const int32_t mark_33_x = track_x + static_cast<int32_t>(std::round((33.333 / bar_max_ms) * track_w));

    struct BarRow { const char* name; double val; Rgba col; };
    const BarRow rows[3] = {
        {"CPU MAIN", snap.has_avg ? snap.avg_cpu_main_ms : 0.0, kColCyan},
        {"CPU * CP", snap.has_avg ? snap.avg_cpu_cp_ms   : 0.0, kColAmber},
        {"GPU",      snap.has_avg ? snap.avg_gpu_ms      : 0.0, kColGreen},
    };
    c.DrawText(mark_33_x - 16, bars_y0 - 13, "33.3MS", 1, WithAlpha(kColText, 190));
    for (int32_t b = 0; b < 3; ++b) {
        const int32_t by = bars_y0 + b * bar_step;
        c.DrawText(18, by + 3, rows[b].name, 1, kColMuted);
        c.FillRect(track_x, by, track_w, bar_h, kColGraphBg);
        c.StrokeRect(track_x, by, track_w, bar_h, WithAlpha(kColBorder, 100));
        const double frac = std::clamp(rows[b].val / bar_max_ms, 0.0, 1.0);
        const int32_t fw = static_cast<int32_t>(std::round(frac * track_w));
        if (fw > 0) c.FillRect(track_x + 1, by + 1, std::max(1, fw - 2), bar_h - 2, rows[b].col);
        c.FillRect(mark_33_x, by - 2, 2, bar_h + 4, kColText);
        char vb[24];
        std::snprintf(vb, sizeof(vb), "%.1f MS", rows[b].val);
        c.DrawTextRight(kRightW - 18, by + 1, vb, 2, kColText);
    }

    // Footer: draws/pub + % vs Original
    const int32_t foot_y = 456;
    c.FillRect(18, foot_y, kRightW - 36, 1, kColBorder);
    c.DrawText(18, foot_y + 16, "DRAWS/PUB", 1, kColMuted);
    char dr_buf[32] = "--";
    if (snap.has_avg) {
        std::snprintf(dr_buf, sizeof(dr_buf), "%.0f", snap.avg_draws);
    }
    c.DrawText(18, foot_y + 34, dr_buf, 3, kColText);

    if (snap.has_delta_draws) {
        char dp_buf[32];
        std::snprintf(dp_buf, sizeof(dp_buf), "%+.1f%% VS ORIG", snap.delta_draws_pct);
        const Rgba dcol = (snap.delta_draws_pct <= 0.0) ? kColGreen : kColRed;
        c.DrawTextRight(kRightW - 18, foot_y + 38, dp_buf, 2, dcol);
    } else {
        c.DrawTextRight(kRightW - 18, foot_y + 42, es ? "SIN BASE ORIG" : "NO ORIG BASE", 1, kColMuted);
    }
}

inline void PackPanelToStaging(const std::vector<Rgba>& src, int32_t src_w, int32_t src_h,
                                 int32_t dst_x, int32_t dst_y, int32_t dst_w, int32_t dst_h,
                                 bool is_bgra, uint8_t* dst_base) {
    for (int32_t y = 0; y < dst_h; ++y) {
        const int32_t sy = (src_h == dst_h) ? y : std::min(src_h - 1, (y * src_h) / dst_h);
        const Rgba* srow = src.data() + static_cast<size_t>(sy) * src_w;
        uint8_t* drow = dst_base + static_cast<size_t>(y) * dst_w * 4u;
        for (int32_t x = 0; x < dst_w; ++x) {
            const int32_t sx = (src_w == dst_w) ? x : std::min(src_w - 1, (x * src_w) / dst_w);
            const Rgba p = srow[sx];
            T8::FpsHud::PackPixel(drow + static_cast<size_t>(x) * 4u, p.r, p.g, p.b, p.a, is_bgra);
        }
    }
    (void)dst_x;
    (void)dst_y;
}

inline RenderResult Rasterize(const TuneMenuUiSnapshot& snap, uint32_t extent_w, uint32_t extent_h,
                              bool is_bgra, uint8_t* mapped_staging, size_t staging_capacity) {
    RenderResult res{};
    if (!mapped_staging || extent_w == 0 || extent_h == 0) return res;
    if (!snap.open && !snap.hud_only) return res;

    const double sx = std::min(1.0, static_cast<double>(extent_w) / static_cast<double>(kRefW));
    const double sy = std::min(1.0, static_cast<double>(extent_h) / static_cast<double>(kRefH));
    const double scale = std::min(sx, sy);

    thread_local std::vector<Rgba> scratch;
    uint32_t offset = 0;

    auto emit_panel = [&](int32_t ref_x, int32_t ref_y, int32_t ref_w, int32_t ref_h, auto draw_fn) {
        int32_t dx = static_cast<int32_t>(std::round(ref_x * scale));
        int32_t dy = static_cast<int32_t>(std::round(ref_y * scale));
        int32_t dw = std::max(1, static_cast<int32_t>(std::round(ref_w * scale)));
        int32_t dh = std::max(1, static_cast<int32_t>(std::round(ref_h * scale)));
        if (dx + dw > static_cast<int32_t>(extent_w)) dw = std::max(1, static_cast<int32_t>(extent_w) - dx);
        if (dy + dh > static_cast<int32_t>(extent_h)) dh = std::max(1, static_cast<int32_t>(extent_h) - dy);
        if (dx < 0 || dy < 0 || dx >= static_cast<int32_t>(extent_w) || dy >= static_cast<int32_t>(extent_h)) return;
        const size_t bytes = static_cast<size_t>(dw) * static_cast<size_t>(dh) * 4u;
        if (static_cast<size_t>(offset) + bytes > staging_capacity) return;

        draw_fn(snap, scratch);
        PackPanelToStaging(scratch, ref_w, ref_h, dx, dy, dw, dh, is_bgra, mapped_staging + offset);
        res.regions[res.region_count++] = CopyRegion{offset, dx, dy, static_cast<uint32_t>(dw), static_cast<uint32_t>(dh)};
        offset += static_cast<uint32_t>(bytes);
    };

    if (snap.open) {
        emit_panel(kLeftX, kLeftY, kLeftW, kLeftH, DrawLeftPanel);
    }
    emit_panel(kRightX, kRightY, kRightW, kRightH, DrawRightPanel);

    if (res.region_count > 0) {
        res.active = true;
        res.total_bytes = offset;
    }
    return res;
}

}  // namespace T4660::TuneOverlay
