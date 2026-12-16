import { Icon } from './ui/icons';
import { lazy, Suspense, useCallback, useEffect, useMemo, useRef, useState } from 'react';
import type { ReactNode } from 'react';
import type { Marker } from './protocol';
import type { CoreBridge } from './bridge';
import { FloatingPanel } from './FloatingPanel';
import { TimelineOverview } from './components/TimelineOverview';
import { sceneLabels, shiftedLabels, type SceneLabel } from './labels';
import type { Point } from './chart-data';
import { displayedMetrics, rangeText, type ChartFilter, type TimeRange, type Timeline } from './workspace-model';
import { recordWindow } from './timeline-view';
import { validateCustomRange } from './hooks/useCompareSlots';
import { useTimeline } from './hooks/useTimeline';

const Chart = lazy(() => import('./Chart').then(module => ({ default: module.Chart })));
export const outsideComparisonRange = '该时段没有 B 侧数据，请在 B 的有效区间内拖选。';

interface MetricWorkspaceProps {
  activeInterfaces?: string[];
  viewport?: { current: { view?: TimeRange; follow: boolean; record?: string } };
  currentLabel?: Marker;
  savedLabels?: Marker[];
  onEditLabel?: (label: SceneLabel) => void;
  initialFilter?: ChartFilter;
  onVisibleMetricsChange?: (ids: string[], filter: ChartFilter) => void;
  metadataRevision?: string;
  status?: ReactNode | ((timeline: Timeline | null) => ReactNode);
  core: CoreBridge;
  recordId?: string;
  durationMs: number;
  origin?: string;
  fpsThreshold?: number;
  metrics: string[];
  labels: Record<string, string>;
  live: boolean;
  points?: Point[];
  selection?: TimeRange;
  onSelection: (range?: TimeRange) => void;
  onError: (message: string) => void;
  compare?: { recordId: string; range?: TimeRange; durationMs: number };
}

function projectPoints(timeline: Timeline | undefined, side?: TimeRange, fallback: Point[] = []) {
  if (!timeline) return fallback;
  const offset = (side?.from_ms ?? 0) / 1000;
  return Object.entries(timeline.series).flatMap(([id, values]) =>
    (side ? values.filter(([seconds]) => seconds * 1000 >= side.from_ms && seconds * 1000 <= side.to_ms) : values)
      .map(([seconds, value]) => ({ seconds: seconds - offset, values: { [id]: value } })),
  ).sort((a, b) => a.seconds - b.seconds);
}

