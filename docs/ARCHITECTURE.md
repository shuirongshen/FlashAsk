# Architecture

FlashAsk is a single-process, native C++20 Windows utility built around the principle **AI is one keystroke away**. It avoids browser runtimes (Electron, Chromium, WebView2), scripting runtimes (Node.js, Python), and background services.

## 1. Technology Choices & Rationale

| Layer | Technology | Rationale |
| :--- | :--- | :--- |
| Language | C++20 with RAII wrappers | Deterministic lifetime for Win32/WinHTTP/GDI/COM handles, minimal overhead. |
| Windowing & Input | Native Win32 API + `IMM32` | Zero framework overhead, `RegisterHotKey` wake without keyboard hooks, reliable CJK IME composition checks. |
| Chat Rendering | Direct2D + DirectWrite | Hardware-accelerated ClearType CJK typography, incremental per-message layout cache, viewport virtualization, and explicit GPU resource release (`ReleaseDeviceResources`) on window hide. |
| Networking | WinHTTP (worker thread) | Built into Windows, uses OS TLS 1.2/1.3 stack and automatic system proxy, zero bundled OpenSSL/curl binaries, instant request cancellation via handle close. |
| Storage | Embedded SQLite 3.53.4 (WAL) | Public-domain single-file amalgamation, low-memory 1 MiB page cache cap, schema migrations via `PRAGMA user_version`, paginated loading, and automatic corrupt-file quarantine/recovery. |
| Security | Windows Credential Manager (`wincred.h`) | OS-encrypted per-user API key storage; zero plaintext config files; `SecureZeroMemory` cleanup after use. |
| Auto Screen Capture | Pre-show GDI `BitBlt` + Async WIC (`wincodec.h`) | Zero background polling. Captures raw active-monitor `HBITMAP` synchronously **before** showing the window, shows UI immediately, builds a GDI thumbnail, and encodes PNG (or 0.90 JPEG fallback if >3.5 MiB, max edge 1920 px) on a background thread. |
| JSON | `nlohmann/json` (MIT) | Header-only, strict UTF-8 handling (`error_handler_t::replace`), zero runtime DLLs. |

## 2. Auto-Capture-on-Wake Pipeline

```
Alt+Space (from hidden)
  ├── Capture previous foreground HWND
  ├── [if auto_capture_enabled (default ON)]
  │     └── CaptureRawFullScreen() synchronously BEFORE ShowWindow (never captures self)
  ├── ShowWindow + SetForegroundWindow + SetFocus(input)  <-- Instant wake, zero encode wait
  └── BeginAsyncEncodeCapture(raw_hbm)
        ├── CreateThumbnailBitmap() -> display thumbnail + delete button immediately
        ├── PendingCaptureState::BeginAsyncCapture() -> monotonic generation replaces old capture
        └── Worker thread: WIC scale (<=1920px) + PNG/JPEG + Base64 -> PostMessage(kMsgCaptureEncoded)
              └── If user already pressed Enter while encoding:
                    PendingCaptureState::RequestSendWaitIfEncoding() deferred the send,
                    and CompleteAsyncCapture() immediately dispatches text + screenshot together!
```

- **Toggle OFF**: Persists `auto_capture_enabled = false`, increments generation, discards any in-flight encode, clears thumbnail and pending image immediately.
- **Toggle ON**: Persists `auto_capture_enabled = true`, briefly hides window, captures raw screen, restores window, and encodes asynchronously.
- **First-Use Notice**: Persists `capture_notice_shown` after clearly informing the user that enabled auto-capture attaches the screen on wake and uploads it only on explicit send.

## 3. DeepSeek V4.1 Flash API Integration

- **Endpoint**: `POST https://api.deepseek.com/chat/completions`
- **Model**: Fixed to `"deepseek-flash"` (DeepSeek V4.1 Flash).
- **Thinking Mode**: Controlled solely by `{"thinking": {"type": "enabled" | "disabled"}}` using DeepSeek's default reasoning effort (no `temperature` or `top_p` exposed).
- **Web Search**: Declares official server-side tools `[{"type": "deepseek_web_search"}, {"type": "deepseek_read_url"}]`.
- **Multi-turn Fidelity**: Assistant messages preserve `reasoning_content` and `server_tool_calls` verbatim across subsequent turns, and parse `delta.annotations` (`url_citation`) and `usage` from the final streaming chunk.
- **Vision**: Attached screenshots or pasted clipboard images are sent inline as `image_url` base64 data URIs with `"detail": "original"`.
