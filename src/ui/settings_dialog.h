#pragma once

#ifdef _WIN32

#include "storage/models.h"

#include <windows.h>

#include <functional>

namespace flashask::ui {

struct SettingsResult {
    bool saved = false;
    bool clear_history_requested = false;
    AppSettings settings;
};

// Shows a lightweight native Win32 modal settings window for:
// - Masked DeepSeek API Key (saved via Windows Credential Manager) + link to platform.deepseek.com
// - Global hotkey selector
// - Theme (Follow System / Light / Dark)
// - Optional Windows autostart
// - Clear all local chat history
SettingsResult ShowSettingsDialog(HWND parent, const AppSettings& current_settings);

}  // namespace flashask::ui

#endif
