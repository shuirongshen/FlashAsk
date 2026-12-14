#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <shellapi.h>

#include <string>

namespace flashask::platform {

class TrayIcon {
public:
    static constexpr UINT kTrayCallbackMsg = WM_APP + 101;
    static constexpr UINT kTrayIconId = 1;

    static constexpr UINT kCmdShowHide = 40001;
    static constexpr UINT kCmdNewChat = 40002;
    static constexpr UINT kCmdCaptureFullScreen = 40003;
    static constexpr UINT kCmdSettings = 40004;
    static constexpr UINT kCmdExit = 40005;

    TrayIcon() = default;
    ~TrayIcon();

    TrayIcon(const TrayIcon&) = delete;
    TrayIcon& operator=(const TrayIcon&) = delete;

    bool Create(HWND hwnd, HICON icon, const std::wstring& tooltip);
    void Destroy();
    void ShowContextMenu(HWND hwnd, bool window_visible);
    void ShowBalloon(const std::wstring& title, const std::wstring& message);

private:
    NOTIFYICONDATAW nid_{};
    bool created_ = false;
};

}  // namespace flashask::platform

#endif
