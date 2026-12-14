#pragma once

#include <cstdint>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace flashask::platform {

struct HotkeySpec {
    uint32_t modifiers = 0x0001;  // MOD_ALT
    uint32_t vk = 0x20;           // VK_SPACE
};

struct HotkeyRegistrationResult {
    bool success = false;
    HotkeySpec active_spec;
    std::string conflict_message;
    std::vector<HotkeySpec> fallback_suggestions;
};

// Formats a HotkeySpec as human-readable text (e.g. "Alt + Space", "Ctrl + Shift + A").
std::string FormatHotkey(const HotkeySpec& spec);

#ifdef _WIN32
// Manages global Win32 RegisterHotKey without keyboard polling or hooks.
class HotkeyManager {
public:
    static constexpr int kToggleHotkeyId = 1;

    HotkeyManager() = default;
    ~HotkeyManager();

    HotkeyManager(const HotkeyManager&) = delete;
    HotkeyManager& operator=(const HotkeyManager&) = delete;

    // Attempts to register the requested hotkey. On conflict, returns descriptive message and
    // non-conflicting fallback candidates rather than failing silently.
    HotkeyRegistrationResult RegisterToggle(HWND hwnd, const HotkeySpec& spec);
    void Unregister();

    bool IsRegistered() const noexcept { return registered_; }
    HotkeySpec Current() const noexcept { return current_; }

private:
    HWND hwnd_ = nullptr;
    HotkeySpec current_{};
    bool registered_ = false;
};
#endif

}  // namespace flashask::platform
