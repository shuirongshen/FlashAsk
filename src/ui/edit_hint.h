#pragma once

#include "ui/theme.h"
#include <commctrl.h>

namespace flashask::ui {

inline void PaintEditHint(HWND edit, HDC print_dc, const ThemePalette& palette,
                          const wchar_t* text, int inset) {
    HDC dc = print_dc ? print_dc : GetDC(edit);
    if (!dc) return;
    RECT rect{};
    GetClientRect(edit, &rect);
    rect.left += inset;
    int saved = SaveDC(dc);
    SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(edit, WM_GETFONT, 0, 0)));
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, ToColorRef(palette.icon_muted));
    DrawTextW(dc, text, -1, &rect, DT_TOP | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    RestoreDC(dc, saved);
    if (!print_dc) ReleaseDC(edit, dc);
}

// Native cue banners use system gray even when the edit background is dark.
// The containing window owns both this state and the palette for the edit's lifetime.
struct EditHint {
    const wchar_t* text = L"";
    const ThemePalette* palette = nullptr;
    bool composing = false;

    void Attach(HWND edit, const ThemePalette& theme, const wchar_t* hint) {
        palette = &theme;
        text = hint;
        SetWindowSubclass(edit, Proc, 0, reinterpret_cast<DWORD_PTR>(this));
    }

    static LRESULT CALLBACK Proc(HWND edit, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
        auto& hint = *reinterpret_cast<EditHint*>(data);
        if (msg == WM_IME_STARTCOMPOSITION || msg == WM_IME_ENDCOMPOSITION) {
            hint.composing = msg == WM_IME_STARTCOMPOSITION;
            InvalidateRect(edit, nullptr, TRUE);
        }
        LRESULT result = DefSubclassProc(edit, msg, wp, lp);
        if ((msg == WM_PAINT || msg == WM_PRINTCLIENT) && !hint.composing && !GetWindowTextLengthW(edit)) {
            RECT rect{};
            SendMessageW(edit, EM_GETRECT, 0, reinterpret_cast<LPARAM>(&rect));
            PaintEditHint(edit, msg == WM_PRINTCLIENT ? reinterpret_cast<HDC>(wp) : nullptr,
                          *hint.palette, hint.text, rect.left);
        }
        return result;
    }
};

}  // namespace flashask::ui
