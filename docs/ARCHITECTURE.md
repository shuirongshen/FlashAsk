# Architecture

## 1. Windows 主进程

`src/main.cpp` 负责单实例、DPI、COM、SQLite 和消息循环。CMake 将跨平台核心与 Windows 桌面代码编成静态库，便于测试与实际应用复用同一份实现。运行时只需要一个 EXE。原生多行 EDIT 负责选区和输入法，Direct2D / DirectWrite 负责外框、按钮和对话。窗口使用一个紧凑输入区、按需显示的阅读区和临时替换它们的历史页。设置仍是原生对话框。

## 2. 唤醒、提交与返回

1. `MainWindow::ShowAndFocus` 保存前台窗口，在显示前调用 GDI 捕获一块显示器。定位优先前台窗口，其次鼠标。截图失败不扩大到整个虚拟桌面。
2. 生成小预览后，`EncodeScreens` 在后台 WIC 编码。桥接对象只排队最新一帧，工作线程无任务即退出。结果按代号回到 UI。等待时改动输入或附件会取消待发送意图。
3. `SendCurrentInput` 写入本地提问，再创建回答占位。网络线程取得对话快照，在后台构造 JSON 并读取 SSE。UI 只接收对应代号的数据，按 33 ms 单次定时器合并可见窗口的刷新。该间隔不代表实测帧率。
4. 收起时释放绘制目标和 SQLite 可释放缓存，保留对话及草稿。已启动的流继续，完成时更新 SQLite。停止时撤销代号。退出时中止流，启动时将遗留的生成中记录标成中断。
5. 消息布局按内容、思考展开状态、宽度、错误状态和是否有引用缓存。绘制跳过屏幕外的消息，测量仍会遍历已加载消息。链接用 DirectWrite 范围命中测试。

## 3. DeepSeek V4.1 Flash API Integration

- **Endpoint**: `POST https://api.deepseek.com/chat/completions`
- **Model**: Fixed to `"deepseek-flash"` (DeepSeek V4.1 Flash).
- **Thinking Mode**: Controlled solely by `{"thinking": {"type": "enabled" | "disabled"}}` using DeepSeek's default reasoning effort (no `temperature` or `top_p` exposed).
- **Web Search**: Declares official server-side tools `[{"type": "deepseek_web_search"}, {"type": "deepseek_read_url"}]`.
- **Multi-turn Fidelity**: Assistant messages preserve `reasoning_content` and `server_tool_calls` verbatim across subsequent turns, and parse `delta.annotations` (`url_citation`) and `usage` from the final streaming chunk.
- **Vision**: Attached screenshots or pasted clipboard images are sent inline as `image_url` base64 data URIs with `"detail": "original"`.
