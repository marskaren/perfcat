# C++ Core

`perfcat-core` 是 Windows 原生 C++20 进程，独占采集生命周期、指标选项、统计、SQLite 持久化和作业登记。Rust/Tauri 通过标准输入输出交换有界协议帧；生产路径不需要 Python/Node。Node 仅用于可重复的 IPC 验收脚本。

## 构建与运行

本仓库固定版本依赖和已验证的便携工具链位于 `work/toolchains`，不要求修改系统 PATH。在仓库根目录执行：

```powershell
pwsh -NoLogo -NoProfile -File core/tools/fetch-deps.ps1
pwsh -NoLogo -NoProfile -File core/tools/build-windows.ps1
pwsh -NoLogo -NoProfile -File core/tools/build-core-only.ps1
```

也可在 PowerShell 7 中手动配置：

```powershell
. ./scripts/Enter-Toolchain.ps1
cmake -S . -B build/windows -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/windows
ctest --test-dir build/windows --output-on-failure
```

产物位于 `build/windows/core`。Core、`perfcat-export-worker.exe`、`perfcat-archive-worker.exe` 必须放在同一目录。Android arm64 helper 的路径由宿主显式传入；其他 ABI 当前未验收。所有 C/C++ 目标使用静态 MSVC 运行库。

```text
perfcat-core.exe --data-dir "D:/数据目录" --adb "D:/platform-tools/adb.exe" --helper "D:/bin/perfcat-helper"
```

Core 的 stdout 专供协议；日志写 stderr。程序先发送 hello。`--version` 写 stderr 后退出。宿主负责私有 Windows Job、ADB server 的外部生命周期及无响应处理。Core 不执行 adb kill-server，不启动、终止或操作被测 App。

## 协议和数据

见 [CONTRACT.md](../protocol/CONTRACT.md) 与 [protocol.schema.json](../protocol/protocol.schema.json)。每帧为 u32 little-endian JSON UTF-8 字节数 + JSON，最大 1 MiB。时间戳、累计计数、序号和修订使用十进制字符串。`start` 接受与进入 recording 是不同事件，停止和取消受终止屏障约束。

`read_record`、对比和报告统计准备在异步任务执行，主协调器继续处理 heartbeat/stop。报告先持久接受 `preparing` 并返回 job_id，随后按接受时冻结的双方配置/标签/区间统计；取消、重试代次和资源让步均进入准备检查点。原始采样页按最多 200 条及字节预算共同限制；结果最多约 512 KiB。客户端必须使用 `next_offset`，不能假定每页有 200 条。单行/元数据或超过 1000 场景标记返回受控错误，原数据不丢弃；任务快照有界，详情通过 `get_*`。

数据目录内容：

- `history.sqlite`：历史目录、命令取消屏障、维护日志及导入索引回执。
- `records/<local-id>/session.sqlite`：封存元数据、原始采样、场景标记和逐帧索引。`blocks/` 内原始块先同步发布，再以 SQLite WAL/FULL 事务提交引用和确认水位；封存后普通编辑只修改 catalog 的版本化标签/分析配置。
- `recoveries/`：显式恢复的新修订；确认块链可用于影子索引重建，原副本保留。`recovery-publication.json` 校验数据库和受管缺口清单，恢复后移动/导入查重仍有效。
- `export-jobs/`、`archive-jobs/`：持久化作业、冻结快照、取消/发布日志与验证结果。

移动历史记录使用复制→同步→校验→目标卷发布→目录事务切换→清理旧副本。删除先提交删除意图；外部报告和 `.aprof` 不属于删除范围。归档支持容器 v1、数据 schema 1/2，使用私有暂存、新本地 ID 和独立目录发布/目录索引提交；保留原数据版本，不作隐式升级。

损坏数据包先失败并给恢复预览，只有用户明确选择且归档 SHA 匹配时才创建部分恢复新记录。缺失范围保留，不能把缺口当作不适用提高覆盖率。运行中场景/预算原子提交，历史支持场景标签 overlay 和按 occurrence 重算；C01–C10 比较使用共享质量规则。

## 当前真实采集范围

`tool_jank` / `tool_big_jank` 已接通，复用同一帧源，不需要 FrameTimeline token。公式、滚动窗口、分母、状态与 v2 数据兼容见 [工具 Jank 契约](JANK.md)。

资源路径使用 Android helper，经 ADB smart socket 原始双向流传输。支持已实测目标上的主进程 CPU、整机 CPU、主进程 RSS、电池、各核频率、各网络接口计数。PSS 权限拒绝时明确不可用。CPU 和网络差分按进程/分段重置；未选独占数据不采集、不生成派生字段。

当前帧路径是实验性 SurfaceFlinger `--latency`：按实际 dump 格式发现候选并独立验证实例编号、PID/完整 UID 或 WM 父链、缓冲和可见性；查询保留原始名称。唯一候选自动选择，多个验证通过的内容层须用 `select_window` 明确选择。手选实例失效后帧保持未知，资源采集继续，结束测试后重新选择。三星、itel、Pixel 原始格式样本见 `tests/fixtures/surface_layers`，本次实现与验收见 `../docs/acceptance/window_selection_20261105/REPORT.md`。500ms 查询，750ms 只提示查询/调度延迟；帧连续性仍按原始行重叠判断。系统 Jank 单独探测，短时实机与离线回放不代表全设备、长期或独立准确性验收。

`long_frames` 已接生产独选链：只统计严格大于 100ms 的有效闭合间隔，与目标帧率/按需更新声明无关；未选帧间隔时不写 `interval_ns`。系统 Jank 已接入 Android Perfetto FrameTimeline 的条件能力探测、持续采集、逐帧分类与持久化；只有目标实际提供可关联分类才可选，未知保留为空。架构、公式、清理与支持限制见 [FrameTimeline 说明](FRAMETIMELINE.md)。早期长帧独选的 74.805% 覆盖属于历史证据；后续 FPS 修复和本次来源接入仍不能替代正式质量/扰动长测。

不同周期 helper TLV 按到期发送。电池批不更新或清空 CPU/RSS/网络基线；CPU与网络各自保存差分区间。最终30秒资源回归含6个电池独立批，CPU只有初始基线等待，RSS没有伪等待，详见验收审计。

帧源 MONOTONIC 通过 helper `--clock` 与 PC 往返边界映射，原始帧保留 host_lower_ns/host_upper_ns。区间查询只纳入上下界完全落在半开区间内的帧，单独返回 uncertain_boundary_frames。没有时钟映射的旧记录仅允许全程查看/导出；精确子区间请求明确拒绝。控制截止仍使用包含休眠的 GetTickCount64，不能把其单位 ns 解释为纳秒精度。

## 验证范围

`core/tests/core_tests.cpp` 是独立原生 fixture harness，目前尚未迁移为方案指定的 GoogleTest。`live_core.mjs` 为真实设备采集链脚本，运行前必须确认用户允许当前设备采集。`archive_ipc_e2e.mjs` 仅复用现有封存 GUI 记录，ADB 路径故意无效，验证字节分页、归档/导入、重算、报告、移动、重启与删除。

证据和未完成项见 [Core 验收审计](../docs/acceptance/core/CORE_ACCEPTANCE.md)。短时真机成功、原生 fixtures、安装包完整发布验收是不同结论；8 小时、断线/休眠/生命周期故障和固定性能预算仍须独立完成。
