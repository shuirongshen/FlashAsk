#include "platform/hotkey.h"

namespace flashask::platform {

namespace {
constexpr uint32_t kModAlt = 0x0001;
constexpr uint32_t kModCtrl = 0x0002;
constexpr uint32_t kModShift = 0x0004;
constexpr uint32_t kModWin = 0x0008;
constexpr uint32_t kModNoRepeat = 0x4000;
}  // namespace

std::string FormatHotkey(const HotkeySpec& spec) {
    std::string out;
    if (spec.modifiers & kModCtrl) out += "Ctrl + ";
    if (spec.modifiers & kModAlt) out += "Alt + ";
    if (spec.modifiers & kModShift) out += "Shift + ";
    if (spec.modifiers & kModWin) out += "Win + ";

    if (spec.vk == 0x20) {
        out += "Space";
    } else if (spec.vk >= 'A' && spec.vk <= 'Z') {
        out.push_back(static_cast<char>(spec.vk));
    } else if (spec.vk >= '0' && spec.vk <= '9') {
        out.push_back(static_cast<char>(spec.vk));
    } else if (spec.vk >= 0x70 && spec.vk <= 0x7B) {
        out.push_back('F'); out += std::to_string(spec.vk - 0x70 + 1);
    } else if (spec.vk == 0xC0) {
        out += "`";
    } else {
        out += "Key(" + std::to_string(spec.vk) + ")";
    }
    return out;
}

#ifdef _WIN32

HotkeyManager::~HotkeyManager() {
    Unregister();
}

void HotkeyManager::Unregister() {
    if (registered_ && hwnd_) {
        UnregisterHotKey(hwnd_, kToggleHotkeyId);
        registered_ = false;
    }
}

HotkeyRegistrationResult HotkeyManager::RegisterToggle(HWND hwnd, const HotkeySpec& spec) {
    HotkeyRegistrationResult res;
    Unregister();
    hwnd_ = hwnd;

    UINT mods = (spec.modifiers & (kModAlt | kModCtrl | kModShift | kModWin)) | kModNoRepeat;
    if (RegisterHotKey(hwnd_, kToggleHotkeyId, mods, spec.vk)) {
        registered_ = true;
        current_ = spec;
        res.success = true;
        res.active_spec = spec;
        return res;
    }

    res.success = false;
    res.conflict_message =
        "全局快捷键 " + FormatHotkey(spec) + " 已被系统或其他程序占用。请在设置中更换快捷键。";

    // Probe candidate fallbacks without leaving them registered
    const HotkeySpec candidates[] = {
        {kModAlt | kModShift, 0x20},   // Alt + Shift + Space
        {kModCtrl | kModAlt, 0x20},    // Ctrl + Alt + Space
        {kModAlt, 'Q'},                // Alt + Q
        {kModCtrl | kModShift, 'A'}    // Ctrl + Shift + A
    };
    for (const auto& c : candidates) {
        if (c.modifiers == spec.modifiers && c.vk == spec.vk) continue;
        UINT cmods = c.modifiers | kModNoRepeat;
        if (RegisterHotKey(hwnd_, kToggleHotkeyId, cmods, c.vk)) {
            UnregisterHotKey(hwnd_, kToggleHotkeyId);
            res.fallback_suggestions.push_back(c);
        }
    }
    return res;
}

#endif

}  // namespace flashask::platform
