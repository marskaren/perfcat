import { useCallback, useRef, useState } from 'react';
import type { RecordDetail } from '../protocol';
import type { CoreBridge } from '../bridge';
import type { TimeRange } from '../workspace-model';
import { useRangeAnalysis } from './useRangeAnalysis';

interface LoadedRecord {
  detail: RecordDetail;
  recordPage: number;
  pageOffsets: number[];
  loadedRange?: TimeRange;
}

export function useRecordView(core: CoreBridge, onError: (message: string) => void) {
  const generation = useRef(0);
  const [record, setRecord] = useState<LoadedRecord | null>(null);
  const recordId = record?.detail.record.id;
  const analysis = useRangeAnalysis(core, recordId, onError, record ? {
    recordId: record.detail.record.id, range: record.loadedRange, summary: record.detail.summary,
  } : undefined);
  const { reset, cancel } = analysis;
  const clear = useCallback(() => {
    ++generation.current;
    reset();
    setRecord(null);
  }, [reset]);

  const open = useCallback(async (id: string, offset = 0, range?: TimeRange) => {
    const request = ++generation.current;
    cancel();
    let detail: RecordDetail;
    try {
      detail = await core.command<RecordDetail>('read_record', {
        record_id: id, offset, limit: 200, ...(range ? { interval: range } : {}),
      });
    } catch (e) {
      if (request !== generation.current) return;
      throw e;
    }
    if (request !== generation.current) return;
    reset();
    setRecord(old => {
      const offsets = old?.detail.record.id === id ? old.pageOffsets : [0];
      const pageOffsets = offset === 0 ? [0] : offsets.includes(offset)
        ? offsets.slice(0, offsets.indexOf(offset) + 1)
        : [...offsets, offset];
      return { detail, recordPage: offset, pageOffsets, loadedRange: range };
    });
  }, [core, cancel, reset]);

  return {
    view: record && { ...record, appliedRange: analysis.range },
    analysis, open, clear,
  };
}
