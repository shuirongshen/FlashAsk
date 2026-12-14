# FlashAsk

FlashAsk 是一个 Windows 原生截图问答工具。按 `Alt + Space`，它会先截取前台窗口所在的整块屏幕，再在屏幕下方打开输入框。打一句「这里为什么报错？」并按 `Enter`，回答就会向上展开。按 `Esc` 收起，回到原来的工作窗口。

<img src="docs/previews/wake-dark.png" alt="FlashAsk 深色唤醒浮窗，截图、思考、联网及操作按钮均在底部" width="680">

[浅色浮窗](docs/previews/wake-light.png) · [对话预览](docs/previews/chat-dark.png)

## 下载与使用

适用于 Windows x64。到仓库的 Releases 下载 `FlashAsk-1.2.7-win64-portable.zip`，解压并运行 `FlashAsk.exe`。在底栏设置里保存自己的 DeepSeek API Key。FlashAsk 是独立项目，由 DeepSeek API 提供回答。

首次运行如果出现「Windows 已保护你的电脑」，点「更多信息」→「仍要运行」。程序尚未做代码签名，这一步每次换新版都会出现一次。

| 操作 | 快捷键 |
| --- | --- |
| 唤醒或收起 | `Alt + Space` |
| 发送 / 换行 | `Enter` / `Shift + Enter` |
| 新对话 / 历史 | `Ctrl + N` / `Ctrl + H` |

可以在底栏关闭自动截图，或点附件旁的 × 移除单张图片。支持粘贴和拖放，每条消息最多附带六张图片。收起浮窗后，正在生成的回答会继续。

## 图片和本地数据

- 自动截图默认开启。截图在本机准备，在你发送或重新生成时，FlashAsk 才向 DeepSeek 提交当前上下文。同一对话的追问可能再次发送历史图片。需要切断旧上下文时，开启新对话。
- API Key 保存在 Windows 凭据管理器。对话、图片和偏好保存在 `%LOCALAPPDATA%\FlashAsk\flashask.db`，数据库未加密。用系统查看器打开图片时，预览文件写入同一目录下的 `preview_cache`。
- 程序当前未签名。[已知限制](docs/KNOWN_ISSUES.md)

## 性能实测

以下是 Release 构建在 Windows 11（i5-11320H、16 GB、1920×1080）上的一次实测，用进程计数器采样，和任务管理器同源：

| 指标 | 实测 |
| --- | --- |
| 进程创建到主窗口就绪 | 约 0.20 秒 |
| 托盘待机工作集 | 17 MB |
| 托盘待机私有提交 | 4.3 MB |
| 窗口展开、空闲 10 秒后工作集 | 54 MB |
| 窗口展开、空闲 10 秒后私有提交 | 38 MB |
| 空闲 CPU（20 秒平均） | 0.47% |
| 线程 / 句柄 | 7 / 290 |

两点需要说明。任务管理器「内存」列显示的是私有工作集，通常比上表的私有提交小得多，后台待机久了系统还会把工作集裁到几 MB，所以同一个程序可能显示 2 MB，也可能显示 50 MB，都不算错。另外，离屏测试的耗时不能用来推算热键唤醒延迟；唤醒还包括同步截图、缩略图和一次 DWM 提交。

执行 `.\test.ps1 -RunMemoryBench` 可以复现托盘待机那两行数字。窗口展开后的占用取决于历史会话里的图片数量。

## 从源码构建

安装 Visual Studio C++ 桌面开发工具、Windows SDK、CMake 3.22 或更新版本及 Ninja，在 PowerShell 中运行以下命令。

```powershell
.\build.ps1
```

脚本会构建 Release 并运行核心测试和原生窗口测试。可执行文件位于 `build\win64-Release\FlashAsk.exe`。

如果提示「在此系统上禁止运行脚本」，改用 `powershell -ExecutionPolicy Bypass -File .\build.ps1`。

[架构](docs/ARCHITECTURE.md) · [更新记录](CHANGELOG.md) · [发布流程](docs/RELEASING.md)

## 许可

FlashAsk 采用 [MIT 许可证](LICENSE)。随附依赖按各自的许可分发。[第三方许可](docs/THIRD_PARTY_LICENSES.md)

本项目的部分代码、测试和文档使用了 AI 辅助编写。
