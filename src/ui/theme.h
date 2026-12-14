#pragma once

#include <cstdint>

#ifdef _WIN32
#include <d2d1.h>
#include <windows.h>
#endif

namespace flashask::ui {

struct ThemePalette {
    uint32_t bg_window = 0xFFFFFF;
    uint32_t bg_rail = 0xF7F8FA;
    uint32_t bg_surface = 0xF7F8FA;
    uint32_t bg_sidebar = 0xF3F4F6;
    uint32_t bg_user_bubble = 0xEEF3FF;
    uint32_t bg_code = 0xF5F6F8;
    uint32_t bg_thinking = 0xF8F9FB;
    uint32_t bg_input = 0xF9FAFB;
    uint32_t bg_hover = 0xECEEF2;
    uint32_t bg_active_pill = 0xE8F0FE;
    uint32_t border = 0xE5E7EB;
    uint32_t border_focus = 0x2563EB;
    uint32_t text_primary = 0x111827;
    uint32_t text_secondary = 0x6B7280;
    uint32_t text_thinking = 0x4B5563;
    uint32_t icon_muted = 0x9CA3AF;
    uint32_t icon_normal = 0x4B5563;
    uint32_t accent = 0x2563EB;
    uint32_t accent_hover = 0x1D4ED8;
    uint32_t danger = 0xDC2626;
    uint32_t chip_bg = 0xEBF2FF;
    uint32_t chip_text = 0x1E40AF;
    bool is_dark = false;
};

inline ThemePalette LightPalette() {
    return ThemePalette{};
}

inline ThemePalette DarkPalette() {
    ThemePalette p;
    p.bg_window = 0x16181D;
    p.bg_rail = 0x121418;
    p.bg_surface = 0x1C1F26;
    p.bg_sidebar = 0x14161B;
    p.bg_user_bubble = 0x22304A;
    p.bg_code = 0x1E222B;
    p.bg_thinking = 0x1B1E25;
    p.bg_input = 0x1E2128;
    p.bg_hover = 0x262B36;
    p.bg_active_pill = 0x1E2F4D;
    p.border = 0x2B303B;
    p.border_focus = 0x4F86F7;
    p.text_primary = 0xECEFF4;
    p.text_secondary = 0x9CA3AF;
    p.text_thinking = 0x9AA4B2;
    p.icon_muted = 0x646B7A;
    p.icon_normal = 0x9CA3AF;
    p.accent = 0x4F86F7;
    p.accent_hover = 0x3B73E6;
    p.danger = 0xEF4444;
    p.chip_bg = 0x1E2D47;
    p.chip_text = 0x93C5FD;
    p.is_dark = true;
    return p;
}

#ifdef _WIN32
inline D2D1_COLOR_F ToD2DColor(uint32_t rgb, float alpha = 1.0f) {
    float r = static_cast<float>((rgb >> 16) & 0xFF) / 255.0f;
    float g = static_cast<float>((rgb >> 8) & 0xFF) / 255.0f;
    float b = static_cast<float>(rgb & 0xFF) / 255.0f;
    return D2D1::ColorF(r, g, b, alpha);
}

inline COLORREF ToColorRef(uint32_t rgb) {
    return RGB((rgb >> 16) & 0xFF, (rgb >> 8) & 0xFF, rgb & 0xFF);
}
#endif

}  // namespace flashask::ui
