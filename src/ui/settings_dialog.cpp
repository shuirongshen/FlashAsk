#include "ui/settings_dialog.h"

#ifdef _WIN32

#include "platform/autostart.h"
#include "platform/hotkey.h"
#include "platform/utf8.h"
#include "platform/window_focus.h"
#include "security/credential_store.h"
#include "ui/theme.h"
#include "ui/edit_hint.h"

#include <commctrl.h>
#include <dwmapi.h>
#include <string>

namespace flashask::ui {

namespace {

constexpr int kIdApiKeyEdit = 1001;
constexpr int kIdGetKeyBtn = 1002;
constexpr int kIdDelKeyBtn = 1003;
constexpr int kIdHotkeyCombo = 1004;
constexpr int kIdThemeCombo = 1005;
constexpr int kIdAutostartChk = 1006;
constexpr int kIdClearHistBtn = 1007;
constexpr int kIdHistoryImageDetailChk = 1008;
constexpr int kIdSaveBtn = IDOK;
constexpr int kIdCancelBtn = IDCANCEL;
constexpr wchar_t kAutostartLabel[] = L"登录 Windows 后在托盘启动";
constexpr wchar_t kHistoryImageDetailLabel[] = L"旧图片用低精度识别（最近两条带图消息除外）";

struct HotkeyPreset {
    uint32_t mods;
    uint32_t vk;
    const wchar_t* label;
};

constexpr HotkeyPreset kPresets[] = {
    {MOD_ALT, VK_SPACE, L"Alt + Space（默认）"},
    {MOD_ALT | MOD_SHIFT, VK_SPACE, L"Alt + Shift + Space"},
    {MOD_CONTROL | MOD_ALT, VK_SPACE, L"Ctrl + Alt + Space"},
    {MOD_ALT, 'Q', L"Alt + Q"},
    {MOD_CONTROL | MOD_SHIFT, 'A', L"Ctrl + Shift + A"}
};

struct DialogState {
    SettingsResult result;
    ThemePalette palette = LightPalette();
    EditHint key_hint;
    bool done = false;
    bool key_modified = false;
    bool delete_key = false;
    HWND edit_key = nullptr;
    HWND combo_hotkey = nullptr;
    HWND combo_theme = nullptr;
    HWND chk_autostart = nullptr;
    HWND chk_history_image_detail = nullptr;
    HFONT font = nullptr;
    HBRUSH bg_brush = nullptr;
    HBRUSH input_brush = nullptr;
};

void DrawDarkCheckbox(const DialogState& state, const NMCUSTOMDRAW& draw, const wchar_t* label) {
    int saved = SaveDC(draw.hdc);
    if (!saved) return;
    FillRect(draw.hdc, &draw.rc, state.bg_brush);
    int dpi = platform::GetWindowDpiSafe(draw.hdr.hwndFrom);
    int size = MulDiv(14, dpi, 96);
    int top = draw.rc.top + (draw.rc.bottom - draw.rc.top - size) / 2;
    RECT square{draw.rc.left, top, draw.rc.left + size, top + size};
    bool checked = SendMessageW(draw.hdr.hwndFrom, BM_GETCHECK, 0, 0) == BST_CHECKED;
    UINT flags = DFCS_BUTTONCHECK;
    if (checked) flags |= DFCS_CHECKED;
    if (draw.uItemState & CDIS_SELECTED) flags |= DFCS_PUSHED;
    if (draw.uItemState & CDIS_DISABLED) flags |= DFCS_INACTIVE;
    DrawFrameControl(draw.hdc, &square, DFC_BUTTON, flags);

    RECT text = draw.rc;
    text.left = square.right + MulDiv(6, dpi, 96);
    if (state.font) SelectObject(draw.hdc, state.font);
    SetBkMode(draw.hdc, TRANSPARENT);
    SetTextColor(draw.hdc, ToColorRef(draw.uItemState & CDIS_DISABLED
                                        ? state.palette.text_secondary : state.palette.text_primary));
    DrawTextW(draw.hdc, label, -1, &text, DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
    if ((draw.uItemState & CDIS_FOCUS) &&
        !(SendMessageW(draw.hdr.hwndFrom, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
        SIZE extent{};
        GetTextExtentPoint32W(draw.hdc, label, lstrlenW(label), &extent);
        int text_top = text.top + (text.bottom - text.top - extent.cy) / 2;
        RECT focus{text.left - 1, text_top - 1, text.left + extent.cx + 1, text_top + extent.cy + 1};
        DrawFocusRect(draw.hdc, &focus);
    }
    RestoreDC(draw.hdc, saved);
}

LRESULT CALLBACK SettingsWndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    auto* st = reinterpret_cast<DialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));

    switch (msg) {
        case WM_ERASEBKGND:
            if (st && st->bg_brush) {
                HDC dc = reinterpret_cast<HDC>(wp);
                RECT rc{};
                GetClientRect(hwnd, &rc);
                FillRect(dc, &rc, st->bg_brush);
                return 1;
            }
            break;
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
            if (st && st->bg_brush) {
                HDC dc = reinterpret_cast<HDC>(wp);
                SetTextColor(dc, ToColorRef(st->palette.text_primary));
                SetBkColor(dc, ToColorRef(st->palette.bg_window));
                return reinterpret_cast<LRESULT>(st->bg_brush);
            }
            break;
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX:
            if (st && st->input_brush) {
                HDC dc = reinterpret_cast<HDC>(wp);
                SetTextColor(dc, ToColorRef(st->palette.text_primary));
                SetBkColor(dc, ToColorRef(st->palette.bg_input));
                return reinterpret_cast<LRESULT>(st->input_brush);
            }
            break;
        case WM_NOTIFY: {
            const auto* header = reinterpret_cast<const NMHDR*>(lp);
            if (st && st->palette.is_dark && header->code == NM_CUSTOMDRAW &&
                (header->hwndFrom == st->chk_autostart || header->hwndFrom == st->chk_history_image_detail)) {
                const auto& draw = *reinterpret_cast<const NMCUSTOMDRAW*>(lp);
                if (draw.dwDrawStage == CDDS_PREPAINT) {
                    DrawDarkCheckbox(*st, draw, header->hwndFrom == st->chk_autostart
                        ? kAutostartLabel : kHistoryImageDetailLabel);
                    return CDRF_SKIPDEFAULT;
                }
            }
            break;
        }
        case WM_COMMAND: {
            if (!st) break;
            int id = LOWORD(wp);
            int code = HIWORD(wp);

            if (id == kIdApiKeyEdit && code == EN_CHANGE) {
                InvalidateRect(st->edit_key, nullptr, TRUE);
                if (st->delete_key) st->key_hint.text = L"已保留密钥";
                st->key_modified = true;
                st->delete_key = false;
                SetDlgItemTextW(hwnd, kIdDelKeyBtn, L"删除");
                return 0;
            }
            if (id == kIdGetKeyBtn) {
                platform::OpenExternalUrlSafe("https://platform.deepseek.com/");
                return 0;
            }
            if (id == kIdDelKeyBtn) {
                bool pending = !st->delete_key;
                SetWindowTextW(st->edit_key, L"");
                st->key_modified = false;
                st->delete_key = pending;
                SetDlgItemTextW(hwnd, kIdDelKeyBtn, pending ? L"撤销" : L"删除");
                st->key_hint.text = pending ? L"保存后删除密钥" : L"已保留密钥";
                InvalidateRect(st->edit_key, nullptr, TRUE);
                return 0;
            }
            if (id == kIdClearHistBtn) {
                if (st->result.clear_history_requested) {
                    st->result.clear_history_requested = false;
                    SetDlgItemTextW(hwnd, kIdClearHistBtn, L"清空历史记录");
                    return 0;
                }
                if (MessageBoxW(hwnd,
                                L"保存设置后将删除本地对话、附件和预览缓存，同时清空当前草稿。确定继续吗？",
                                L"清空历史记录", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
                    st->result.clear_history_requested = true;
                    SetDlgItemTextW(hwnd, kIdClearHistBtn, L"撤销清空历史");
                }
                return 0;
            }
            if (id == kIdSaveBtn) {
                bool key_ok = true;
                if (st->delete_key) key_ok = security::CredentialStore::DeleteApiKey();
                if (st->key_modified) {
                    int len = GetWindowTextLengthW(st->edit_key);
                    std::wstring wkey(static_cast<size_t>(len), L'\0');
                    if (len > 0) {
                        GetWindowTextW(st->edit_key, wkey.data(), len + 1);
                    }
                    std::string key = utf8::FromWide(wkey);
                    while (!key.empty() && (key.front() == ' ' || key.front() == '\t')) key.erase(key.begin());
                    while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) key.pop_back();
                    if (!key.empty()) {
                        key_ok = security::CredentialStore::SaveApiKey(key);
                        SecureZeroMemory(key.data(), key.size());
                    }
                    if (!wkey.empty()) {
                        SecureZeroMemory(wkey.data(), wkey.size() * sizeof(wchar_t));
                    }
                }

                if (!key_ok) {
                    MessageBoxW(hwnd, L"无法更新 Windows 凭据，请检查后重试。", L"FlashAsk", MB_ICONERROR);
                    return 0;
                }

                int hk_idx = static_cast<int>(SendMessageW(st->combo_hotkey, CB_GETCURSEL, 0, 0));
                if (hk_idx >= 0 && hk_idx < static_cast<int>(ARRAYSIZE(kPresets))) {
                    st->result.settings.hotkey_modifiers = kPresets[hk_idx].mods;
                    st->result.settings.hotkey_vk = kPresets[hk_idx].vk;
                }

                int th_idx = static_cast<int>(SendMessageW(st->combo_theme, CB_GETCURSEL, 0, 0));
                if (th_idx == 0) {
                    st->result.settings.follow_system_theme = true;
                    st->result.settings.dark_theme = platform::IsSystemDarkMode();
                } else if (th_idx == 1) {
                    st->result.settings.follow_system_theme = false;
                    st->result.settings.dark_theme = false;
                } else {
                    st->result.settings.follow_system_theme = false;
                    st->result.settings.dark_theme = true;
                }

                bool autostart = (SendMessageW(st->chk_autostart, BM_GETCHECK, 0, 0) == BST_CHECKED);
                st->result.settings.autostart = autostart;
                st->result.settings.low_detail_history_images =
                    SendMessageW(st->chk_history_image_detail, BM_GETCHECK, 0, 0) == BST_CHECKED;
                if (autostart != platform::IsAutostartEnabled() && !platform::SetAutostartEnabled(autostart)) {
                    st->result.settings.autostart = platform::IsAutostartEnabled();
                    MessageBoxW(hwnd, L"开机启动设置未能更改。", L"FlashAsk", MB_ICONWARNING);
                }

                st->result.saved = true;
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (id == kIdCancelBtn) {
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        }
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE && st) {
                st->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (st) st->done = true;
            DestroyWindow(hwnd);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

SettingsResult ShowSettingsDialog(HWND parent, const AppSettings& current_settings) {
    static bool class_registered = false;
    HINSTANCE hinst = GetModuleHandleW(nullptr);
    constexpr const wchar_t* kClassName = L"FlashAskSettingsWindow";

    if (!class_registered) {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = SettingsWndProc;
        wc.hInstance = hinst;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hbrBackground = nullptr;
        wc.lpszClassName = kClassName;
        RegisterClassExW(&wc);
        class_registered = true;
    }

    DialogState st;
    st.result.settings = current_settings;
    bool is_dark = current_settings.follow_system_theme
        ? platform::IsSystemDarkMode()
        : current_settings.dark_theme;
    st.palette = is_dark ? DarkPalette() : LightPalette();
    st.bg_brush = CreateSolidBrush(ToColorRef(st.palette.bg_window));
    st.input_brush = CreateSolidBrush(ToColorRef(st.palette.bg_input));

    UINT dpi = platform::GetWindowDpiSafe(parent);
    auto S = [dpi](int v) { return MulDiv(v, static_cast<int>(dpi), 96); };

    int w = S(440);
    int h = S(380);
    RECT pr{};
    if (parent && GetWindowRect(parent, &pr)) {
        pr.left = pr.left + ((pr.right - pr.left) - w) / 2;
        pr.top = pr.top + ((pr.bottom - pr.top) - h) / 2;
    } else {
        pr.left = 200;
        pr.top = 200;
    }

    HWND dlg = CreateWindowExW(
        WS_EX_DLGMODALFRAME | WS_EX_TOPMOST,
        kClassName,
        L"FlashAsk 设置",
        WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
        pr.left, pr.top, w, h,
        parent, nullptr, hinst, nullptr);
    if (!dlg) {
        if (st.bg_brush) DeleteObject(st.bg_brush);
        if (st.input_brush) DeleteObject(st.input_brush);
        return st.result;
    }

    BOOL dark_attr = is_dark ? TRUE : FALSE;
    DwmSetWindowAttribute(dlg, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark_attr, sizeof(dark_attr));
    DWORD corner = 2 /* DWMWCP_ROUND */;
    DwmSetWindowAttribute(dlg, 33 /* DWMWA_WINDOW_CORNER_PREFERENCE */, &corner, sizeof(corner));

    SetWindowLongPtrW(dlg, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&st));

    st.font = CreateFontW(-S(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                          DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                          CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_SWISS, L"Microsoft YaHei UI");

    auto set_font = [&](HWND ctrl) {
        if (ctrl && st.font) SendMessageW(ctrl, WM_SETFONT, reinterpret_cast<WPARAM>(st.font), TRUE);
    };

    int y = S(16);
    HWND lbl1 = CreateWindowW(L"STATIC", L"DeepSeek 密钥   ·   保存在 Windows 凭据管理器",
                              WS_CHILD | WS_VISIBLE, S(18), y, S(390), S(20), dlg, nullptr, hinst, nullptr);
    set_font(lbl1);
    y += S(24);

    st.edit_key = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD,
        S(18), y, S(260), S(26), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdApiKeyEdit)), hinst, nullptr);
    set_font(st.edit_key);

    st.key_hint.Attach(st.edit_key, st.palette, security::CredentialStore::HasApiKey()
                       ? L"已保存密钥（输入新密钥可覆盖）" : L"sk-…");

    HWND btn_get = CreateWindowW(L"BUTTON", L"获取密钥", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                 S(284), y, S(64), S(26), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdGetKeyBtn)), hinst, nullptr);
    HWND btn_del = CreateWindowW(L"BUTTON", L"删除", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                 S(354), y, S(54), S(26), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdDelKeyBtn)), hinst, nullptr);
    set_font(btn_get);
    set_font(btn_del);
    y += S(40);

    HWND lbl2 = CreateWindowW(L"STATIC", L"唤醒快捷键", WS_CHILD | WS_VISIBLE,
                              S(18), y + S(3), S(120), S(20), dlg, nullptr, hinst, nullptr);
    set_font(lbl2);
    st.combo_hotkey = CreateWindowW(L"COMBOBOX", L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                    S(144), y, S(264), S(160), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdHotkeyCombo)), hinst, nullptr);
    set_font(st.combo_hotkey);
    int sel_hk = 0;
    for (int i = 0; i < static_cast<int>(ARRAYSIZE(kPresets)); ++i) {
        SendMessageW(st.combo_hotkey, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(kPresets[i].label));
        if (kPresets[i].mods == current_settings.hotkey_modifiers &&
            kPresets[i].vk == current_settings.hotkey_vk) {
            sel_hk = i;
        }
    }
    SendMessageW(st.combo_hotkey, CB_SETCURSEL, sel_hk, 0);
    y += S(38);

    HWND lbl3 = CreateWindowW(L"STATIC", L"外观", WS_CHILD | WS_VISIBLE,
                              S(18), y + S(3), S(120), S(20), dlg, nullptr, hinst, nullptr);
    set_font(lbl3);
    st.combo_theme = CreateWindowW(L"COMBOBOX", L"",
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
                                   S(144), y, S(264), S(120), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdThemeCombo)), hinst, nullptr);
    set_font(st.combo_theme);
    SendMessageW(st.combo_theme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"跟随系统"));
    SendMessageW(st.combo_theme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"浅色主题"));
    SendMessageW(st.combo_theme, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"深色主题"));
    int sel_th = current_settings.follow_system_theme ? 0 : (current_settings.dark_theme ? 2 : 1);
    SendMessageW(st.combo_theme, CB_SETCURSEL, sel_th, 0);
    y += S(38);

    st.chk_autostart = CreateWindowW(L"BUTTON", kAutostartLabel,
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                     S(18), y, S(390), S(22), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdAutostartChk)), hinst, nullptr);
    set_font(st.chk_autostart);
    SendMessageW(st.chk_autostart, BM_SETCHECK, platform::IsAutostartEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
    y += S(28);

    st.chk_history_image_detail = CreateWindowW(L"BUTTON", kHistoryImageDetailLabel,
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        S(18), y, S(390), S(22), dlg,
        reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdHistoryImageDetailChk)), hinst, nullptr);
    set_font(st.chk_history_image_detail);
    SendMessageW(st.chk_history_image_detail, BM_SETCHECK,
                 current_settings.low_detail_history_images ? BST_CHECKED : BST_UNCHECKED, 0);
    y += S(38);

    HWND note = CreateWindowW(L"STATIC", L"发送时，问题和相关截图会提交给 DeepSeek，并保存在本机。",
                              WS_CHILD | WS_VISIBLE, S(18), y, S(400), S(36), dlg, nullptr, hinst, nullptr);
    set_font(note);
    y += S(42);
    HWND btn_clear = CreateWindowW(L"BUTTON", L"清空历史记录", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                   S(18), y, S(136), S(28), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdClearHistBtn)), hinst, nullptr);
    HWND btn_save = CreateWindowW(L"BUTTON", L"保存", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                                  S(254), y, S(74), S(28), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdSaveBtn)), hinst, nullptr);
    HWND btn_cancel = CreateWindowW(L"BUTTON", L"取消", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                    S(334), y, S(74), S(28), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdCancelBtn)), hinst, nullptr);
    set_font(btn_clear);
    set_font(btn_save);
    set_font(btn_cancel);

    InvalidateRect(dlg, nullptr, TRUE);
    if (parent) EnableWindow(parent, FALSE);

    SetFocus(st.edit_key);
    MSG m{};
    while (!st.done && GetMessageW(&m, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &m)) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    }

    if (parent) {
        EnableWindow(parent, TRUE);
        SetForegroundWindow(parent);
    }
    if (st.font) DeleteObject(st.font);
    if (st.bg_brush) DeleteObject(st.bg_brush);
    if (st.input_brush) DeleteObject(st.input_brush);
    return st.result;
}

}  // namespace flashask::ui

#endif
