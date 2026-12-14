#include "platform/tray.h"

#ifdef _WIN32

#include <strsafe.h>

namespace flashask::platform {

TrayIcon::~TrayIcon() {
    Destroy();
}

bool TrayIcon::Create(HWND hwnd, HICON icon, const std::wstring& tooltip) {
    Destroy();
    ZeroMemory(&nid_, sizeof(nid_));
    nid_.cbSize = sizeof(NOTIFYICONDATAW);
    nid_.hWnd = hwnd;
    nid_.uID = kTrayIconId;
    nid_.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid_.uCallbackMessage = kTrayCallbackMsg;
    nid_.hIcon = icon;
    StringCchCopyW(nid_.szTip, ARRAYSIZE(nid_.szTip), tooltip.c_str());

    created_ = Shell_NotifyIconW(NIM_ADD, &nid_) != FALSE;
    return created_;
}

void TrayIcon::Destroy() {
    if (created_) {
        Shell_NotifyIconW(NIM_DELETE, &nid_);
        created_ = false;
    }
}

void TrayIcon::ShowContextMenu(HWND hwnd, bool window_visible) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;

    AppendMenuW(menu, MF_STRING, kCmdShowHide, window_visible ? L"隐藏 FlashAsk" : L"显示 FlashAsk");
    AppendMenuW(menu, MF_STRING, kCmdNewChat, L"新建对话\tCtrl+N");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdSettings, L"设置...");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kCmdExit, L"退出");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, nullptr);
    PostMessageW(hwnd, WM_NULL, 0, 0);
    DestroyMenu(menu);
}

void TrayIcon::ShowBalloon(const std::wstring& title, const std::wstring& message) {
    if (!created_) return;
    NOTIFYICONDATAW info = nid_;
    info.uFlags = NIF_INFO;
    info.dwInfoFlags = NIIF_INFO;
    StringCchCopyW(info.szInfoTitle, ARRAYSIZE(info.szInfoTitle), title.c_str());
    StringCchCopyW(info.szInfo, ARRAYSIZE(info.szInfo), message.c_str());
    Shell_NotifyIconW(NIM_MODIFY, &info);
}

}  // namespace flashask::platform

#endif