export function MetricWorkspace({
  viewport, core, recordId, durationMs, origin = '0', fpsThreshold, metrics, labels, live, points,
  selection, onSelection, onError, compare, status, onEditLabel, metadataRevision, currentLabel,
  savedLabels = [], initialFilter, onVisibleMetricsChange, activeInterfaces,
}: MetricWorkspaceProps) {
  const b = (compare && selection) || { from_ms: 0, to_ms: durationMs };
  const a = compare?.range ?? { from_ms: 0, to_ms: compare?.durationMs ?? 0 };
  const extent = Math.max(1, b.to_ms - b.from_ms, a.to_ms - a.from_ms);
  // A comparison window is relative to BOTH selected origins. Reusing it after
  // changing either side would silently show a different part of the record.
  const scope = compare ? JSON.stringify([recordId, b, compare.recordId, a]) : recordId;
  const saved = viewport?.current.record === scope ? viewport?.current : undefined;
  const [zoom, setZoom] = useState({ scope, view: saved?.view, follow: saved?.follow ?? true });
  const view = zoom.scope === scope ? zoom.view : undefined;
  const follow = zoom.scope !== scope || zoom.follow;
  const visibleRange = view ?? {
    from_ms: live && follow ? Math.max(0, extent - 600000) : 0, to_ms: extent,
  };
  const changeView = (next?: TimeRange) => setZoom({ scope, view: next, follow: false });
  const resetView = () => changeView();
  useEffect(() => {
    if (viewport) viewport.current = { view, follow, record: scope };
  }, [viewport, view, follow, scope]);

  const [from, setFrom] = useState('0'), [to, setTo] = useState('');
  const lastRecord = useRef(recordId);
  useEffect(() => {
    if (lastRecord.current === recordId) return;
    lastRecord.current = recordId;
    setFrom('0');
    setTo('');
  }, [recordId]);

  const [visible, setVisible] = useState(() => displayedMetrics(metrics, initialFilter));
  const onDisplay = useCallback((ids: string[], filter: ChartFilter) => {
    setVisible(ids);
    onVisibleMetricsChange?.(ids, filter);
  }, [onVisibleMetricsChange]);
  const queried = Array.from(new Set([...visible, ...metrics.filter(id => id === 'tool_jank' || id === 'tool_big_jank')]));
  const timeline = useTimeline({
    core, scope, recordId, metrics: queried, metadataRevision, onError,
    range: recordWindow(b, visibleRange),
    viewKey: live ? JSON.stringify([view, follow]) : undefined,
    refresh: live ? String(Math.floor(durationMs / 1000)) : undefined,
  });
  const baseline = useTimeline({
    core, scope, recordId: compare?.recordId, metrics: visible, onError,
    range: recordWindow(a, visibleRange),
  });
  const zoomed = visibleRange.from_ms > 0 || visibleRange.to_ms < extent;
  const overview = useTimeline({
    core, scope, recordId: zoomed && visible.length ? recordId : undefined, metrics: visible.slice(0, 1),
    range: b, overview: true, refresh: live ? String(Math.floor(durationMs / 30000)) : undefined,
  });
  const chartPoints = useMemo(() => projectPoints(timeline, compare ? b : undefined, live || compare ? undefined : points),
    [timeline, scope, live, points]);
  const baselinePoints = useMemo(() => projectPoints(baseline, a), [baseline, a.from_ms, a.to_ms]);
  const allLabels = sceneLabels(timeline?.labels ?? savedLabels, origin, durationMs, live, currentLabel);
  const bLabels = compare ? shiftedLabels(allLabels, b, b.from_ms) : allLabels;
  const aLabels = baseline ? shiftedLabels(
    sceneLabels(baseline.labels ?? [], baseline.origin_host_ns ?? '0', baseline.duration_ms ?? a.to_ms, false),
    a, a.from_ms,
  ) : [];
  const events = (timeline?.collection_events ?? [])
    .filter(event => event.from_ms <= b.to_ms && (event.to_ms ?? b.to_ms) >= b.from_ms)
    .map(event => ({
      ...event, from_ms: Math.max(0, event.from_ms - b.from_ms),
      to_ms: event.to_ms == null && !compare ? null : Math.min(event.to_ms ?? b.to_ms, b.to_ms) - b.from_ms,
    }));

  const select = (range?: TimeRange) => {
    if (range && live) changeView(visibleRange);
    onSelection(range);
    if (range) {
      setFrom(String(range.from_ms / 1000));
      setTo(String(range.to_ms / 1000));
    }
  };
  const selectFromChart = (range: TimeRange) => {
    const original = recordWindow(b, range);
    if (original) select(original);
    else if (compare) onError(outsideComparisonRange);
  };

  return (
    <section className="metric-workspace surface-card top-lit-frame" aria-label="连续曲线工作台">
      <div className="chart-scroller">
        <Suspense fallback={<div className="empty-chart">正在加载图表…</div>}>
          <Chart
            activeInterfaces={activeInterfaces}
            sceneLabels={bLabels} baselineLabels={aLabels} comparing={!!compare} onEditLabel={onEditLabel}
            status={typeof status === 'function' ? status(timeline ?? null) : status}
            fpsThreshold={fpsThreshold} initialFilter={initialFilter} onDisplayChange={onDisplay} points={chartPoints} metrics={metrics}
            labels={labels} selection={compare && selection ? { from_ms: 0, to_ms: b.to_ms - b.from_ms } : selection}
            viewRange={visibleRange} extentMs={extent} onView={changeView} onResetView={resetView}
            collectionEvents={events} eventsTruncated={timeline?.collection_events_truncated}
            onSelect={selectFromChart} baseline={baselinePoints}
          />
        </Suspense>
      </div>
      <TimelineOverview timeline={zoomed ? overview : timeline} view={visibleRange} extent={extent}
        side={b} onView={changeView} onReset={resetView} />
      <div className="range-tools">
        <span className="range-selection">
          统计：{rangeText(selection)}
          {selection && <button type="button" aria-label="取消统计选区，恢复全程统计" title="恢复全程统计" onClick={() => select(undefined)}><Icon name="close" /></button>}
        </span>
        {view && zoomed && <button type="button" onClick={resetView}>还原缩放</button>}
        {live && <button type="button" onClick={() => setZoom({ scope, follow: !follow, view: undefined })}>
          {follow ? '暂停跟随' : '恢复实时跟随'}
        </button>}
        <FloatingPanel label="精确范围" trigger="精确范围" className="range-form">
          <form className="precise-fields" onSubmit={e => {
            e.preventDefault();
            const checked = validateCustomRange(from, to, durationMs);
            if (!checked.range) { onError(checked.error ?? '请检查起止时间'); return; }
            select(checked.range);
          }}>
            <label>区间起点（秒）<input type="number" min={0} step={0.1} value={from} onChange={e => setFrom(e.target.value)} /></label>
            <label>区间终点（秒）<input type="number" min={0} step={0.1} value={to} onChange={e => setTo(e.target.value)} /></label>
            <button type="submit" className="primary">应用区间</button>
          </form>
        </FloatingPanel>
      </div>
    </section>
  );
}
