#include "platform/crash_log.h"

#include <chrono>
#include <cstdio>
#include <ctime>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>

#ifdef _WIN32
#include <shlobj.h>
#include <windows.h>
#endif

namespace flashask::platform {

namespace {

std::mutex g_log_mutex;
std::filesystem::path g_log_path;
constexpr std::uintmax_t kMaxLogBytes = 256 * 1024;

std::filesystem::path ResolveLogPath() {
#ifdef _WIN32
    PWSTR appdata = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &appdata)) && appdata) {
        std::filesystem::path dir(appdata);
        CoTaskMemFree(appdata);
        dir /= L"FlashAsk";
        std::error_code ec;
        std::filesystem::create_directories(dir, ec);
        return dir / L"crash.log";
    }
#endif
    return std::filesystem::temp_directory_path() / "flashask_crash.log";
}

std::string CurrentTimestampUtc() {
    auto now = std::chrono::system_clock::now();
    std::time_t tt = std::chrono::system_clock::to_time_t(now);
    std::tm tm_val{};
#ifdef _WIN32
    localtime_s(&tm_val, &tt);
#else
    localtime_r(&tt, &tm_val);
#endif
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
                  tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
                  tm_val.tm_hour, tm_val.tm_min, tm_val.tm_sec);
    return buf;
}

void WriteLineLocked(std::string_view category, std::string_view message) {
    if (g_log_path.empty()) {
        g_log_path = ResolveLogPath();
    }
    std::error_code ec;
    auto sz = std::filesystem::file_size(g_log_path, ec);
    if (!ec && sz > kMaxLogBytes) {
        auto backup = g_log_path;
        backup += ".old";
        std::filesystem::remove(backup, ec);
        std::filesystem::rename(g_log_path, backup, ec);
    }

    std::ofstream ofs(g_log_path, std::ios::app);
    if (!ofs.is_open()) return;

#ifdef _WIN32
    unsigned long tid = GetCurrentThreadId();
#else
    unsigned long tid = 0;
#endif
    ofs << "[" << CurrentTimestampUtc() << "] [tid=" << tid << "] [" << category << "] "
        << message << "\n";
    ofs.flush();
}

void FlashAskTerminateHandler() {
    std::string detail = "no active exception";
    if (auto eptr = std::current_exception()) {
        try {
            std::rethrow_exception(eptr);
        } catch (const std::exception& ex) {
            detail = std::string("std::exception: ") + ex.what();
        } catch (...) {
            detail = "unknown C++ exception";
        }
    }
    LogDiagnostic("std_terminate", detail);
    std::abort();
}

#ifdef _WIN32
LONG WINAPI FlashAskUnhandledExceptionFilter(EXCEPTION_POINTERS* info) {
    if (info && info->ExceptionRecord) {
        DWORD code = info->ExceptionRecord->ExceptionCode;
        void* addr = info->ExceptionRecord->ExceptionAddress;
        HMODULE mod = GetModuleHandleW(nullptr);
        uintptr_t offset = 0;
        if (mod && reinterpret_cast<uintptr_t>(addr) >= reinterpret_cast<uintptr_t>(mod)) {
            offset = reinterpret_cast<uintptr_t>(addr) - reinterpret_cast<uintptr_t>(mod);
        }
        char buf[160];
        std::snprintf(buf, sizeof(buf),
                      "SEH code=0x%08lX offset=0x%llX",
                      static_cast<unsigned long>(code),
                      static_cast<unsigned long long>(offset));
        LogDiagnostic("seh_crash", buf);
    } else {
        LogDiagnostic("seh_crash", "unknown exception record");
    }
    return EXCEPTION_CONTINUE_SEARCH;
}
#endif

}  // namespace

void InitCrashLogging() {
    {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        g_log_path = ResolveLogPath();
    }
    std::set_terminate(FlashAskTerminateHandler);
#ifdef _WIN32
    SetUnhandledExceptionFilter(FlashAskUnhandledExceptionFilter);
#endif
}

void LogDiagnostic(std::string_view category, std::string_view message) {
    try {
        std::lock_guard<std::mutex> lock(g_log_mutex);
        WriteLineLocked(category, message);
    } catch (...) {
        // Logging must never throw
    }
}

}  // namespace flashask::platform
