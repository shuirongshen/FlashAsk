# FlashAsk — Agent & Developer Handoff Guide

This file provides essential architectural context and non-negotiable invariants for local coding agents and contributors iterating on **FlashAsk** (`v1.2.6`).

## 1. Product Philosophy (Do Not Violate)
- **Zero-friction core loop**: Press `Alt + Space` from any app → full screen of the active foreground monitor is captured *before* the assistant window appears → compact floating composer opens at bottom-center with input focused, random warm greeting placeholder, and screenshot attached → type question and press `Enter` → reading area expands upward and streams text + screenshot(s) to DeepSeek.
- **Extreme minimalism & low memory**: Pure native C++20 (`Win32` + `Direct2D/DirectWrite` + `WinHTTP` + `WIC` + `Windows Credential Manager` + embedded `SQLite3`). **Do NOT** introduce Electron, WebView2, Qt, Chromium, or heavy runtimes.
- **UI Restraint**: Neutral grayscale light/dark themes, no top toolbar, bottom action bar integrates capture/think/search toggles on the left and new-chat/history/settings/hide/send on the right. No instructional popups or cluttered hints.
- **Single portable binary**: ~1.45 MB MSVC Release executable (`build/win64-Release/FlashAsk.exe`), zero third-party runtime DLLs.

## 2. Hard-Won Invariants (Do Not Regress)
1. **Auto-Capture Lifecycle (`src/capture/screen_capture.*`, `src/ui/main_window.cpp`)**:
   - Enabled by default on first install; toggle state persisted in SQLite.
   - Raw `HBITMAP` capture happens synchronously *before* showing the window to avoid self-capture; WIC PNG/JPEG compression + Base64 encoding run asynchronously on a single latest-frame worker (`EncodeScreens`).
   - Pressing `Enter` while encoding is still running must wait (`RequestSendWaitIfEncoding`) and send once ready—never silently drop the screenshot. Editing the draft or attachments cancels pending send-wait.
   - Toggling screenshot ON/OFF updates persisted preference immediately; turning it OFF removes any unsent auto-capture without jumping the window height; turning it ON takes effect on next wake.
   - No background polling or continuous screen capture; never upload without explicit user send.
2. **Zero White-Flash Wake (`src/ui/main_window.cpp`)**:
   - Window wake uses `DWMWA_CLOAK` wrapped in RAII `CloakGuard`, pre-renders Direct2D chrome + chat viewport while cloaked, then uncloaks cleanly. Never remove `CloakGuard` or let an early return leave the window cloaked.
3. **Streaming Stability & Crash Safety (`src/render/markdown_parser.cpp`, `src/render/math_layout.cpp`, `src/network/deepseek_protocol.cpp`, `src/network/winhttp_client.*`)**:
   - `ParseMarkdown` must guarantee forward progress (`if (i == prev_i) ++i;`) on every iteration, especially on partial streaming headings (`#`, `##`, `###` without trailing space) and `#include`. Never use throwing `std::stoi` on untrusted text.
   - `ParseLatexMath` enforces `kMaxDepth = 48` and forward-progress guards on incomplete/malformed streaming LaTeX.
   - `deepseek_protocol.cpp` must use null-safe JSON readers (`SafeJsonString`, `SafeJsonInt`, `SafeJsonInt64`)—never `j.value("key", default)` on fields that DeepSeek may emit as JSON `null`.
   - `WinHttpClient` uses per-request `std::shared_ptr<StreamContext>` + monotonic `generation` IDs + non-blocking `AbortHandles()`. Never call blocking `std::thread::join()` on the Win32 UI thread.
   - `MainWindow` isolates streaming callbacks via `StreamBridge` + `active_stream_gen_`.
4. **Direct2D Rendering & Memory Hygiene (`src/render/d2d_renderer.*`)**:
   - Always pass `D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT` to `DrawText` / `DrawTextLayout` so Windows renders native color Segoe UI Emoji.
   - All GPU resources (render targets, brushes, cached `IDWriteTextFormat`s, and `96×54` thumbnail `ID2D1Bitmap`s) must be released in `ReleaseDeviceResources()` when hiding to tray.
   - Full-size image preview writes on-demand to `%LOCALAPPDATA%\FlashAsk\preview_cache` (max 10 files) and opens via `ShellExecuteW`—never keep decoded full-res bitmaps resident in RAM.
5. **DeepSeek Endpoint (`src/network/deepseek_protocol.h`)**:
   - Hardcoded to `api.deepseek.com:443/chat/completions`, model `deepseek-flash` (DeepSeek V4.1 Flash).
6. **Local-Only Diagnostics (`src/platform/crash_log.*`)**:
   - Logs fatal/caught errors only to `%LOCALAPPDATA%\FlashAsk\crash.log` (256 KB cap). Zero telemetry; never log API keys, screenshots, or chat content.

## 3. Repository Layout
- `src/main.cpp`: Entry point, DPI awareness, crash log initialization, message loop.
- `src/ui/`: `main_window.{h,cpp}` (Direct2D chrome, bottom toolbar, 15 random wake greetings, compact-to-expanded layout, drag-drop, multi-image, selection/copy, tray/hotkey), `settings_dialog.{h,cpp}`, `edit_hint.h`, `theme.h`.
- `src/render/`: `markdown_parser.{h,cpp}`, `math_layout.{h,cpp}`, `math_formatter.{h,cpp}`, `d2d_renderer.{h,cpp}`.
- `src/network/`: `deepseek_protocol.{h,cpp}`, `sse_parser.{h,cpp}`, `winhttp_client.{h,cpp}`.
- `src/capture/`: `screen_capture.{h,cpp}` (GDI capture, WIC scaling/encoding, Base64 encode/decode, file/clipboard capture, `PendingCaptureState`).
- `src/storage/`: `models.h`, `database.{h,cpp}` (embedded SQLite3).
- `src/security/`: `credential_store.{h,cpp}` (Windows Credential Manager).
- `src/platform/`: `crash_log.*`, `hotkey.*`, `tray.*`, `autostart.*`, `window_focus.*`, `utf8.*`, `win_raii.h`.
- `tests/unit_tests.cpp`: Cross-platform unit & regression test suite (16 test groups).
- `tests/windows_ui_tests.cpp`: Native Windows offscreen HWND/Direct2D/WIC UI test suite (also generates preview PNGs).
- `assets/`: `app.manifest`, `app.rc`, `app.ico`, `mark.svg`, `mark.png`, `build-icon.ps1`.
- `third_party/`: `sqlite/` (amalgamation) and `nlohmann/` (header-only JSON).

## 4. Build & Test Commands
### Windows (Visual Studio / MSVC or MinGW via PowerShell)
```powershell
.\build.ps1
.\test.ps1
```
### Linux Cross-Compile (MinGW-w64) + Host Unit Tests
```bash
# Host unit tests (fast feedback loop)
cmake -S . -B build_host -DFLASHASK_BUILD_TESTS=ON
cmake --build build_host -j
ctest --test-dir build_host --output-on-failure --verbose

# Windows x64 Release PE
cmake -S . -B build_win64 -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64-x86_64.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build_win64 -j
```
