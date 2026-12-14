# 发布 FlashAsk

在 PowerShell 中运行 `.\package.ps1`。脚本会构建 Windows x64 Release、执行 CTest，并在 `build\release` 内生成版本对应的 ZIP 和 `SHA256SUMS.txt`。压缩包包括程序、便携版说明、项目许可和第三方许可。

将源码提交推送到远程仓库后，在 GitHub Releases 中选中该提交对应的版本标签。以 [CHANGELOG](../CHANGELOG.md) 的当前版本条目为基础编写发布说明，附上 ZIP 和 `SHA256SUMS.txt`。[GitHub 发布文档](https://docs.github.com/en/repositories/releasing-projects-on-github/managing-releases-in-a-repository)

下载后可以用 `Get-FileHash -Algorithm SHA256` 核对 ZIP。安装包以外的数据目录、旧版本归档和构建目录由 Git 忽略。
