#ifdef _WIN32

#include "platform/crash_log.h"
#include "platform/utf8.h"
#include "platform/win_raii.h"
#include "storage/database.h"
#include "ui/main_window.h"

#include <objbase.h>
#include <shlobj.h>
#include <windows.h>

#include <filesystem>
#include <string>

namespace {

std::string ResolveDatabasePath() {
    PWSTR appdata = nullptr;
    std::filesystem::path dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appdata)) && appdata) {
        dir = std::filesystem::path(appdata) / L"FlashAsk";
        CoTaskMemFree(appdata);
    } else {
        wchar_t exe[MAX_PATH] = {};
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        dir = std::filesystem::path(exe).parent_path() / L"data";
    }
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return flashask::utf8::FromWide((dir / L"flashask.db").wstring());
}

void EnablePerMonitorDpiAwareness() {
    using SetDpiCtxFn = BOOL(WINAPI*)(DPI_AWARENESS_CONTEXT);
    auto fn = reinterpret_cast<SetDpiCtxFn>(
        GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"));
    if (fn) {
        fn(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    } else {
        SetProcessDPIAware();
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE hinst, HINSTANCE, PWSTR cmd_line, int) {
    // 1. Single-instance guard
    flashask::platform::UniqueHandle instance_mutex(
        CreateMutexW(nullptr, TRUE, L"Local\\FlashAsk_SingleInstance_Mutex_v1"));
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND existing = FindWindowW(L"FlashAskMainWindow", nullptr);
        if (existing) {
            PostMessageW(existing, flashask::ui::MainWindow::kMsgWakeExisting, 0, 0);
        }
        return 0;
    }

    flashask::platform::InitCrashLogging();
    EnablePerMonitorDpiAwareness();

    HRESULT com_hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    bool com_inited = SUCCEEDED(com_hr);

    bool start_hidden = (cmd_line && wcsstr(cmd_line, L"--minimized") != nullptr);

    flashask::storage::Database db;
    std::string db_err;
    if (!db.Open(ResolveDatabasePath(), &db_err)) {
        MessageBoxW(nullptr,
                    flashask::utf8::ToWide("无法初始化本地数据库：" + db_err).c_str(),
                    L"FlashAsk", MB_OK | MB_ICONERROR);
        if (com_inited) CoUninitialize();
        return 1;
    }
    db.RecoverInterruptedStreams();

    {
        flashask::ui::MainWindow main_win(db);
        if (!main_win.Create(hinst, start_hidden)) {
            if (com_inited) CoUninitialize();
            return 1;
        }

        MSG msg{};
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (main_win.HandleShortcut(msg)) continue;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    db.Close();
    if (com_inited) CoUninitialize();
    return 0;
}

#endif
