import { useEffect, useRef, useState } from 'react';
import { errorText, type CoreBridge } from '../bridge';
import type { Timeline, TimeRange } from '../workspace-model';

interface TimelineRequest {
  core: CoreBridge;
  recordId?: string;
  range?: TimeRange;
  metrics: string[];
  scope?: string;
  refresh?: string;
  metadataRevision?: string;
  overview?: boolean;
  onError?: (message: string) => void;
}

// Keep the last projection while zooming within the same record. A different
// alignment or a window entirely outside this side must not show stale data.
export function useTimeline({
  core, recordId, range, metrics, scope, refresh, metadataRevision, overview, onError,
}: TimelineRequest) {
  const [result, setResult] = useState<{ scope?: string; data: Timeline }>();
  const latestError = useRef(onError);
  latestError.current = onError;
  const key = metrics.join('|');
  const enabled = !!recordId && !!range && range.to_ms > range.from_ms;
  useEffect(() => {
    if (!enabled) return;
    let alive = true;
    let pending: string | undefined;
    const timer = setTimeout(async () => {
      // Core accepts 16 curves per query. Keep one request in flight per view.
      const batchSize = 16;
      const maxPoints = overview ? 200 : Math.min(1000, Math.floor(10000 / Math.max(1, metrics.length)));
      let combined: Timeline | undefined;
      try {
        // An empty selection still needs labels and collection events.
        for (let i = 0; i === 0 || i < metrics.length; i += batchSize) {
          pending = crypto.randomUUID();
          const data = await core.command<Timeline>('query_timeline', {
            record_id: recordId, ...range, metric_ids: metrics.slice(i, i + batchSize), max_points: maxPoints,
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
        if (combined) setResult({ scope, data: combined });
      } catch (error) {
        if (alive) latestError.current?.(errorText(error));
      } finally {
        pending = undefined;
      }
    }, overview ? 500 : 180);
    return () => {
      alive = false;
      clearTimeout(timer);
      if (pending) void core.command('cancel_query', { query_id: pending }).catch(() => {});
    };
    // Live snapshots have a per-second refresh token; including every change
    // of elapsed time here would continually postpone the debounced query.
  }, [core, recordId, scope, key, enabled, refresh, metadataRevision, overview,
      refresh === undefined ? range?.from_ms : undefined, refresh === undefined ? range?.to_ms : undefined]);
  return enabled && result?.scope === scope ? result?.data : undefined;
}
