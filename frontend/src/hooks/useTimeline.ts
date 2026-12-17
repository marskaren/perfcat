import { useEffect, useMemo, useRef, useState } from 'react';
import { errorText, type CoreBridge } from '../bridge';
import type { Timeline, TimeRange } from '../workspace-model';

interface TimelineRequest {
  core: CoreBridge;
  recordId?: string;
  range?: TimeRange;
  metrics: string[];
  scope?: string;
  viewKey?: string;
  refresh?: string;
  metadataRevision?: string;
  overview?: boolean;
  onError?: (message: string) => void;
}

// Keep the last projection while zooming within the same record. A different
// alignment or a window entirely outside this side must not show stale data.
export function useTimeline({
  core, recordId, range, metrics, scope, viewKey, refresh, metadataRevision, overview, onError,
}: TimelineRequest) {
  const [result, setResult] = useState<{
    core: CoreBridge; source: string; metricKey: string; metadataRevision?: string; data: Timeline;
  }>();
  const queue = useRef<{ running: boolean; next?: () => void }>({ running: false });
  const schedule = useRef<((nextRange: TimeRange) => void) | null>(null);
  const latestError = useRef(onError);
  latestError.current = onError;
  const live = refresh !== undefined;
  const source = JSON.stringify([recordId, scope, overview, live]);
  const metricKey = JSON.stringify(metrics);
  const enabled = !!recordId && !!range && range.to_ms > range.from_ms;
  useEffect(() => {
    if (!enabled) return;
    let alive = true;
    let pending: string | undefined;
    let timer: ReturnType<typeof setTimeout> | undefined;
    let latestRange = range;
    const slot = queue.current;
    const run = async () => {
      timer = undefined;
      // Core cancellation is cooperative. Even a replacement view waits for
      // the previous command to settle, keeping only the newest request.
      if (slot.running) {
        slot.next = run;
        return;
      }
      slot.running = true;
      // Pin the range for the entire projection, including later batches.
      const queryRange = latestRange;
      const batchSize = 16;
      const maxPoints = overview ? 200 : Math.min(1000, Math.floor(10000 / Math.max(1, metrics.length)));
      let combined: Timeline | undefined;
      try {
        // An empty selection still needs labels and collection events.
        for (let i = 0; i === 0 || i < metrics.length; i += batchSize) {
          pending = crypto.randomUUID();
          const data = await core.command<Timeline>('query_timeline', {
            record_id: recordId, ...queryRange, metric_ids: metrics.slice(i, i + batchSize), max_points: maxPoints,
            ...(!overview && { pixel_width: 1200 }), query_id: pending,
          });
          pending = undefined;
          if (!alive) return;
          if (!data?.series) throw new Error('时间轴查询返回格式无效，请更新采集服务。');
          combined = combined ? {
            ...combined, series: { ...combined.series, ...data.series },
            gaps: [...(combined.gaps ?? []), ...(data.gaps ?? [])],
          } : data;
        }
        if (combined) setResult({ core, source, metricKey, metadataRevision, data: combined });
      } catch (error) {
        if (alive) latestError.current?.(errorText(error));
      } finally {
        pending = undefined;
        slot.running = false;
        const next = slot.next;
        slot.next = undefined;
        next?.();
      }
    };
    schedule.current = nextRange => {
      latestRange = nextRange;
      if (timer === undefined && !slot.next) timer = setTimeout(run, overview ? 500 : 180);
    };
    schedule.current(range);
    return () => {
      alive = false;
      schedule.current = null;
      slot.next = undefined;
      clearTimeout(timer);
      if (pending) void core.command('cancel_query', { query_id: pending }).catch(() => {});
    };
  }, [core, source, metricKey, metadataRevision, viewKey, enabled,
      live ? undefined : range?.from_ms, live ? undefined : range?.to_ms]);

  // A clock tick updates the next window without invalidating the current
  // projection. Sub-second snapshots alone must not trigger another query.
  useEffect(() => {
    if (refresh !== undefined && range) schedule.current?.(range);
  }, [refresh]);

  return useMemo(() => {
    if (!enabled || result?.core !== core || result.source !== source) return undefined;
    const sameMetrics = result.metricKey === metricKey;
    const sameMetadata = result.metadataRevision === metadataRevision;
    if (sameMetrics && sameMetadata) return result.data;
    if (!live) return undefined;
    // New labels and filter changes require a fresh query. Keep measured
    // points for the remaining curves until that query finishes.
    const { data } = result;
    const series = sameMetrics ? data.series : Object.fromEntries(
      metrics.filter(id => Object.hasOwn(data.series, id)).map(id => [id, data.series[id]]),
    );
    return { ...data, series, labels: sameMetadata ? data.labels : undefined };
  }, [enabled, core, result, source, live, metricKey, metadataRevision]);
}
