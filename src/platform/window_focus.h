#pragma once

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace flashask::platform {

// Tracks the previously focused window so hiding FlashAsk restores focus cleanly.
class FocusRestorer {
public:
    void CapturePreviousForeground(HWND self_hwnd);
    void BringToFront(HWND self_hwnd);
    void RestorePrevious(HWND self_hwnd);

private:
    HWND prev_hwnd_ = nullptr;
};

// Uses the foreground window's display, falling back to the pointer.
HMONITOR ActiveMonitor();
RECT WakeWindowBounds(const RECT& work, UINT dpi, int logical_width, int logical_height);
void PlaceWakeWindow(HWND hwnd, HMONITOR monitor, int logical_width, int logical_height);

// Returns DPI for the given window (falls back to 96 on older systems).
UINT GetWindowDpiSafe(HWND hwnd);

// Detects whether Windows is currently using dark mode for apps.
bool IsSystemDarkMode();

// Opens a validated http:// or https:// URL in the user's default browser.
bool OpenExternalUrlSafe(const char* utf8_url);

}  // namespace flashask::platform
#endif
