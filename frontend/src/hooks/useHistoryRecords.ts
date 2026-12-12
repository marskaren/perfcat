import { useCallback, useEffect, useRef, useState } from 'react';
import { errorText } from '../bridge';
import type { CoreBridge } from '../bridge';
import type { RecordInfo } from '../protocol';
import type { PageId } from '../constants';

type Page = { records: RecordInfo[]; total: number };
const inFlight = new WeakMap<CoreBridge, Map<string, Promise<Page>>>();
export function fetchPage(core: CoreBridge, payload: Record<string, unknown>) {
  const key = JSON.stringify([core.getState().snapshot?.core_instance_id,payload]);
  let requests = inFlight.get(core);
  if (!requests) {
    requests = new Map();
    inFlight.set(core, requests);
  }
  const existing = requests.get(key);
  if (existing) return existing;
  const pending = core.command<Page>('list_history', payload).finally(() => requests.delete(key));
  requests.set(key, pending);
  return pending;
}
export function useHistoryRecords({
  core,
  page,
  connected,
  setScopeError,
}: {
  core: CoreBridge;
  page: PageId;
  connected: boolean;
  setScopeError: (scope: PageId, message: string | null) => void;
}) {
  const [records, setRecords] = useState<RecordInfo[]>([]);
  const [historyFilter, setHistoryFilter] = useState('');
  const [debouncedFilter, setDebouncedFilter] = useState('');
  const [historyIntegrity, setHistoryIntegrity] = useState('');
  const [historyFrom, setHistoryFrom] = useState('');
  const [historyTo, setHistoryTo] = useState('');
  const [historyTag, setHistoryTag] = useState('');
  const [debouncedTag, setDebouncedTag] = useState('');
  const [composing, setComposing] = useState(false);
  const [historyTotal, setHistoryTotal] = useState(0);
  const [historyLoading, setHistoryLoading] = useState(false);
  const [historyLoadedOnce, setHistoryLoadedOnce] = useState(false);
  const [historyError, setHistoryError] = useState<string | null>(null);
  const [refreshTick, setRefreshTick] = useState(0);

  const requestGen = useRef(0);

  useEffect(() => {
    if (composing) return;
    if (historyFilter === debouncedFilter) return;
    const timer = setTimeout(() => setDebouncedFilter(historyFilter), 250);
    return () => clearTimeout(timer);
  }, [historyFilter, debouncedFilter, composing]);

  useEffect(() => {
    if (composing) return;
    if (historyTag === debouncedTag) return;
    const timer = setTimeout(() => setDebouncedTag(historyTag), 250);
    return () => clearTimeout(timer);
  }, [historyTag, debouncedTag, composing]);

  const buildPayload = useCallback(
    (offset: number, query: string, tag: string) => ({
      offset,
      limit: 100,
      query,
      ...(historyIntegrity || historyFrom || historyTo || tag
        ? {
            filters: {
              integrity: historyIntegrity,
              date_from: historyFrom,
              date_to: historyTo,
              tag,
            },
          }
        : {}),
    }),
    [historyIntegrity, historyFrom, historyTo],
  );

  const fetchHistory = useCallback(
    async (append = false, currentLength = 0) => {
      if (!connected) return;
      const gen = ++requestGen.current;
      setHistoryLoading(true);
      setHistoryError(null);
      setScopeError('history', null);
      try {
        const result = await fetchPage(core,
          buildPayload(append ? currentLength : 0, debouncedFilter, debouncedTag),
        );
        if (gen !== requestGen.current) return;
        setHistoryTotal(result.total);
        setRecords(old => {
          if (!append) return result.records;
          const seen = new Set(old.map(r => r.id));
          return [...old, ...result.records.filter(r => !seen.has(r.id))];
        });
        setHistoryLoadedOnce(true);
      } catch (e) {
        if (gen === requestGen.current) {
          setHistoryError(errorText(e));
        }
      } finally {
        if (gen === requestGen.current) setHistoryLoading(false);
      }
    },
    [core, connected, buildPayload, debouncedFilter, debouncedTag, setScopeError],
  );

  useEffect(() => {
    if (page !== 'history' || !connected) return;
    void fetchHistory(false, 0);
    return () => { ++requestGen.current; };
  }, [page, connected, fetchHistory, refreshTick]);

  const refreshHistory = useCallback(async () => {
    await fetchHistory(false, 0);
  }, [fetchHistory]);

  const loadMoreHistory = useCallback(async () => {
    if (historyLoading || records.length >= historyTotal) return;
    await fetchHistory(true, records.length);
  }, [fetchHistory, historyLoading, records.length, historyTotal]);

  const hasActiveFilters = !!(
    historyFilter.trim() ||
    historyTag.trim() ||
    historyIntegrity ||
    historyFrom ||
    historyTo
  );

  const clearFilters = useCallback(() => {
    setHistoryFilter('');
    setDebouncedFilter('');
    setHistoryTag('');
    setDebouncedTag('');
    setHistoryIntegrity('');
    setHistoryFrom('');
    setHistoryTo('');
    setRefreshTick(n => n + 1);
  }, []);

  return {
    records,
    historyFilter,
    setHistoryFilter,
    historyIntegrity,
    setHistoryIntegrity,
    historyFrom,
    setHistoryFrom,
    historyTo,
    setHistoryTo,
    historyTag,
    setHistoryTag,
    composing,
    setComposing,
    historyTotal,
    historyLoading,
    historyLoadedOnce,
    historyError,
    filterChanging: composing || historyFilter !== debouncedFilter || historyTag !== debouncedTag,
    hasActiveFilters,
    clearFilters,
    refreshHistory,
    loadMoreHistory,
  };
}
