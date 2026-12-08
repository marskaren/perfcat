# PerfCat

Windows 桌面 Android 性能采集与本地分析工具。

## 模块结构

- `desktop-shell/`：Tauri 2 Rust 宿主，管理 Core 子进程、受限 IPC、心跳、Windows Job、关闭与恢复。
- `core/`：C++20 Core，唯一拥有采集状态，负责 ADB、能力探测、采集协调、SQLite、统计、历史与导出队列。
- `android-helper/`：不安装 APK 的 arm64 原生辅助采集程序，以 ADB shell 身份运行，具有独立 BOOTTIME 租约和身份校验。
- `android-api/`：可选的 Android 电量租约服务模块。
- `frontend/`：React / TypeScript / ECharts 中文界面，只渲染 Core 状态。
- `protocol/`：带版本号的控制协议 JSON Schema。
- `packaging/`：Windows 便携版 / 安装器打包脚本。

手机数据仅保存在本机。工具不会启动、停止、重启或操控被测应用。不同手机的可读指标不同；缺失数据保留为空值并显示原因。

- 系统 Jank 已接入 Android Perfetto FrameTimeline，详见 [FrameTimeline 接入说明](core/FRAMETIMELINE.md)。
- 工具 Jank / BigJank 独立采集算法见 [算法与状态](core/JANK.md)。
- 流畅度统计 v2 见 [ANALYSIS_V2.md](core/ANALYSIS_V2.md)。

## 依赖准备与开发构建

在 PowerShell 7 中执行。需要 Node.js、CMake、Ninja、MSVC、Windows SDK、Rust 和 Android NDK。

### 1. 拉取 C/C++ 第三方源码依赖

`core/vendor/` 下仅保留了依赖清单（`dependencies.json`、`export-dependencies.json`），首次构建前请先运行脚本拉取并校验 `nlohmann-json`、`sqlite`、`zlib`、`libxlsxwriter`：

```powershell
pwsh -NoLogo -NoProfile -File core/tools/fetch-deps.ps1
```

### 2. 构建前端、Core 与桌面应用

```powershell
cd frontend
npm ci
npm run build
cd ..

. .\scripts\Enter-Toolchain.ps1
pwsh -NoLogo -NoProfile -File core/tools/build-windows.ps1
pwsh -NoLogo -NoProfile -File scripts/Build-Desktop.ps1 -Mode release
```

Core 的首次 CMake 配置和 helper 构建方式见对应模块 README。桌面生产构建必须启用 `custom-protocol`，让 WebView 加载内嵌前端。

## 打包与发布

在源码根目录运行：

```powershell
pwsh -NoLogo -NoProfile -File packaging/Build-Release.ps1
```

默认输出目录配置在 `packaging/release-config.json`（可通过 `-OutputDirectory` 覆盖）。需要 ZIP 时加 `-CreateZip`，需要安装器时加 `-Installer`。详细参数见 [packaging/README.md](packaging/README.md)。
