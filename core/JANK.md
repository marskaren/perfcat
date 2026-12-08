# 工具 Jank / BigJank

`tool_jank`、`tool_big_jank` 共用已核验主图层的呈现时间序列，由 Core 计算，不依赖 FrameTimeline token。算法版本为 `perfcat_presented_jank_v1`；系统 `system_jank` 独立保留。完整公式、示例和验收边界见 [实施方案](../docs/Jank_改造方案_2026-11-03.md)。

实时卡片显示**最近完整 1 秒的次数**，展开后显示本次累计；历史、选区、A/B、HTML/Excel 由逐帧唯一事件汇总。有效零、预热、等待后继帧、来源失效及不适用分别显示。

<details>
<summary>算法及状态契约</summary>

令当前间隔为 `T`，此前三个有效间隔之和为 `S`（整数纳秒）：

```text
Jank    = 3*T > 2*S && 12*T > 1,000,000,000
BigJank = 3*T > 2*S && T > 125,000,000
```

严格大于，整数溢出拒绝分类。前三间隔为预热；突发间隔也进入历史。BigJank 属于 Jank，不能相加为总次数。稳定低帧率可能得到零，须结合 FPS、长帧分析。

```mermaid
stateDiagram-v2
    [*] --> baseline
    baseline --> warmup: 首个有效端点
    warmup --> accumulating: 三个间隔后开始分类
    accumulating --> complete: 连续可判定覆盖满1秒
    complete --> complete: 新呈现更新窗口
    complete --> waiting: 无后继帧
    waiting --> complete: 连续性仍有证明
    complete --> baseline: 来源/图层/代次/刷新周期改变或缺口
    waiting --> baseline: 连续性丢失
    warmup --> baseline: 条件边界或来源失效
    complete --> not_applicable: 按需更新或目标不适用
    not_applicable --> baseline: 恢复适用
```

这是指标内部流程，不改变会话 `lifecycle`。历史与滚动队列在断段时清空，累计已确认事件保留；重复旧批次不延长健康有效期。滚动窗口为 `[最后呈现时间+1ns−1s, 最后呈现时间+1ns)`，最多 4096 个间隔，溢出重新预热。

</details>

<details>
<summary>汇总、持久化与兼容</summary>

| 字段 | 定义 |
| --- | --- |
| `valid_interval_count` / V | 当前范围内有效、适用的闭合间隔数 |
| `eligible_interval_count` / E | 有足够连续历史且可判定的间隔数 |
| `event_count` / N | 唯一命中事件数；E=0 时为空 |
| `event_ratio` | `100*N/E` |
| `evaluation_coverage` | `100*E/V`，与采集时间覆盖 `coverage` 分开 |
| `evaluated_time_ns` | 可判定间隔映射到 PC 后、裁剪到选区的时间并集 |
| `event_rate_per_10min` | `N * 600e9 / evaluated_time_ns` |

区间按闭合端点的上下界完全落在选区内归属；使用采集时已冻结的前三间隔证据，不在选区开头重新预热。A/B 默认比较每 10 分钟率；算法定义不一致拒绝比较，算法覆盖或时间覆盖低于 99%、E<100 等仅作观察。工具公式不依赖目标 FPS；按需场景不适用，未知更新预期仅供观察。

新记录 `data_schema_version=2`、SQLite `user_version=2`。`frames` 增加 `tool_jank`、`tool_big_jank`、`tool_jank_epoch`、`tool_jank_status`、`tool_jank_prev3_sum_ns`；未选事件为空，不将工具分类写入 `jank`。只选工具指标也保存所需的 `interval_ns`。64 位时间和算法分段在 JSON/Excel 中保留文本。

归档容器仍为 v1，两种布局均携带数据 v2；v1 旧记录只读兼容，不自动追加新派生字段。缺块恢复撤销缺少历史的分类与受影响的完整滚动窗口；原分类保留在 `recovery_original_tool_jank`，缺少前端点的间隔不计入 V。旧程序不能降级打开 v2。

Core/宿主/worker 以 `perfcat-collection-time-v3` 检查组件一致性。替换程序时使用整套目录。

</details>

<details>
<summary>维护入口与复核</summary>

| 责任 | 入口 |
| --- | --- |
| 分类、窗口与汇总 | [jank.cpp](src/jank.cpp)、[jank.hpp](include/perfcat/jank.hpp) |
| 生命周期、选择与帧复用 | [coordinator_frames.inc](src/coordinator_frames.inc)、[frame_metrics.hpp](include/perfcat/frame_metrics.hpp) |
| 历史及坏块恢复 | [storage_frame_summary.inc](src/storage_frame_summary.inc)、[archive_jank_recovery.inc](src/archive_jank_recovery.inc) |
| 数据校验 | [data_schema.hpp](include/perfcat/data_schema.hpp)、[协议 Schema](../protocol/protocol.schema.json) |
| 独立真机复算 | [verify_tool_jank.py](tests/verify_tool_jank.py) |

原生 `tool-jank-contracts` 及 Core/比较/报告/归档 fixture 覆盖正例与边界；真机采集、状态、开销及归档脚本位于 `core/tests/*tool_jank*`。这些脚本属于测试，生产采集器不操控游戏、不注入样本。

</details>
