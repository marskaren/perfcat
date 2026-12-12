import { useCallback, useEffect, useRef, useState } from 'react';
import { errorText, type CoreBridge } from '../bridge';
import type { Summary } from '../protocol';
import type { TimeRange } from '../workspace-model';

interface Result {
  recordId: string;
  range?: TimeRange;
  summary: Summary;
  stable?: boolean;
}

interface Request {
  id: string;
  recordId: string;
  range?: TimeRange;
  manual: boolean;
}

// Each view owns its request. An unconfirmed selection is an overlay on the
// last completed result, so cancellation never has to reconstruct that result.
export function useRangeAnalysis(
  core: CoreBridge,
  recordId: string | undefined,
  onError: (message: string) => void,
  initial?: Result,
) {
  const current = useRef<Request | null>(null);
  const [pending, setPending] = useState<Request | null>(null);
  const [completed, setCompleted] = useState<Result>();
  const report = useRef(onError);
  report.current = onError;

  const abort = useCallback(() => {
    const request = current.current;
    if (!request) return;
    current.current = null;
    void core.command('cancel_query', { query_id: request.id }).catch(() => {});
  }, [core]);
  const cancel = useCallback(() => {
    abort();
    setPending(null);
  }, [abort]);
  const reset = useCallback(() => {
    cancel();
    setCompleted(undefined);
  }, [cancel]);
  useEffect(() => abort, [abort, recordId]);

  const query = useCallback(async (range?: TimeRange, liveElapsed?: number, manual = true) => {
    if (!recordId || (!manual && current.current)) return;
    abort();
    const request = { id: crypto.randomUUID(), recordId, range, manual };
    current.current = request;
    if (manual) setPending(request);
    try {
      const result = await core.command<{ summary: Summary; actual_interval?: TimeRange }>(
        'query_range_summary',
        { record_id: recordId, ...(range ? { interval: range } : {}), query_id: request.id },
      );
      if (current.current !== request) return;
      const actual = range ? result.actual_interval ?? range : undefined;
      setCompleted({
        recordId, range: actual, summary: result.summary,
        stable: !!actual && liveElapsed !== undefined && actual.to_ms <= liveElapsed - 3000,
      });
    } catch (e) {
      if (current.current === request) report.current(errorText(e));
    } finally {
      if (current.current === request) {
        current.current = null;
        if (manual) setPending(null);
      }
    }
  }, [abort, core, recordId]);

  const result = completed && completed.recordId === recordId ? completed : initial;
  const waiting = pending && pending.recordId === recordId ? pending : null;
  const cancelRefresh = useCallback(() => {
    if (current.current && !current.current.manual) abort();
  }, [abort]);
  return {
    query, cancel, reset, cancelRefresh,
    pending: !!waiting,
    range: waiting ? waiting.range : result?.range,
    summary: result?.summary ?? null,
    summaryFor: result?.range,
    stable: !!result?.stable,
  };
}

export function useLiveAnalysis(
  core: CoreBridge,
  recordId: string | undefined,
  visible: boolean,
  elapsed: number,
  onError: (message: string) => void,
) {
  const analysis = useRangeAnalysis(core, recordId, onError);
  const { query, range, pending, stable, cancelRefresh } = analysis;
  const elapsedRef = useRef(elapsed);
  elapsedRef.current = elapsed;
  const settled = stable && range && range.to_ms <= elapsed - 3000;
  useEffect(() => {
    if (!visible || !recordId || settled || pending) return;
    const refresh = () => void query(range, elapsedRef.current, false);
    const first = setTimeout(refresh, 250);
    const timer = setInterval(refresh, 2000);
    return () => {
      clearTimeout(first);
      clearInterval(timer);
      cancelRefresh();
    };
  }, [visible, recordId, settled, pending, query, range?.from_ms, range?.to_ms, cancelRefresh]);
  return { ...analysis, select: (value?: TimeRange) => query(value, elapsed) };
}
