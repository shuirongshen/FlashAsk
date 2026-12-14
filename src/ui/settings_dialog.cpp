#include "ui/settings_dialog.h"

#ifdef _WIN32

#include "platform/autostart.h"
#include "platform/hotkey.h"
#include "platform/utf8.h"
#include "platform/window_focus.h"
#include "security/credential_store.h"
#include "ui/theme.h"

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
constexpr int kIdSaveBtn = 1008;
constexpr int kIdCancelBtn = 1009;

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
    bool done = false;
    bool key_modified = false;
    HWND edit_key = nullptr;
    HWND combo_hotkey = nullptr;
    HWND combo_theme = nullptr;
    HWND chk_autostart = nullptr;
    HFONT font = nullptr;
    HBRUSH bg_brush = nullptr;
    HBRUSH input_brush = nullptr;
};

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
        case WM_COMMAND: {
            if (!st) break;
            int id = LOWORD(wp);
            int code = HIWORD(wp);

            if (id == kIdApiKeyEdit && code == EN_CHANGE) {
                st->key_modified = true;
                return 0;
            }
            if (id == kIdGetKeyBtn) {
                platform::OpenExternalUrlSafe("https://platform.deepseek.com/");
                return 0;
            }
            if (id == kIdDelKeyBtn) {
                security::CredentialStore::DeleteApiKey();
                SetWindowTextW(st->edit_key, L"");
                st->key_modified = false;
                MessageBoxW(hwnd, L"已从 Windows 凭据管理器中删除 API Key。", L"FlashAsk", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            if (id == kIdClearHistBtn) {
                if (MessageBoxW(hwnd,
                                L"确定要清空所有本地聊天记录及附件吗？此操作不可撤销。",
                                L"清空历史记录", MB_YESNO | MB_ICONWARNING) == IDYES) {
                    st->result.clear_history_requested = true;
                    MessageBoxW(hwnd, L"已标记清空本地历史记录，点击“保存”后生效。", L"FlashAsk", MB_OK | MB_ICONINFORMATION);
                }
                return 0;
            }
            if (id == kIdSaveBtn) {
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
                        security::CredentialStore::SaveApiKey(key);
                        SecureZeroMemory(key.data(), key.size());
                    }
                    if (!wkey.empty()) {
                        SecureZeroMemory(wkey.data(), wkey.size() * sizeof(wchar_t));
                    }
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
                platform::SetAutostartEnabled(autostart);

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
    int h = S(320);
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
    HWND lbl1 = CreateWindowW(L"STATIC", L"DeepSeek API Key（加密保存于系统凭据管理器）：",
                              WS_CHILD | WS_VISIBLE, S(18), y, S(390), S(20), dlg, nullptr, hinst, nullptr);
    set_font(lbl1);
    y += S(24);

    st.edit_key = CreateWindowExW(
        WS_EX_CLIENTEDGE, L"EDIT", L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL | ES_PASSWORD,
        S(18), y, S(260), S(26), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdApiKeyEdit)), hinst, nullptr);
    set_font(st.edit_key);

    if (security::CredentialStore::HasApiKey()) {
        SendMessageW(st.edit_key, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(L"已保存密钥（输入新密钥可覆盖）"));
    } else {
        SendMessageW(st.edit_key, EM_SETCUEBANNER, TRUE,
                     reinterpret_cast<LPARAM>(L"sk-..."));
    }

    HWND btn_get = CreateWindowW(L"BUTTON", L"获取密钥", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                 S(284), y, S(64), S(26), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdGetKeyBtn)), hinst, nullptr);
    HWND btn_del = CreateWindowW(L"BUTTON", L"删除", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                 S(354), y, S(54), S(26), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdDelKeyBtn)), hinst, nullptr);
    set_font(btn_get);
    set_font(btn_del);
    y += S(40);

    HWND lbl2 = CreateWindowW(L"STATIC", L"全局唤醒快捷键：", WS_CHILD | WS_VISIBLE,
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

    HWND lbl3 = CreateWindowW(L"STATIC", L"界面主题：", WS_CHILD | WS_VISIBLE,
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

    st.chk_autostart = CreateWindowW(L"BUTTON", L"开机自动启动（后台托盘常驻，无需管理员权限）",
                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
                                     S(18), y, S(390), S(22), dlg, reinterpret_cast<HMENU>(static_cast<intptr_t>(kIdAutostartChk)), hinst, nullptr);
    set_font(st.chk_autostart);
    SendMessageW(st.chk_autostart, BM_SETCHECK, platform::IsAutostartEnabled() ? BST_CHECKED : BST_UNCHECKED, 0);
    y += S(38);

    HWND btn_clear = CreateWindowW(L"BUTTON", L"清空本地历史记录", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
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
