import { useEffect, useState } from 'react';
import type { PageId } from '../constants';
import { errorText, type CoreBridge } from '../bridge';
import type { Summary } from '../protocol';
import type { TimeRange } from '../workspace-model';
import type { useCompareSlots } from './useCompareSlots';
export function useComparisonSummary(
  core: CoreBridge,
  compareState: ReturnType<typeof useCompareSlots>,
  setScopeError: (scope: PageId, message: string | null) => void,
) {
  const [compareBSummary, setCompareBSummary] = useState<Summary | null>(null);
  const [compareBSummaryFor, setCompareBSummaryFor] = useState<TimeRange | undefined>();
  // Query range summary for Compare B slot when its range changes
  useEffect(() => {
    const bSlot = compareState.slots.b;
    setCompareBSummary(null);
    setCompareBSummaryFor(undefined);
    if (!bSlot?.detail) {
      setCompareBSummary(null);
      setCompareBSummaryFor(undefined);
      return;
    }
    if (!bSlot.range) {
      setCompareBSummary(bSlot.detail.summary);
      setCompareBSummaryFor(undefined);
      return;
    }
    let alive = true;
    const queryId = crypto.randomUUID();
    void core
      .command<{ summary: Summary }>('query_range_summary', {
        record_id: bSlot.recordId,
        interval: bSlot.range,
        query_id: queryId,
      })
      .then((r) => {
        if (alive) {
          setCompareBSummary(r.summary);
          setCompareBSummaryFor(bSlot.range);
        }
      })
      .catch((e) => {
        if (alive) setScopeError('compare', errorText(e));
      });
    return () => {
      alive = false;
      void core.command('cancel_query', { query_id: queryId }).catch(() => {});
    };
  }, [
    core,
    compareState.slots.b?.recordId,
    compareState.slots.b?.detail,
    compareState.slots.b?.range?.from_ms,
    compareState.slots.b?.range?.to_ms,
    setScopeError,
  ]);

  return { compareBSummary, compareBSummaryFor };
}
