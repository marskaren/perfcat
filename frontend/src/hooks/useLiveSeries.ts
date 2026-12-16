import { useEffect, useState } from 'react';
import { summarySeries, validReading } from '../metric-components';
import type { Metric, Summary } from '../protocol';

// A gap changes the current reading, not whether this session has a curve.
export function useLiveSeries(
  session: string | undefined, selected: string[], metrics: Record<string, Metric>, summary: Summary | null,
) {
  const [seen, setSeen] = useState<{ session: string; ids: string[] }>();
  const previous = session && seen?.session === session ? seen.ids : [];
  const valid = new Set(previous);
  if (session) {
    for (const [id, metric] of Object.entries(metrics)) if (validReading(metric)) valid.add(id);
    if (summary) for (const id of summarySeries({ ...summary, selected_metrics: selected })) valid.add(id);
  }
  const ids = [...valid];
  useEffect(() => {
    if (session && ids.length > previous.length) setSeen({ session, ids });
  }, [session, ids, previous.length]);
  return selected.flatMap(parent => ids.filter(id => id === parent || id.startsWith(parent + '.')));
}
