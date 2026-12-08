# Windows packaging

Runtime: Windows 11 x64, Microsoft WebView2, private C++ Core, report worker and archive worker, ADB platform-tools, Android arm64 helper. Node, Rust, MSVC, Python and CMake are build-time tools only and must not be included as runtime dependencies.

## 打包与发布

默认输出目录配置在 `release-config.json`（默认 `release/perfcat`，也可通过 `-OutputDirectory` 指定）。目录直接包含最新 `perfcat.exe`。

在源码根目录用 PowerShell 7 执行：

```powershell
# 完整构建并发布最新可运行目录（默认不重复放 ZIP / 安装器）
pwsh -NoLogo -NoProfile -File packaging/Build-Release.ps1
# 只整理并发布已有构建产物；不会编译源码
pwsh -NoLogo -NoProfile -File packaging/Build-Release.ps1 -UseExistingBuild
# 需要分享压缩包和安装器时显式生成
pwsh -NoLogo -NoProfile -File packaging/Build-Release.ps1 -CreateZip -Installer
```

完整流程依次构建 Core / workers、Android helper、锁定依赖的前端和启用 `custom-protocol` 的 Rust release 程序，再清空并重建工具拥有的 `packaging/stage`，校验后发布。`-OutputDirectory` 可指定自定义输出目录，`-NdkDirectory` 可指定官方 NDK r27c 路径。

输出目录包含：

- `perfcat.exe`、`bin/` 内的 Core 和两个 worker、`android/perfcat-helper`。
- `platform-tools/` 内的 ADB、两个 DLL 和必要声明。
- `使用说明.txt` 和覆盖全部便携运行文件的 `build-manifest.json`。
- 仅显式请求时：`Perfcat_windows-x64-portable.zip` 和 `Perfcat_windows-x64-setup.exe`。

中间产物位于 `build/`、`android-helper/build/`、`frontend/dist/`、`desktop-shell/target/` 和 `packaging/stage/`；日志写入忽略的 `work/packaging/build-release.log`。

`PERFCAT_CORE_PATH`、`PERFCAT_ADB_PATH`、`PERFCAT_HELPER_PATH` 仅在开发构建目录内生效；便携版/安装版使用内置资源。`PERFCAT_DATA_DIR` 可指定独立数据目录。

## 使用官方工具链重建

在安装了 Visual Studio C++ / Windows SDK 的 x64 Developer PowerShell 中启动 PowerShell 7（`pwsh`），确保 Rust MSVC 1.90.0、CMake 3.31.7、Ninja 1.12.1、Node/npm 与 Android NDK r27c 可用，先运行 `core/tools/fetch-deps.ps1` 拉取第三方源码依赖，再执行上述打包脚本即可。
