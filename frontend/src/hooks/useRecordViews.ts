import { useCallback, useRef, useState } from 'react';
import type { RecordDetail, Summary } from '../protocol';
import type { CoreBridge } from '../bridge';
import type { TimeRange } from '../workspace-model';
interface LoadedRecordView {
  detail: RecordDetail;
  recordPage: number;
  pageOffsets: number[];
  appliedRange?: TimeRange;
  rangeSummary: Summary | null;
  summaryFor?: TimeRange;
}

export function useRecordViews(core: CoreBridge) {
  const recordGeneration = useRef({ history: 0, ended: 0 });
  const [historyView, setHistoryView] = useState<LoadedRecordView | null>(null);
  const [endedView, setEndedView] = useState<LoadedRecordView | null>(null);
  const [liveRange, setLiveRange] = useState<TimeRange | undefined>();
  const [liveRangeSummary, setLiveRangeSummary] = useState<Summary | null>(null);
  const [liveSummaryFor, setLiveSummaryFor] = useState<TimeRange | undefined>();
  const [liveSummaryRecord, setLiveSummaryRecord] = useState('');
  const [summaryPending, setSummaryPending] = useState(false);
  const summaryQuery = useRef<{ id: string; manual: boolean } | null>(null);
  const summaryGeneration = useRef(0);
  const cancelQuery = useCallback(() => {
    ++summaryGeneration.current;
    setSummaryPending(false);
    const previous = summaryQuery.current;
    summaryQuery.current = null;
    if (previous) void core.command('cancel_query', { query_id: previous.id }).catch(() => {});
  }, [core]);

  const restoreSelection = (scope: 'history' | 'ended' | 'live') => {
    if (scope === 'live') setLiveRange(liveSummaryFor);
    else {
      const update = scope === 'history' ? setHistoryView : setEndedView;
      update((view) => (view ? { ...view, appliedRange: view.summaryFor } : view));
    }
  };
  const openRecordInto = useCallback(
    async (target: 'history' | 'ended', id: string, offset = 0, range?: { from_ms: number; to_ms: number }) => {
      const request = ++recordGeneration.current[target];
      cancelQuery();
      const result = await core.command<RecordDetail>('read_record', {
        record_id: id,
        offset,
        limit: 200,
        ...(range ? { interval: range } : {}),
      });
      if (request !== recordGeneration.current[target]) return;
      const update = (old: LoadedRecordView | null): LoadedRecordView => {
        const prevOffsets = old && old.detail.record.id === id ? old.pageOffsets : [0];
        const nextOffsets =
          offset === 0
            ? [0]
            : prevOffsets.includes(offset)
              ? prevOffsets.slice(0, prevOffsets.indexOf(offset) + 1)
              : [...prevOffsets, offset];
        return {
          detail: result,
          recordPage: offset,
          pageOffsets: nextOffsets,
          appliedRange: range,
          rangeSummary: result.summary,
          summaryFor: range,
        };
      };
      if (target === 'history') setHistoryView(update);
      else setEndedView(update);
    },
    [core, cancelQuery],
  );

  return {
    recordGeneration,
    historyView,
    setHistoryView,
    endedView,
    setEndedView,
    liveRange,
    setLiveRange,
    liveRangeSummary,
    setLiveRangeSummary,
    liveSummaryFor,
    setLiveSummaryFor,
    liveSummaryRecord,
    setLiveSummaryRecord,
    summaryPending,
    setSummaryPending,
    summaryQuery,
    summaryGeneration,
    cancelQuery,
    restoreSelection,
    openRecordInto,
  };
}
