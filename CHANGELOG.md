# Changelog

## [1.1.8] - 2026-12-14
- **聊天区原生划词复制（零额外内存）**：基于 DirectWrite `HitTestPoint` / `HitTestTextRange` 为 Direct2D 聊天视口加入原生鼠标拖拽划选、高亮显示、`Ctrl+C` 复制与右键菜单「复制选中内容」，支持用户气泡、AI 正文、代码块、展开的深度思考区及跨段落选择（划选包含行内公式时自动还原为对应 LaTeX 文本）。

## [1.1.7] - 2026-12-14
- **多图上传支持（单条消息最多 6 张）**：
  - 保留 `Alt+Space` 唤醒自动全屏截图的同时，支持通过 `Ctrl+V` 连续粘贴多张剪贴板图片/文件，或直接将多张本地图片（PNG/JPG/BMP/WebP/GIF）拖拽至 FlashAsk 窗口追加发送。
  - 发送时所有图片通过 DeepSeek 多模态接口一并提交，消息气泡中以横向 `56×32` 圆角微缩图网格展示，点击任意一张均可调用系统默认图片查看器打开原图。
  - 内存占用继续严格受控：每张微缩图仅 ~20 KB GPU 位图，隐藏窗口时全部释放归零。

## [1.1.6] - 2026-12-14
- **提问自动置顶滚动**：发送新问题后自动将当前问题滚动对齐至视口顶部，下方保留阅读空间供回答流式展开（零额外内存开销）。
- **消息气泡超轻量截屏微缩图 & 点击查看大图**：用户消息气泡中的纯文字 `[已附带 1 张全屏截图]` 替换为 `56×32` 圆角微缩图（底层 `96×54` WIC 缩放位图，单张仅 ~20 KB，隐藏窗口时随 GPU 资源一并释放归零）；点击消息气泡或输入框中的微缩图即可按需写入本地临时缓存并调用 Windows 默认图片查看器全屏预览，FlashAsk 自身不驻留原图内存。

## [1.1.5] - 2026-12-14
- 修复 Emoji 显示为黑白线框的问题：为 Direct2D 聊天正文、用户气泡、深度思考区、代码块、表格单元格及引用标签的 `DrawTextLayout` / `DrawText` 启用 `D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT`，原生调用 Windows 彩色 Segoe UI Emoji 渲染。

## [1.1.4] - 2026-12-14

### 稳定性修复（修复 v1.1.3 流式输出卡死/闪退 `0x40000015` @ `0xFF8B6`）
- **修复 Markdown 流式解析死循环与内存耗尽**：修复流式输出过程中出现未带空格的 `#` 开头行（如半截标题 `#`/`##`/`###` 或 `#include`）导致 `ParseMarkdown` 死循环、UI 线程无响应灰白并触发 `std::bad_alloc` / `std::terminate` 的致命缺陷；同时修复超大有序列表编号触发 `std::stoi` 越界异常，并增加外层解析循环强制推进不变量。
- **修复 DeepSeek SSE JSON `null` 字段类型异常**：将 `deepseek_protocol.cpp` 中所有 `nlohmann::json::value()` 调用替换为 `null` 安全读取（`SafeJsonString`/`SafeJsonInt`/`SafeJsonInt64`），避免流式分片中的 `null` 触发 `nlohmann::json::type_error`。
- **重构 WinHTTP 线程生命周期与非阻塞取消**：移除 UI 线程阻塞式 `std::thread::join()`，改为每请求独立 `StreamContext` + 单调递增 `generation` 编号 + 互斥保护的非阻塞句柄关闭（`AbortHandles`），结合 `MainWindow::StreamBridge` 代际隔离，彻底消除连续追问、取消生成与旧流回调竞态导致的状态错乱或 `std::terminate`。
- **数学公式 AST 解析加固与 DirectWrite 格式缓存**：为 `math_layout.cpp` 增加最大递归深度保护（48 层）与推进不变量；为 `D2DRenderer` 增加 `IDWriteTextFormat` 缓存池，避免流式输出每 33ms 帧重复创建大量 DirectWrite COM 对象。
- **DWM Cloak RAII 守卫与本地诊断日志**：使用 `CloakGuard` 确保窗口唤醒异常路径不会滞留隐身状态；新增纯本地诊断日志 `%LOCALAPPDATA%\FlashAsk\crash.log`（自动限制 256 KB 轮转，零遥测，不记录 API Key、截图或对话正文）。
- **回归与压力测试**：在 `tests/unit_tests.cpp` 新增流式逐字节 Markdown 前缀、不完整/深层嵌套 LaTeX、JSON `null` 字段与 5000+ 字符长篇流式回归测试（13/13 通过）。

