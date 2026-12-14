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

HMONITOR ActiveMonitor() {
    if (HMONITOR mon = MonitorFromWindow(GetForegroundWindow(), MONITOR_DEFAULTTONULL)) return mon;
    POINT cursor{};
    return GetCursorPos(&cursor) ? MonitorFromPoint(cursor, MONITOR_DEFAULTTONEAREST)
                                 : MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY);
}

RECT WakeWindowBounds(const RECT& work, UINT dpi, int logical_width, int logical_height) {
    const int work_width = work.right - work.left;
    const int work_height = work.bottom - work.top;
    const int margin = MulDiv(12, dpi, 96);
    const int width = std::clamp(MulDiv(logical_width, dpi, 96), 1, std::max(1, work_width - 2 * margin));
    const int height = std::clamp(MulDiv(logical_height, dpi, 96), 1, std::max(1, work_height - 2 * margin));
    const int bottom_gap = std::min(std::max(margin, MulDiv(work_height, 7, 100)), (work_height - height) / 2);
    const int left = work.left + (work_width - width) / 2;
    const int bottom = work.bottom - bottom_gap;
    return {left, bottom - height, left + width, bottom};
}

void PlaceWakeWindow(HWND hwnd, HMONITOR mon, int logical_width, int logical_height) {
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) {
        mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        if (!GetMonitorInfoW(mon, &mi)) return;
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

    RECT rect = WakeWindowBounds(mi.rcWork, dpi, logical_width, logical_height);
    SetWindowPos(hwnd, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top,
                 SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOCOPYBITS);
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
