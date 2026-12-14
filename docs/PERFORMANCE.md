# Performance & Verification Report

## 1.2.0 本机验证

Windows x64，MSVC 19.51，Release 静态运行库。实际 EXE 1,451,520 字节。使用 dumpbin /dependents 检查到系统 DLL，未发现独立 VC 运行库或第三方 DLL。运行 `.\build.ps1` 可重复构建并执行 CTest。核心 16 组及独立窗口测试通过。测试项目与限制见 [项目审视](REVIEW.md)。

尚未测量真实键盘热唤醒 P50/P95、整晚常驻、内存峰值和实时网络帧率。离屏测试耗时仅代表测试执行时间。

## 以下为历史 1.0.1 交叉编译记录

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

## 下一轮实机测量

用同一台机器、相同缩放比例和相同屏幕内容，分别测试开启与关闭截图。区分热键收到、原图捕获完成、输入框获得焦点、首帧可见、编码完成五个时刻。记录 100 次分布并报告中位数、P95 和最大值。分别记录 Private Bytes、工作集、GDI/USER 对象和句柄。不要在采样前强制清空工作集。

实机测量需要另行执行，构建脚本不会自动控制用户桌面。