## [1.1.3] - 2026-12-14
- 使用 `DWMWA_CLOAK` 预渲染后再取消隐藏，消除窗口唤醒瞬间的数十毫秒白屏闪烁。

## [1.1.2] - 2026-12-14
- 应用内开启截屏改用 `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)`，消除隐藏/重建导致的窗口闪烁。

## [1.1.1] - 2026-12-14
- 修复高 DPI 缩放下 Direct2D 视口坐标与圆角裁剪异常。

## [1.1.0] - 2026-12-14

### 界面美化与交互重构
- 全新圆角极简 Direct2D 界面：移除所有传统 Win32 矩形白底按钮与输入框白边/滚动条，底部整合为统一圆角输入卡片（聚焦时高亮边框）。
- 全面矢量图标化：新建对话、附带截屏（相机）、深度思考（灯泡）、联网搜索（地球）、发送/停止（圆形主色箭头/停止方块）全部改用 Direct2D 抗锯齿矢量图标，悬停显示原生中文提示。
- 左侧低调工具栏：历史记录（顶部）与设置（底部）收敛至左侧 38px 极窄低对比度图标栏；右上角隐藏按钮改为简洁几何 `×`。
- 设置窗口适配深色主题与 Windows 11 圆角外观。

### 原生二维数学公式排版引擎
- 新增零依赖原生 LaTeX 二维数学公式 AST 解析与 Direct2D 排版引擎（`src/render/math_layout.*` + `d2d_renderer.cpp`）。
- 块级公式（`$$...$$` / `\[...\]`）与行内公式（`$...$` / `\(...\)`）均支持真正二维排版：上下分式与分数线、高大积分/求和/连乘与上下限、矢量根号与顶横线、任意嵌套上下标、自适应伸缩括号/方括号/花括号、矩阵与分段函数（`pmatrix`/`bmatrix`/`cases`）以及上划线/向量箭头等修饰符。
- 超宽公式自动等比缩放，避免右侧截断；隐藏窗口时同步释放全部 Direct2D 资源，继续保持极低空闲内存。

## [1.0.1] - 2026-12-14

### Changed
- **Auto Full-Screen Capture on Wake (Core Workflow)**: Replaced manual screenshot button/hotkey with automatic full-screen capture when waking from hidden (`Alt + Space`), enabled by default on first install.
- **Pre-Show Raw Capture & Async WIC Encoding**: Raw `HBITMAP` is captured synchronously before the assistant window is shown (preventing self-capture), while WIC PNG/JPEG compression and Base64 encoding run asynchronously without blocking window wake.
- **Send-Wait Synchronization**: Pressing `Enter` while async encoding is still running now waits cleanly and sends text + screenshot together instead of dropping the image.
- **Screenshot Toggle & Thumbnail Preview**: Placed `附带截屏` toggle alongside `深度思考` and `联网搜索`; turning it off immediately clears pending screenshots and persists the preference; turning it back on captures the current screen automatically. Added live thumbnail preview and delete button above the input box, plus a one-time first-use privacy disclosure.

## [1.0.0] - 2026-12-14

### Added
- Initial native C++20 Win32 + Direct2D/DirectWrite + WinHTTP + SQLite release for DeepSeek V4.1 Flash (`deepseek-flash`).
