import { useEffect, useState } from 'react';
import { summarySeries, validReading } from '../metric-components';
import type { Metric, Summary } from '../protocol';
import { interfaceMetric } from '../network-display';

// A gap changes the current reading, not whether this session has a curve.
export function useLiveSeries(
  session: string | undefined, selected: string[], metrics: Record<string, Metric>, summary: Summary | null,
) {
  const [seen, setSeen] = useState<{ session: string; ids: string[]; active: string[] }>();
  const previous = session && seen?.session === session ? seen : undefined;
  const valid = new Set(previous?.ids);
  const activity = new Set(previous?.active);
  if (session) {
    for (const [id, metric] of Object.entries(metrics)) if (validReading(metric)) {
      valid.add(id);
      if (interfaceMetric(id) && metric.value > 0) activity.add(id);
    }
    if (summary) for (const id of summarySeries({ ...summary, selected_metrics: selected })) valid.add(id);
    for (const [id, stat] of Object.entries(summary?.metrics ?? {})) {
      if (interfaceMetric(id) && (stat.max ?? 0) > 0) activity.add(id);
    }
  }
  const ids = [...valid];
  const active = [...activity];
  useEffect(() => {
    if (session && (ids.length > (previous?.ids.length ?? 0) || active.length > (previous?.active.length ?? 0))) {
      setSeen({ session, ids, active });
    }
  }, [session, ids, active, previous]);
  return {series: selected.flatMap(parent => ids.filter(id => id === parent || id.startsWith(parent + '.'))), active};
}
