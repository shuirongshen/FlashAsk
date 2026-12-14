# FlashAsk

**Everything for AI — AI is one keystroke away.**

FlashAsk is an ultra-lightweight, native C++20 Windows AI assistant built with Win32, Direct2D, DirectWrite, WinHTTP, WIC, and SQLite. Press `Alt + Space` from any application, type *"Why is this throwing an error?"*, and press `Enter` — FlashAsk automatically captures your active screen before appearing so DeepSeek immediately sees what you see.

> **Disclaimer**: FlashAsk is an independent open-source project and is **not** an official DeepSeek product.

## Core Workflow

1. Press `Alt + Space` from any application.
2. FlashAsk captures the full active monitor **before** showing its window (never capturing itself).
3. The assistant appears immediately with the input box focused while WIC PNG/JPEG compression runs asynchronously in the background.
4. A screenshot thumbnail and delete button appear above the input box (replacing any older unsent screenshot on each wake).
5. Type your question and press `Enter`. If encoding is still finishing, FlashAsk waits briefly and sends both your text and screenshot together — never dropping the image.

## Features

- **Native & Portable**: Single ~2.0 MB Windows x64 executable with zero Electron, Chromium, WebView2, Node.js, or Python runtimes, and zero external DLL dependencies.
- **Auto Full-Screen Capture on Wake**: Enabled by default on first install; toggled alongside **Deep Thinking** and **Web Search** (`● 附带截屏`). Turning it off immediately clears the pending screenshot and persists your choice; turning it back on captures the current screen automatically. No region-selection overlay, no extra hotkey, and zero background screen polling. Also supports `Ctrl + V` clipboard image paste.
- **DeepSeek V4.1 Flash (`deepseek-flash`)**: SSE streaming (chunk & UTF-8 split safe, continues in background when hidden), collapsible Deep Thinking, official server-side Web Search (`deepseek_web_search` / `deepseek_read_url`) with clickable citations, multi-turn `reasoning_content` / `server_tool_calls` preservation, stop/regenerate, usage stats, and full HTTP error mapping.
- **Markdown & Math**: Headings, bold/italic, lists, blockquotes, tables, copyable fenced code blocks, safe `http(s)` links, and native Unicode LaTeX math formatting (see `docs/KNOWN_ISSUES.md`).
- **Local SQLite History**: Paginated history sidebar, keyword search, local title generation, schema migrations, and crash/corruption recovery.
- **Native Light & Dark Themes**: Follows Windows system theme, Per-Monitor V2 DPI scaling, and IME-safe CJK input.

## Privacy & Data Handling

- **First-Use Notice**: On first use with auto-capture enabled, FlashAsk explicitly informs you that waking the window captures your screen and uploads it only when you actively send a message.
- **Zero Unsolicited Uploads**: Screenshots stay strictly in memory and are **never** uploaded unless you press Send. No background continuous capture or screen monitoring exists.
- **API Key**: Stored exclusively in the Windows Credential Manager (`CredWriteW`). Never written to plaintext config files or logs, and wiped with `SecureZeroMemory`. Get a key at [platform.deepseek.com](https://platform.deepseek.com/).
- **Local Data**: Conversations and UI preferences are stored locally in `%LOCALAPPDATA%\FlashAsk\flashask.db` and can be cleared in Settings.
- **Network Traffic**: Zero telemetry, ads, or relay servers. Direct HTTPS (TLS 1.2/1.3 strict cert verification) to `https://api.deepseek.com` only on user send.

## Keyboard Shortcuts

| Shortcut | Action |
| :--- | :--- |
| `Alt + Space` | Wake (auto-capturing active screen if enabled) / Hide (configurable) |
| `Esc` | Hide window and restore previous app focus |
| `Enter` | Send message + attached screenshot (IME-safe; waits if encoding) |
| `Shift + Enter` | Insert newline |
| `Ctrl + N` | New conversation |
| `Ctrl + V` | Paste clipboard image (or text) |

## Build & Test (Windows)

```powershell
.\build.ps1 -Config Release -Package
.\test.ps1 -RunMemoryBench -IdleSeconds 60
```

## Documentation

- [Architecture](docs/ARCHITECTURE.md)
- [Performance & Verification](docs/PERFORMANCE.md)
- [Known Issues](docs/KNOWN_ISSUES.md)
- [Third-Party Licenses](docs/THIRD_PARTY_LICENSES.md)
- [Changelog](CHANGELOG.md)

## License

[MIT License](LICENSE)
