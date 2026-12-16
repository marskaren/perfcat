import { MicroBadge } from './ui/controls';
import { networkDetail, networkTotals } from './network-display';
import { useState } from 'react';
import type { Summary } from './protocol';
import { rangeText, statisticLabels } from './workspace-model';
import type { TimeRange } from './workspace-model';

const primary = new Set([
  'observed_total',
  'mean_power_mw',
  'mean_current_ma',
  'mean',
  'max',
  'one_percent_low_fps',
  'p95_ms',
  'p99_ms',
  'event_count',
  'slow_count',
  'long_count',
  'jank_count',
  'stutter_time_ratio',
]);
const countFields: Record<string, string> = {
  slow_count: '慢帧次数',
  slow_ratio: '慢帧占比 %',
  long_count: '长帧次数',
  long_ratio: '长帧占比 %',
  jank_count: '系统 Jank 次数',
  jank_ratio: '系统 Jank 占比 %',
};
const statisticFields = Object.entries({ ...statisticLabels, ...countFields });
const frameCounts = new Set(['slow_frames', 'long_frames', 'system_jank', 'tool_jank', 'tool_big_jank']);

export function RangeInspector({
  summary,
  pending,
  live = false,
  networkSelection = [],
  stale = false,
  resultRange,
  range,
  labels,
  onCancel,
  onCollapse,
  title = '区间统计',
  emptyMessage = '开始测试后，将在此展示全程及所选区间的聚合统计',
}: {
  summary: Summary | null;
  pending: boolean;
  live?: boolean;
  networkSelection?: string[];
  stale?: boolean;
  resultRange?: TimeRange;
  range: TimeRange | undefined;
  labels: Record<string, string>;
  onCancel?: () => void;
  onCollapse?: () => void;
  title?: string;
  emptyMessage?: string;
}) {
  const [expanded, setExpanded] = useState(false);
  const groups = Object.entries(summary?.metrics ?? {}).flatMap(([id, m]) => {
    if (networkDetail(id) && !networkSelection.includes(id)) return [];
    if (id === 'system_network' && networkTotals.some(key => summary?.metrics[key]?.count)) return [];
    if (!live && m.parent_metric_id && !networkTotals.includes(id)) return [];
    if (networkTotals.includes(id) && !m.count) return [];
    const countedFrame = frameCounts.has(id);
    const unavailableCount = countedFrame && m.count === 0;
    const fields = statisticFields.filter(([key]) =>
      Object.hasOwn(m, key) &&
      !((m.observed_total !== undefined || countedFrame) && ['mean', 'max'].includes(key)) &&
      (!live || Number.isFinite(m[key as keyof typeof m])),
    );
    // A group can have valid child readings but no aggregate, e.g. battery level and temperature.
    if (live && (unavailableCount || !fields.some(([key]) => primary.has(key)))) return [];
    return [{id, m, fields, unavailableCount}];
  });
  const hasMore = groups.some(({fields}) => fields.some(([key]) => !primary.has(key)));
  const emptyIdle = !summary && !pending && !live;
  const status = pending
    ? summary
      ? '统计中 · 下方保留上一结果'
      : '统计中…'
    : stale
      ? '当前选区尚无结果 · 下方为上次统计'
      : live
        ? summary
          ? ''
          : '正在加载统计…'
        : summary
          ? '统计完成'
          : '';
  return (
    <aside id="range-inspector-panel" className="range-inspector surface-card top-lit-frame" aria-label="区间统计">
      <header>
        <strong>{title}</strong>
        {hasMore && <button type="button" className="text-button" aria-expanded={expanded}
          onClick={() => setExpanded(v => !v)}>{expanded ? '关键统计' : '全部统计'}</button>}
        {onCollapse && (
          <button type="button" className="text-button" onClick={onCollapse}>
            收起
          </button>
        )}
      </header>
      {emptyIdle ? (
        <div className="range-identity">
          <span role="status">{emptyMessage}</span>
        </div>
      ) : (
        <div className="range-identity">
          {pending && onCancel && <button type="button" onClick={onCancel}>取消统计</button>}
          <b>{rangeText(range)}</b>
          {status && <span role="status">{status}</span>}
        </div>
      )}
      {summary && (
        <div className={pending || stale ? 'previous-summary' : ''}>
          {(pending || stale) && (
            <p className="subtle">上一统计范围：{rangeText(resultRange)}</p>
          )}
          <p className="subtle">{(summary.duration_ms / 1000).toFixed(1)} 秒</p>
          {!!summary.presentation_delay_ms && (
            <p className="subtle">
              已统计至 {((summary.confirmed_through_ms ?? 0) / 1000).toFixed(1)} 秒，后续数据到达后更新。
            </p>
          )}
          {groups.map(({id, m, fields, unavailableCount}) => {
              const rows = (entries: typeof fields) =>
                entries.map(([key, label]) => {
                  const value = (m as unknown as Record<string, unknown>)[key];
                  const unit = ['mean', 'max', 'observed_total'].includes(key)
                    ? m.unit
                    : key === 'one_percent_low_fps'
                      ? 'FPS'
                      : '';
                  if (key === 'fps_below_threshold_ratio')
                    label = `低于 ${(m as unknown as Record<string, unknown>).fps_low_threshold ?? '设定门限'} FPS 的时间 %`;
                  return (
                    <div className="stat-row" key={key}>
                      <span>{label}</span>
                      <b>
                        {typeof value === 'number'
                          ? value.toLocaleString('zh-CN', { maximumFractionDigits: 2 })
                          : '—'}
                        {typeof value === 'number' && unit && (
                          <>
                            {' '}
                            <small>{unit}</small>
                          </>
                        )}
                      </b>
                    </div>
                  );
                });
              return (
                <section className="stat-group" key={id}>
                  <h3>{labels[id] || m.label || id}</h3>
                  {!unavailableCount && rows(fields.filter(([key]) => primary.has(key)))}
                  {!unavailableCount && (!live || m.coverage != null) && (
                    <div className="stat-row">
                      <span>有效数据覆盖率</span>
                      <b>{m.coverage == null ? '—' : m.coverage.toFixed(1) + '%'}</b>
                    </div>
                  )}
                  {unavailableCount && !m.reason && (
                    <p className="subtle">
                      该区间没有可判定的数据
                      {id === 'slow_frames' ? '；工具慢帧需要目标帧率和有效帧间隔' : ''}。
                    </p>
                  )}
                  {m.reason && <p className="subtle">{m.reason}</p>}
                  {m.one_percent_low_small_sample && (
                    <p className="subtle">1% Low 小样本，仅供观察</p>
                  )}
                  {!unavailableCount && fields.some(([key]) => !primary.has(key)) && (
                    <div className="stat-details" hidden={!expanded}>
                      {rows(fields.filter(([key]) => !primary.has(key)))}
                    </div>
                  )}
                  {m.scope === 'whole_device_battery' && (
                    <details className="subtle"><summary>电池统计口径</summary>
                      整机电池侧；{m.complete ? '区间完整' : '有效区间统计'}。有效{' '}
                      {(Number(m.effective_time_ns ?? 0) / 1e9).toFixed(2)} 秒，未知{' '}
                      {(Number(m.unknown_time_ns ?? 0) / 1e9).toFixed(2)} 秒，供电排除{' '}
                      {(Number(m.supply_excluded_time_ns ?? 0) / 1e9).toFixed(2)} 秒。
                      {m.methods
                        ?.map(v =>
                          v === 'trapezoid_device_time_v1'
                            ? '采样梯形积分'
                            : v === 'remaining_counter_delta_v1'
                              ? '剩余量计数器差分'
                              : v,
                        )
                        .join(' / ')}
                      {m.resolution_limited ? '；未检测到超过计数器分辨率的变化' : ''}
                    </details>
                  )}
                </section>
              );
            })}
          {!!summary.threshold_results?.length && (
            <section className="stat-group">
              <h3>绝对阈值判定</h3>
              {summary.threshold_results.map((v, i) => (
                <div key={i}>
                  <b>
                      <MicroBadge tone={v.status}>
                        {v.status === 'passed' ? '通过' : v.status === 'failed' ? '未通过' : '无法判定'}
                      </MicroBadge>{' '}
                    {labels[v.rule.metric_id] ?? v.rule.metric_id}
                  </b>
                  <p className="subtle">
                    {v.reason} · {v.rule.limit} {v.rule.unit}
                  </p>
                </div>
              ))}
            </section>
          )}
        </div>
      )}
    </aside>
  );
}
