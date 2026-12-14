#pragma once

#include <cstdint>

#ifdef _WIN32
#include <d2d1.h>
#include <windows.h>
#endif

namespace flashask::ui {

struct ThemePalette {
    uint32_t bg_window = 0xF7F7F7;
    uint32_t bg_surface = 0xECECEC;
    uint32_t bg_sidebar = 0xF7F7F7;
    uint32_t bg_user_bubble = 0xECECEC;
    uint32_t bg_code = 0xEDEDED;
    uint32_t bg_thinking = 0xF1F1F1;
    uint32_t bg_input = 0xF0F0F0;
    uint32_t bg_hover = 0xE3E3E3;
    uint32_t bg_active_pill = 0xE8E8E8;
    uint32_t border = 0xDBDBDB;
    uint32_t text_primary = 0x262626;
    uint32_t text_secondary = 0x666666;
    uint32_t text_thinking = 0x676767;
    uint32_t icon_muted = 0x727272;
    uint32_t icon_normal = 0x616161;
    uint32_t accent = 0x262626;
    uint32_t accent_hover = 0x404040;
    uint32_t danger = 0xB9362A;
    uint32_t chip_bg = 0xEBEBEB;
    uint32_t chip_text = 0x494949;
    bool is_dark = false;
};

inline ThemePalette LightPalette() {
    return ThemePalette{};
}

inline ThemePalette DarkPalette() {
    ThemePalette p;
    p.bg_window = 0x1C1C1C;
    p.bg_surface = 0x262626;
    p.bg_sidebar = 0x1C1C1C;
    p.bg_user_bubble = 0x333333;
    p.bg_code = 0x262626;
    p.bg_thinking = 0x242424;
    p.bg_input = 0x292929;
    p.bg_hover = 0x383838;
    p.bg_active_pill = 0x3D3D3D;
    p.border = 0x404040;
    p.text_primary = 0xEDEDED;
    p.text_secondary = 0xAAAAAA;
    p.text_thinking = 0xACACAC;
    p.icon_muted = 0xA0A0A0;
    p.icon_normal = 0xBEBEBE;
    p.accent = 0xF5F5F5;
    p.accent_hover = 0xDADADA;
    p.danger = 0xFF8980;
    p.chip_bg = 0x393939;
    p.chip_text = 0xE2E2E2;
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
