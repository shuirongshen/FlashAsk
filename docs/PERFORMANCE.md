# Performance & Verification Report

All numbers below are strictly measured from actual builds and test runs. No metrics are fabricated or estimated.

## 1. Build & Test Environment

- **Build Host OS**: Debian GNU/Linux 12 (bookworm), `x86_64`, Kernel `6.12.105+`
- **Cross-Compiler (Windows x64 Release)**: `x86_64-w64-mingw32-g++-posix` (GCC 12.0, `-Os -ffunction-sections -fdata-sections -static -Wl,--gc-sections -Wl,-s`)
- **Host Compiler (Unit Tests)**: `g++` 12.2.0 (`-O3`, C++20)
- **Build System**: CMake 3.25.1 + Ninja 1.11.1

## 2. Verified Measurements (Measured in Build Environment)

| Metric | Target | Measured Result | Status |
| :--- | :--- | :--- | :--- |
| Windows x64 Release EXE (`FlashAsk.exe`) | < 5 MB | **2.03 MB (2,123,776 bytes)** (single static PE binary) | Verified |
| Portable Release ZIP (`FlashAsk-1.0.1-win64-portable.zip`) | < 5 MB | **0.90 MB (940,213 bytes)** | Verified |
| Non-OS Third-Party DLL Dependencies | 0 | **0** (verified via `objdump -p`: only stock Windows DLLs) | Verified |
| Background Processes / Services | 1 process / 0 services | Single-process design, no helper processes or Windows services | Verified (Architecture) |
| Idle Network Requests | 0 | 0 (WinHTTP invoked exclusively on user send action) | Verified (Code audit) |
| Administrator Privileges Required | None | `asInvoker` in embedded manifest; HKCU autostart | Verified (Manifest) |
| Automated Core Unit Tests (`flashask_tests`) | 100% pass | **9/9 suites passed** in `< 10 ms` | Verified |

### Verified PE Import Table (`FlashAsk.exe`)
`ADVAPI32.dll`, `d2d1.dll`, `dwmapi.dll`, `DWrite.dll`, `GDI32.dll`, `IMM32.dll`, `KERNEL32.dll`, `msvcrt.dll`, `ole32.dll`, `OLEAUT32.dll`, `SHELL32.dll`, `USER32.dll`, `WINHTTP.dll`.

## 3. Windows Desktop Runtime Benchmarks (Unverified on Windows Host)

Because this release was cross-compiled on a headless Linux build host, live Windows desktop runtime metrics **have not yet been measured on a physical Windows 10/11 machine**:

| Metric | Engineering Target | Status | How to Measure on Windows |
| :--- | :--- | :--- | :--- |
| Cold Start Time | Minimize | **Unverified on Windows host** | `.\test.ps1 -RunMemoryBench` |
| Hot Wake Latency (100x P50 / P95) | < 50 ms / P95 < 100 ms | **Unverified on Windows host** | Manual / UIA timing loop pressing `Alt+Space` 100x |
| Idle Working Set / Private Working Set / Private Bytes | < 10 MB (aim <= 20 MB) | **Unverified on Windows host** | `.\test.ps1 -RunMemoryBench -IdleSeconds 60` or Process Explorer |
| 10-Minute Idle Average CPU | ~0% | **Unverified on Windows host** | `.\test.ps1 -RunMemoryBench -IdleSeconds 600` |
| Full-Screen Capture Peak Memory | Reasonable transient spike | **Unverified on Windows host** | Wake with `Alt+Space` (auto-capture ON) on 1080p/4K monitor and inspect Task Manager |
| 100x Show/Hide Memory Delta (Leak Check) | Near 0 MB growth | **Unverified on Windows host** | Toggle `Alt+Space` 100x and compare Private Bytes before/after |
| Long Streaming & Long Conversation Scroll | Smooth 30+ fps | **Unverified on Windows host** | Stream multi-screen response with `deepseek-flash` + scroll |
| Chinese IME Candidate Window (`Enter` safety) | Never sends during composition | **Unverified on Windows host** | Type Pinyin with Microsoft Pinyin / Rime, press `Enter` while candidate bar is open |

## 4. Reproducing on Windows 10 / 11

```powershell
# 1. Build Release with MSVC + Ninja (or use prebuilt dist\FlashAsk-1.0.1-win64-portable.zip)
.\build.ps1 -Config Release -Package

# 2. Run unit tests + idle memory & CPU benchmark (600s for 10-minute idle test)
.\test.ps1 -RunMemoryBench -IdleSeconds 600
```
