# FlashAsk

按 `Alt + Space`，输入「为什么报错？」，按 `Enter`。FlashAsk 在唤醒前截取前台窗口所在的整块显示器，浮窗出现在当前屏幕下方，发送后向上展开回答。按 `Esc` 收起，回到原来的工作窗口。

FlashAsk 是独立的 Windows x64 原生程序，与 DeepSeek 无官方隶属关系。

## 使用

界面预览　[唤醒窗](docs/previews/wake-light.png) · [深色对话](docs/previews/chat-dark.png) · [浅色对话](docs/previews/chat.png) · [窄窗多图](docs/previews/multi.png)

- 从系统托盘退出旧版本，再双击新版 `FlashAsk.exe`。两个版本共用单实例、凭据和本地历史，程序文件可以单独放置。
- 首次使用点底栏的设置按钮，保存自己的 DeepSeek API Key。若快捷键冲突，从托盘打开设置更换。
- 「截图」开启后，下次唤醒时自动截屏。关闭会撤掉当前尚未发送的自动截图。附件旁的 × 只移除那一张，点附件可预览。最多同时附带六张图片，支持粘贴及拖放。
- `Enter` 发送，`Shift + Enter` 换行。等待截图时可以取消。生成时可以写追问，等回答结束再按回车，或点方块停止。
- `Ctrl + N` 开始新对话，保留草稿和本次附件。`Ctrl + H` 打开历史，单击或按回车打开对话，右键可删除，按 `Esc` 返回。打开另一条对话或新建对话会停止当前生成。
- 每次唤醒会在空输入框中换一句问候。首次发送后窗口展开。收起后继续生成，再次唤醒仍在同一对话。对话中选中文字后，首次按 `Esc` 清除选区。

## 数据与隐私

- 发送前检查截图是否包含其他窗口或敏感信息。截图默认开启。无法定位前台显示器时尝试鼠标所在显示器。预览图片时会将文件写到 `%LOCALAPPDATA%\FlashAsk\preview_cache`，并调用系统图片查看器。
- 发送或重新生成会向 `https://api.deepseek.com/chat/completions` 提交当前上下文。**追问会再次发送历史图片**。关闭自动截图不移除以前发过的图片。要切断旧上下文，用 `Ctrl + N`。已提交的请求无法通过本地删除撤回。
- 密钥使用 Windows 凭据管理器。对话、图片和偏好保存在 `%LOCALAPPDATA%\FlashAsk\flashask.db`，数据库本身未加密。发送失败的内容也可能留在本地。删除单条对话不清除外部预览缓存。设置中清空全部历史时会尝试同时清理预览。
- 本机日志 `crash.log` 用于诊断。分享日志前请检查内容。

## 构建与测试

安装 Visual Studio C++ 桌面开发工具、Windows SDK、CMake 与 Ninja 后，在项目目录运行 `.\build.ps1`。默认的 Release 产物位于 `build\win64-Release\FlashAsk.exe`。脚本自动运行核心单测与离屏窗口测试。已提交的 ICO 可直接编译，修改矢量源后用 `.\assets\build-icon.ps1` 重新生成。

## 项目资料

- [项目审视与后续优先级](docs/REVIEW.md)
- [完整迭代记录](docs/ITERATION_LOG.md)
- [架构说明](docs/ARCHITECTURE.md)
- [性能与验证](docs/PERFORMANCE.md)
- [已知限制](docs/KNOWN_ISSUES.md)
- [第三方许可](docs/THIRD_PARTY_LICENSES.md)
- [更新记录](CHANGELOG.md)

## License

[MIT License](LICENSE)
