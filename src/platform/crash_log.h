#pragma once

#include <string_view>

namespace flashask::platform {

// Lightweight local-only diagnostic logger for exceptions and fatal crashes.
// - Never sends telemetry or network traffic.
// - Never logs API keys, screenshots, prompts, or conversation text.
// - Writes to %LOCALAPPDATA%\FlashAsk\crash.log (capped at ~256 KB).
void InitCrashLogging();

// Appends a single timestamped technical diagnostic line (safe to call from any thread).
void LogDiagnostic(std::string_view category, std::string_view message);

}  // namespace flashask::platform
