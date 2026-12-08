# FrameTimeline 系统 Jank 数据源

2026-11-03 接入，source ID：`perfetto_frametimeline_presented_v1`。当前为实验支持，Android 12/API 31 是必要条件，目标渲染路径实际输出可关联的 SurfaceFrame 才能启用。实现见 `src/frametimeline.cpp`、`src/frame_collector.cpp` 和 `src/coordinator_frames.inc`。

## 采集与探测

Core 通过 ADB shell 启动手机自带的 `perfetto`，只启用 `android.surfaceflinger.frametimeline`。无需 root、APK、外部 Python、Trace Processor 或运行时下载。Python/官方 Trace Processor 仅用于开发验收交叉核对。

使用二进制 TraceConfig，字段依据固定的 Perfetto v59.1 protobuf schema。配置为 2 MiB 环形缓冲、8 MiB 文件上限、60 秒 duration、250ms 文件写出和 flush；请求使用 suspend-aware duration，旧系统是否遵循由其实现决定。每 45 秒启动下一段重叠采集，旧段结束后删除，最多保留三段。有界配置不等于已通过采集扰动或长稳门禁。

当前 Pixel 的 `perfetto -o -` 没有返回可用 trace；生产路径改为 `/data/misc/perfetto-traces/perfcat_ft_<deployment>_ft_<n>.pftrace`，用 ADB 原始二进制流按偏移递增读取。每个读流只传新增字节，解码器容忍 protobuf 跨块拆分。

能力探测先验证目标主图层的 owner、前台、可见性、进程身份及呈现连续性，再采集约 4 秒 FrameTimeline 并等候尾部分类。至少两帧具备明确的一一关联分类且子任务清理成功，才将系统 Jank 设为可选。探测只看到全机 DisplayFrame 时，不启用目标应用 Jank。

只有用户选择 `system_jank` 后，正式采集才持续启动此来源。FPS 单独采集不承担持续 Perfetto 开销。并选时，帧批延迟约 750ms 等候系统分类；停止后不补写迟到分类，尾部缺口计入质量。

## 分类与帧关联

1. 仅解码 ActualSurfaceFrameStart、ActualDisplayFrameStart 和 FrameEnd；expected 帧不能代替实际帧。
2. SurfaceFrame PID 必须匹配当前目标，图层名必须匹配已核验主图层，仅允许移除 Perfetto 的 `TX - ` 前缀。
3. 只接受 `is_buffer=true`、明确 present type 为 on-time/late/early 的 SurfaceFrame。dropped/unknown 不进入呈现帧分类。
4. 通过 display frame token 找到已闭合的 ActualDisplayFrame，使用其结束时间与 SurfaceFlinger 呈现时间关联。支持 MONOTONIC 与 BOOTTIME，通过 helper 的实测差值映射；未知时钟拒绝分类。匹配容差为 ±1ms，多个候选保持未知。
5. 同一 SurfaceFrame/display token 组合最多分类一个目标呈现时间；批内歧义、跨批重复消费、重叠采集段分类矛盾均保留为未知。此匹配策略仍需更多设备和渲染路径验证。
6. 使用 Perfetto 的 Self Jank / Other Jank 位定义；明确 None 为 non-jank。Buffer Stuffing 或 SurfaceFlinger Stuffing 单独出现属于延迟状态，不直接算 deadline jank。未指定、未知位、None 与其他位冲突、Dropped 标记均为未知。原始位掩码始终保留。

原始证据包括 PID、图层、surface/display token、jank_type、present_type、各时间戳/时钟、匹配偏差和算法版本。64 位 token/时间以十进制字符串保存，避免 JavaScript/Excel 精度丢失。

## 统计与数据契约

- Jank 数 = 已明确分类为 janky 的目标呈现帧数。
- Jank 占比 = Jank 数 / 明确分类的目标呈现帧数。
- 分类覆盖率 = 明确分类的目标呈现帧数 / 有效目标呈现帧数。
- 没有明确分类时，数量和占比为 `null`；不填假零值，不使用工具慢帧结果代替系统分类。
- 时间覆盖与分类覆盖是不同量。A/B 正式比较仍要求两侧分类覆盖均 ≥99%，并满足其他比较门禁。

SQLite `frames` 增加可空的 `jank` 与 `jank_evidence` 列；schema 1 的旧记录继续可读。实时卡片、历史/区间统计、HTML、Excel、A/B 双方逐帧明细、SQLite snapshot 和独立数据块归档均保留此语义。旧数据缺少分类时不追算系统 Jank。

## 边界与清理

解码器限定单 packet 2 MiB、输入缓冲 4 MiB、未闭合事件 8192、display/surface 缓存各 2048、已消费关联 4096。数据包丢失后本段停止提供分类，下一轮完整来源才可能恢复；未知协议/时钟保留错误原因。

每个子任务先记录 PID 和 `/proc/<pid>/stat` start time。停止/修复只对当前 deployment 下记录且身份仍一致的 `perfetto` 发 SIGINT，不执行全局 `perfetto --stop`，不停止系统或其他工具的 trace。确认结束后清理其 trace 与身份文件；清理失败继续进入现有 Core 清理重试流程。

当前真机能产生系统 DisplayFrame，但该 Unity 游戏没有目标 SurfaceFrame。界面因此会显示来源名称和具体不可用原因。不能用全机 SurfaceFlinger 的 Jank 填入游戏卡片。详情见 [本次验收](../docs/acceptance/frametimeline_20261103/验收报告_FrameTimeline_2026-11-03.md)。

## 固定参考

- [FrameTimeline 官方说明及 SurfaceView 限制](https://perfetto.dev/docs/data-sources/frametimeline)
- [v59.1 FrameTimelineEvent schema](https://github.com/google/perfetto/blob/v59.1/protos/perfetto/trace/android/frame_timeline_event.proto)
- [v59.1 TracePacket / 时钟字段](https://github.com/google/perfetto/blob/v59.1/protos/perfetto/trace/trace_packet.proto)
- [v59.1 TraceConfig](https://github.com/google/perfetto/blob/v59.1/protos/perfetto/config/trace_config.proto)
- [v59.1 官方分类实现](https://github.com/google/perfetto/blob/v59.1/src/trace_processor/importers/proto/frame_timeline_event_parser.cc)
