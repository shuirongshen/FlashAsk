<p align="center">
  <img src="assets/mark.png" width="56" height="56" alt="">
</p>
<h1 align="center">FlashAsk</h1>
<p align="center">Windows 原生截图问答工具 · <kbd>Alt</kbd> + <kbd>Space</kbd> 唤醒，<kbd>Esc</kbd> 收起</p>
<p align="center">
  <a href="https://github.com/shuirongshen/FlashAsk/releases/latest"><strong>下载 Windows x64 便携版</strong></a> ·
  <a href="CHANGELOG.md">更新记录</a> ·
  <a href="https://github.com/shuirongshen/FlashAsk/issues">反馈问题</a>
</p>

我写 C 的时候，偶尔会盯着一行报错看半天。要是旁边坐着个人，我大概会指着屏幕问一句「这里为什么报错？」

可要把这句话发给 AI，我得先切到浏览器，贴上代码，再回去找那行报错。

我做 FlashAsk，就是想让「这里」两个字也管用。

<p align="center">
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/previews/chat-dark.png">
    <img src="docs/previews/chat.png" width="600" alt="FlashAsk 对话示例。附上 main.c 的截图，问「为什么报错？」，回答指出第 5 行末尾少了一个分号。">
  </picture>
</p>

按下 `Alt + Space`，FlashAsk 先截下眼前的画面，再从屏幕下方弹出[输入框](docs/previews/wake-light.png)。光标已经在里面了。打完字按 `Enter`，回答就从输入框上方展开。

我最喜欢的是最后一下 `Esc`。浮窗收起来，光标回到编辑器，刚好可以把那个分号补上。

## 第一次用

1. 在[下载页](https://github.com/shuirongshen/FlashAsk/releases/latest)选择文件名以 `win64-portable.zip` 结尾的压缩包，解压后运行 `FlashAsk.exe`。程序目前未签名。
2. 打开浮窗底栏的设置，填入自己的 [DeepSeek API Key](https://platform.deepseek.com/)。如果快捷键和别的软件冲突，也可以在这里改。
3. 按 `Esc` 收起浮窗，回到想问的画面，再按 `Alt + Space`。发送前看一眼缩略图，确认这张图可以发出去。

**默认截取前台窗口所在的整块屏幕**，同一块屏幕上的其他窗口也会入镜。点底栏的「截图」可以关掉自动截图，同时移除这次还没发出的自动截图。重新打开后，下次唤醒生效。

## 再问一句

比如刚才那个分号，还可以接着问「那为什么编译器指的是下一行？」

- 想换个话题，按 `Ctrl + N` 开新对话。按 `Ctrl + H` 能翻到[之前的对话](docs/previews/history-light.png)。
- 想只问一小块内容，可以关掉自动截图，自己截好后粘贴进来。也可以拖入图片，每条消息最多六张。
- `Shift + Enter` 换行。回答还没写完就按了 `Esc` 也没关系，收起后它会继续生成。

## 截图去了哪里？

唤醒时，截图先留在本机。只有发送或重新生成时，FlashAsk 才会把问题和相关上下文交给 DeepSeek。**同一对话里的旧图片可能随追问再次发送**，即使已经关掉了自动截图。想从空白上下文开始，按 `Ctrl + N`。

密钥存在 Windows 凭据管理器。对话、已发送的图片和设置保存在 `%LOCALAPPDATA%\FlashAsk\flashask.db`，数据库未加密。用系统看图程序打开图片时，同一目录下的 `preview_cache` 还会留一份预览文件。

## 收起之后

一天里，FlashAsk 大部分时间都在等我按快捷键。收起窗口时，它会释放绘图资源，清理一部分数据库缓存，留下还没写完的草稿。

v1.2.9 优化了浮窗绘制和历史图片加载。发布前的离屏测试里，空浮窗绘制后的进程私有提交量中位数从 35.7 MiB 降到 6.3 MiB。测试条件和完整数据见[性能记录](docs/性能记录.md)。

早期开发时，我拍过两张任务管理器的照片。一张里浮窗还显示着一页积分推导，FlashAsk 那一行写着 **8.4 MB**。另一张里是 **1.9 MB**。这是两个瞬间的读数，实际占用会随图片、对话和系统状态变化。[查看测量记录和方法](docs/性能记录.md)

## 移动和缩放

从 v1.2.9 起，可以按住顶部三个点或旁边的空白处移动浮窗。展开回答后，拖动最上沿或最下沿可以调整高度。连续拖动时的闪烁情况仍待在实际桌面确认。

[已知问题](docs/已知问题.md) · [提交反馈](https://github.com/shuirongshen/FlashAsk/issues/new)

## 从源码构建

FlashAsk 用 C++20 写成。窗口和输入框用 Win32，文字与图形用 DirectWrite 和 Direct2D。SQLite 编进了程序，运行时只需要一个 EXE。

安装 Visual Studio 的「使用 C++ 的桌面开发」工作负载、Windows SDK、CMake 3.22 或更高版本和 Ninja。然后在仓库根目录打开 PowerShell，运行构建脚本。

```powershell
.\build.ps1
```

脚本会构建 Release 并运行核心测试和原生窗口测试。生成的程序在 `build\win64-Release\FlashAsk.exe`。

[Windows CI](https://github.com/shuirongshen/FlashAsk/actions/workflows/windows.yml) · [架构](docs/项目结构.md) · [开发沿革](docs/开发记录.md) · [发布流程](docs/发布流程.md)

## 文件夹怎么找

- `src` 是程序源代码，`tests` 是测试代码，`third_party` 是随项目编译的第三方源码。
- `assets` 放图标和 Windows 资源，`cmake` 放交叉编译配置。
- `docs` 放使用、设计和开发文档，面向开发者的说明文件名已换成中文。
- `build` 放编译结果和便携发布包，旧版本及临时文件在 `build/archive`。
- `CMakeLists.txt`、`build.ps1`、`package.ps1` 和 `test.ps1` 是构建、打包和测试入口，请保留原名。

---

[MIT 许可证](LICENSE) · [第三方许可](docs/THIRD_PARTY_LICENSES.md)

本项目的部分代码、测试和文档使用了 AI 辅助编写。
