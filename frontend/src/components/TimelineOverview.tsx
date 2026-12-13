import { useMemo } from 'react';
import type { Timeline, TimeRange } from '../workspace-model';

interface OverviewProps {
  timeline?: Timeline;
  view: TimeRange;
  extent: number;
  side: TimeRange;
  onView: (range: TimeRange) => void;
  onReset: () => void;
}

export function TimelineOverview({ timeline, view, extent, side, onView, onReset }: OverviewProps) {
  const path = useMemo(() => {
    const values = (Object.values(timeline?.series ?? {})[0] ?? [])
      .filter(([seconds]) => seconds * 1000 >= side.from_ms && seconds * 1000 <= side.to_ms);
    const valid = values.flatMap(([, value]) => value === null ? [] : [value]);
    if (!valid.length) return '';
    const min = Math.min(0, ...valid), max = Math.max(0, ...valid);
    let gap = true;
    return values.map(([seconds, value]) => {
      if (value === null) { gap = true; return ''; }
      const prefix = gap ? 'M' : 'L';
      gap = false;
      return `${prefix}${1000 * (seconds * 1000 - side.from_ms) / extent},${17 - 14 * (value - min) / Math.max(.001, max - min)}`;
    }).join(' ');
  }, [timeline, side.from_ms, side.to_ms, extent]);

  const nearEnd = view.from_ms >= extent * .85;
  return (
    <div className="overview-track" title="拖动两端调整查看范围，双击还原缩放。统计选区不变。"
      onDoubleClick={onReset}>
      <svg viewBox="0 0 1000 20" preserveAspectRatio="none" aria-hidden="true">
        <path d={path} fill="none" stroke="#7ca3c5" strokeWidth="1" />
      </svg>
      <span style={{ left: 100 * view.from_ms / extent + '%', width: 100 * (view.to_ms - view.from_ms) / extent + '%' }} />
      <input type="range" className="overview-thumb-start" style={{ zIndex: nearEnd ? 4 : 2 }}
        aria-label="查看范围起点" aria-valuetext={view.from_ms / 1000 + ' 秒'}
        min={0} max={extent} step="any" value={view.from_ms}
        onChange={e => onView({ ...view, from_ms: Math.max(0, Math.min(Number(e.target.value), view.to_ms - 1)) })} />
      <input type="range" className="overview-thumb-end" style={{ zIndex: nearEnd ? 2 : 3 }}
        aria-label="查看范围终点" aria-valuetext={view.to_ms / 1000 + ' 秒'}
        min={0} max={extent} step="any" value={view.to_ms}
        onChange={e => onView({ ...view, to_ms: Math.min(extent, Math.max(view.from_ms + 1, Number(e.target.value))) })} />
    </div>
  );
}
