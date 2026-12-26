# Changelog

## [1.2.10] - 2026-12-26

- 修复长回答中根号折线使用绝对坐标计算的问题。公式越靠后，错误偏移越明显，偶尔会出现穿过后续文字的长竖线。
- 流式回答按块复用未变化的文字布局，减少逐字生成时重复排版的耗时。
- 增加根号越界、滚动位置、缩放比例和流式布局回归测试。

## [1.2.9] - 2026-12-14

- 不联网时省略 DeepSeek 会忽略的历史思考内容。设置里可选择降低较早图片的推理精度，最近两条带图消息仍按原图精度发送。
- 更新 DeepSeek 说明。`deepseek-flash` 已由服务端升级为 V4.1-Flash-1214，调用方式和定价不变。
- 浮窗顶部增加三个点，按住这行空白就能移动窗口。最上沿仍可调整对话窗口的高度。
- 调整高度时，先排好输入框和对话区再一起重绘，避免复制上一帧的内容。实际桌面的闪烁情况仍待确认。
- 缩小输入区绘制范围，使用 Direct2D 软件绘制。已保存的历史图片按需读取，追问仍包含原有图片。[内存对照](docs/性能记录.md)

## [1.2.8] - 2026-12-14

- 调整窗口大小时暂时取消圆角，松手后再恢复，减少拖动期间重复绘制窗口边缘的次数。
- 拖动上下边缘时仍会闪烁，顶部可拖动区域太窄，难以移动浮窗。两项均列入[已知问题](docs/已知问题.md)。
- 加入 Windows x64 持续集成，自动构建 Release 并运行核心测试和原生窗口测试。

## [1.2.7] - 2026-12-14

- 首个公开发行包。包括 Windows x64 便携程序、使用说明、MIT 许可和第三方版权声明。
- 此次调整集中在文档与打包，沿用 1.2.6 的底栏、唤醒问候和截图问答流程。

## [1.2.6] - 2026-12-14

- 历史、设置和收起移到底栏，输入区从浮窗上方开始。历史页也使用底栏导航。
- 空输入框在唤醒时从 15 条简短问候中随机选择一句，避免连续重复。
- 首次唤醒的说明弹窗改成设置页内的数据说明。

## [1.2.5] - 2026-12-14

- 历史记录的选中行改用圆角高亮，上下留出间距。

## [1.2.4] - 2026-12-14

- 截图开关在当前窗口内即时更新状态，下次唤醒时执行自动截图。关闭会移除未发送的自动截图，浮窗保持原高度。
- 截图、思考和联网通过浅灰或深灰底色显示开启状态。

## [1.2.3] - 2026-12-14

- 唤醒窗在前台窗口所在屏幕水平居中、垂直偏下。按目标屏幕 DPI 缩放，避开任务栏。展开时尽量固定底边。
- 移除浮窗品牌标题、重复边框和常驻发送提示。浅色改用中性灰白，深色使用中性灰黑。
- 禁用系统对浮窗的非客户区绘制，保留原生边缘缩放和顶部拖动。统一客户区绘制，移除系统边框和自绘边框叠加的路径。

## [1.2.2] - 2026-12-14

- 深色主题使用中性灰黑，浅色主题改为暖纸白。搜索和密钥输入框的提示文字随主题调整。
- 移除标题栏的历史图片提示和缩略图旁的说明。截图独立显示在问题上方，单击仍可查看原图。仅发送图片时隐藏文字气泡。
- 深度思考用箭头展开和收起。输入栏的开关用勾号显示开启状态。
- 滚动时释放远离当前视口的缩略图，返回时按需重建。发送的上下文及本地历史存储方式保持不变。

## [1.2.1] - 2026-12-14

- 历史记录单击打开，保留键盘回车。右键菜单可删除指定对话。
- 修复深色设置里开机启动选项的文字颜色。

## [1.2.0] - 2026-12-14

- 空对话采用紧凑输入窗，发送后展开阅读区。主窗使用纯文字标题，程序和托盘使用重新绘制的蓝底白色四角星。
- 分开自动截图偏好与单张附件移除。截图优先选择前台窗口所在屏幕。支持逐张预览和移除，手动图片不会被自动截图挤掉。
- 历史页按需打开。选择列表项不再立即终止正在生成的回答，双击或回车后才切换。重新打开长对话时加载最近 200 条。
- 回车不再停止生成。修复延迟发送丢图、取消阶段重复加锁、隐藏后流式刷新停滞和未完整回复被标记为完成等问题。
- 增加截图编码排队上限、异常流和数据库迁移失败回归、原生窗口离屏测试。恢复 Windows 本机构建入口。

## [1.1.8] - 2026-12-14
- 支持在对话中拖拽选中文字并复制。选中的行内公式会还原为 LaTeX。

## [1.1.7] - 2026-12-14
- **多图上传支持（单条消息最多 6 张）**：
  - 保留 `Alt+Space` 唤醒自动全屏截图的同时，支持通过 `Ctrl+V` 连续粘贴多张剪贴板图片/文件，或直接将多张本地图片（PNG/JPG/BMP/WebP/GIF）拖拽至 FlashAsk 窗口追加发送。
  - 发送时所有图片通过 DeepSeek 多模态接口一并提交，消息气泡中以横向 `56×32` 圆角微缩图网格展示，点击任意一张均可调用系统默认图片查看器打开原图。

## [1.1.6] - 2026-12-14
- 发送后把问题滚动到阅读区顶部，为流式回答留出空间。
- 截图显示为缩略图。点击缩略图时生成本地预览文件，由 Windows 默认图片查看器打开。

## [1.1.5] - 2026-12-14
- 修复 Emoji 显示为黑白线框的问题：为 Direct2D 聊天正文、用户气泡、深度思考区、代码块、表格单元格及引用标签的 `DrawTextLayout` / `DrawText` 启用 `D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT`，原生调用 Windows 彩色 Segoe UI Emoji 渲染。

## [1.1.4] - 2026-12-14

### 稳定性修复（修复 v1.1.3 流式输出卡死/闪退 `0x40000015` @ `0xFF8B6`）
- **修复 Markdown 流式解析死循环与内存耗尽**：修复流式输出过程中出现未带空格的 `#` 开头行（如半截标题 `#`/`##`/`###` 或 `#include`）导致 `ParseMarkdown` 死循环、UI 线程无响应灰白并触发 `std::bad_alloc` / `std::terminate` 的致命缺陷；同时修复超大有序列表编号触发 `std::stoi` 越界异常，并增加外层解析循环强制推进不变量。
- **修复 DeepSeek SSE JSON `null` 字段类型异常**：将 `deepseek_protocol.cpp` 中所有 `nlohmann::json::value()` 调用替换为 `null` 安全读取（`SafeJsonString`/`SafeJsonInt`/`SafeJsonInt64`），避免流式分片中的 `null` 触发 `nlohmann::json::type_error`。
- WinHTTP 请求使用独立的状态与代号。取消时关闭句柄，窗口线程继续响应，旧请求的回调不会写入当前对话。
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
