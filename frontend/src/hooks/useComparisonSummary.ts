import { useEffect, useState } from 'react';
import { errorText, type CoreBridge } from '../bridge';
import type { Summary } from '../protocol';
import type { CompareSlotState } from './useCompareSlots';

export function useComparisonSummary(core: CoreBridge, slot?: CompareSlotState) {
  const [result, setResult] = useState<{ key: string; summary?: Summary; error?: string }>();
  const [attempt, setAttempt] = useState(0);
  const record = slot?.detail?.record;
  const ready = !!record && !slot?.loading && !slot?.rangeError && core.getState().connected;
  const instance = core.getState().snapshot?.core_instance_id;
  const key = JSON.stringify([
    instance, record?.id, record?.sealed_data_revision, record?.analysis_revision,
    record?.metadata_revision, slot?.range, attempt,
  ]);

  useEffect(() => {
    setResult(undefined);
    if (!ready || !record) return;
    // A paginated read_record can carry only the summary of its filter.
    // Even for the whole recording, ask Core for this exact revision.
    const { id, sealed_data_revision, analysis_revision, metadata_revision } = record;
    const queryId = crypto.randomUUID();
    let alive = true;
    void core.command<{ summary: Summary }>('query_range_summary', {
      record_id: id,
      expected_revisions: { sealed_data_revision, analysis_revision, metadata_revision },
      ...(slot?.range ? { interval: slot.range } : {}),
      query_id: queryId,
    }).then(({ summary }) => {
      if (alive) setResult({ key, summary });
    }).catch(e => {
      if (alive) setResult({ key, error: errorText(e) });
    });
    return () => {
      alive = false;
      void core.command('cancel_query', { query_id: queryId }).catch(() => {});
    };
  }, [core, key, ready, record, slot?.range]);

  const current = ready && result?.key === key ? result : undefined;
  return {
    summary: current?.summary ?? null,
    pending: ready && !current,
    error: current?.error,
    retry: () => setAttempt(n => n + 1),
  };
}
