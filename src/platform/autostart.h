#pragma once

namespace flashask::platform {

// Manages optional per-user autostart via HKCU\Software\Microsoft\Windows\CurrentVersion\Run.
// Requires no administrator privileges.
bool IsAutostartEnabled();
bool SetAutostartEnabled(bool enable);

}  // namespace flashask::platform
