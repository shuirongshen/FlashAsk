#include "platform/window_focus.h"

#ifdef _WIN32

#include "platform/utf8.h"

#include <shellapi.h>

#include <algorithm>

namespace flashask::platform {

void FocusRestorer::CapturePreviousForeground(HWND self_hwnd) {
    HWND fg = GetForegroundWindow();
    if (fg && fg != self_hwnd && !IsChild(self_hwnd, fg)) {
        prev_hwnd_ = fg;
    }
}

void FocusRestorer::BringToFront(HWND self_hwnd) {
    HWND fg = GetForegroundWindow();
    DWORD fg_tid = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    DWORD cur_tid = GetCurrentThreadId();
    bool attached = false;
    if (fg_tid != 0 && fg_tid != cur_tid) {
        attached = AttachThreadInput(fg_tid, cur_tid, TRUE) != FALSE;
    }

    ShowWindow(self_hwnd, SW_SHOW);
    SetWindowPos(self_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(self_hwnd);
    BringWindowToTop(self_hwnd);
    SetActiveWindow(self_hwnd);

    if (attached) {
        AttachThreadInput(fg_tid, cur_tid, FALSE);
    }
}

void FocusRestorer::RestorePrevious(HWND self_hwnd) {
    ShowWindow(self_hwnd, SW_HIDE);
    if (prev_hwnd_ && IsWindow(prev_hwnd_) && IsWindowVisible(prev_hwnd_)) {
        SetForegroundWindow(prev_hwnd_);
    }
    prev_hwnd_ = nullptr;
}

UINT GetWindowDpiSafe(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    static auto fn = reinterpret_cast<GetDpiForWindowFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    if (fn && hwnd) {
        UINT dpi = fn(hwnd);
        if (dpi > 0) return dpi;
    }
    HDC dc = GetDC(hwnd);
    UINT dpi = dc ? static_cast<UINT>(GetDeviceCaps(dc, LOGPIXELSX)) : 96;
    if (dc) ReleaseDC(hwnd, dc);
    return dpi > 0 ? dpi : 96;
}

void CenterWindowOnActiveMonitor(HWND hwnd, int logical_width, int logical_height) {
    POINT cursor{};
    GetCursorPos(&cursor);
    HMONITOR mon = MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST);

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    RECT work = {0, 0, 1280, 720};
    if (GetMonitorInfoW(mon, &mi)) {
        work = mi.rcWork;
    }

    // Query DPI of target monitor (Shcore GetDpiForMonitor if available)
    UINT dpi = GetWindowDpiSafe(hwnd);
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    static HMODULE shcore = LoadLibraryW(L"shcore.dll");
    static auto get_mon_dpi = shcore
        ? reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(shcore, "GetDpiForMonitor"))
        : nullptr;
    if (get_mon_dpi && mon) {
        UINT dx = 96, dy = 96;
        if (SUCCEEDED(get_mon_dpi(mon, 0 /* MDT_EFFECTIVE_DPI */, &dx, &dy)) && dx > 0) {
            dpi = dx;
        }
    }

    int phys_w = MulDiv(logical_width, static_cast<int>(dpi), 96);
    int phys_h = MulDiv(logical_height, static_cast<int>(dpi), 96);

    int work_w = work.right - work.left;
    int work_h = work.bottom - work.top;
    phys_w = std::min(phys_w, std::max(320, work_w - 32));
    phys_h = std::min(phys_h, std::max(240, work_h - 32));

    int x = work.left + (work_w - phys_w) / 2;
    int y = work.top + (work_h - phys_h) / 3;  // Slightly above vertical center like Spotlight/Everything

    SetWindowPos(hwnd, HWND_TOPMOST, x, y, phys_w, phys_h, SWP_NOACTIVATE);
}

bool IsSystemDarkMode() {
    HKEY hkey = nullptr;
    if (RegOpenKeyExW(
            HKEY_CURRENT_USER,
            L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
            0, KEY_READ, &hkey) != ERROR_SUCCESS) {
        return false;
    }
    DWORD val = 1;
    DWORD size = sizeof(val);
    LONG rc = RegQueryValueExW(hkey, L"AppsUseLightTheme", nullptr, nullptr,
                               reinterpret_cast<LPBYTE>(&val), &size);
    RegCloseKey(hkey);
    return (rc == ERROR_SUCCESS && val == 0);
}

bool OpenExternalUrlSafe(const char* utf8_url) {
    if (!utf8_url || !utf8::IsSafeHttpUrl(utf8_url)) {
        return false;
    }
    std::wstring wide = utf8::ToWide(utf8_url);
    HINSTANCE res = ShellExecuteW(nullptr, L"open", wide.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<intptr_t>(res) > 32;
}

}  // namespace flashask::platform

#endif
