import { useCallback, useRef, useState } from 'react';
import { errorText } from '../bridge';
import type { CoreBridge } from '../bridge';
import { relativeMilliseconds } from '../protocol';
import type { Comparison, RecordDetail, RecordInfo } from '../protocol';
import { preference, type TimeRange } from '../workspace-model';
import type { PageId } from '../constants';

export interface ComparisonResult {
 metrics: Comparison[];
 single_sided_metrics?: {metric_id:string; side:string; reason:string}[];
 notice?:string;
}
function revision(slot?: CompareSlotState) {
 if(!slot?.detail) return;
 const {id,sealed_data_revision,analysis_revision,metadata_revision}=slot.detail.record;
 return {id,sealed_data_revision,analysis_revision,metadata_revision};
}
export type SlotRangeSource = 'whole' | 'label' | 'custom' | 'chart';

export interface CompareSlotState {
  recordId: string;
  info?: RecordInfo;
  detail?: RecordDetail;
  loading?: boolean;
  range?: TimeRange;
  rangeSource: SlotRangeSource;
  labelId?: string;
  customFrom: string;
  customTo: string;
  rangeError?: string;
}

export function recordDurationMs(record?: RecordInfo): number {
  if (!record) return 0;
  return Math.max(0, relativeMilliseconds(record.end_host_ns, record.actual_start_host_ns ?? '0') ?? 0);
}

function rangeError(range: TimeRange, durationMs: number) {
  const { from_ms: from, to_ms: to } = range;
  if (!Number.isFinite(from) || !Number.isFinite(to)) return '请输入有效数字';
  if (from < 0 || to < 0) return '起止时间不能为负数';
  if (to <= from) return '终点时间必须大于起点时间';
  if (to > durationMs) return `终点时间不能超过记录时长（${(durationMs / 1000).toFixed(3)} 秒）`;
}

export function validateCustomRange(
  fromText: string,
  toText: string,
  durationMs: number,
): { range?: TimeRange; error?: string } {
  const fromTrim = fromText.trim();
  const toTrim = toText.trim();
  if (!fromTrim) return { error: '请输入区间起点秒数' };
  const fromSec = Number(fromTrim);
  const toSec = Number(toTrim);
  if (!toTrim) return { error: '请输入区间终点秒数' };
  if (fromSec < 0 || toSec < 0) return { error: '起止时间不能为负数' };
  if (toSec > 28800) return { error: '终点时间不能超过 8 小时' };
  const range = { from_ms: Math.round(fromSec * 1000), to_ms: Math.round(toSec * 1000) };
  const error = rangeError(range, durationMs);
  return error ? { error } : { range };
}

export function useCompareSlots({
  core,
  setScopeError,
}: {
  core: CoreBridge;
  setScopeError: (scope: PageId, message: string | null) => void;
}) {
  const [slots, setSlots] = useState<{ a?: CompareSlotState; b?: CompareSlotState }>({});
  const [compareStatistic, setCompareStatistic] = useState('auto');
  const [comparisonExport, setComparisonExport] = useState(false);
  const [regression, setRegression] = useState(() => preference('fps-regression', 5));
  const [completed, setComparison] = useState<{key:string;result: ComparisonResult}|null>(null);
  const [autoOpenSlot, setAutoOpenSlot] = useState<'a' | 'b' | null>(null);
  const [slotNotice, setSlotNotice] = useState<string | null>(null);
  const slotGen = useRef({ a: 0, b: 0 });

  const selectSlot = useCallback(
    async (side: 'a' | 'b', record: RecordInfo, initialRange?: TimeRange) => {
      const gen = ++slotGen.current[side];
      setComparison(null);
      setSlotNotice(null);
      setSlots(old => ({
        ...old,
        [side]: {
          recordId: record.id,
          info: record,
          loading: true,
          range: initialRange,
          rangeSource: initialRange ? 'chart' : 'whole',
          labelId: undefined,
          customFrom: initialRange ? String((initialRange.from_ms / 1000).toFixed(2)) : '0',
          customTo: initialRange ? String((initialRange.to_ms / 1000).toFixed(2)) : '',
          rangeError: undefined,
        },
      }));
      try {
        const result = await core.command<RecordDetail>('read_record', {
          record_id: record.id,
          offset: 0,
          limit: 200,
        });
        if (gen !== slotGen.current[side]) return;
        setSlots(old => {
          const cur = old[side];
          if (!cur || cur.recordId !== record.id) return old;
          return {
            ...old,
            [side]: {
              ...cur,
              info: result.record,
              detail: result,
              loading: false,
              rangeError: cur.range && rangeError(cur.range, recordDurationMs(result.record)),
            },
          };
        });
      } catch (e) {
        if (gen !== slotGen.current[side]) return;
        setScopeError('compare', errorText(e));
        setSlots(old => {
          const cur = old[side];
          if (!cur || cur.recordId !== record.id) return old;
          return { ...old, [side]: { ...cur, loading: false } };
        });
      }
    },
    [core, setScopeError],
  );

  const setSlotFromDetail = useCallback(
    (side: 'a' | 'b', detail: RecordDetail, initialRange?: TimeRange) => {
      ++slotGen.current[side];
      setComparison(null);
      setSlotNotice(null);
      setSlots(old => ({
        ...old,
        [side]: {
          recordId: detail.record.id,
          info: detail.record,
          detail,
          loading: false,
          range: initialRange,
          rangeSource: initialRange ? 'chart' : 'whole',
          labelId: undefined,
          customFrom: initialRange ? String((initialRange.from_ms / 1000).toFixed(2)) : '0',
          customTo: initialRange ? String((initialRange.to_ms / 1000).toFixed(2)) : '',
          rangeError: initialRange && rangeError(initialRange, recordDurationMs(detail.record)),
        },
      }));
    },
    [],
  );

  const clearSlot = useCallback((side: 'a' | 'b') => {
    ++slotGen.current[side];
    setComparison(null);
    setSlots(old => ({ ...old, [side]: undefined }));
  }, []);

  const swapSlots = useCallback(() => {
    if (slots.a?.loading || slots.b?.loading) return;
    setComparison(null);
    setSlots(old => ({ a: old.b, b: old.a }));
  }, [slots.a?.loading, slots.b?.loading]);

  const setSlotRangeMode = useCallback((side: 'a' | 'b', source: SlotRangeSource) => {
    setComparison(null);
    setSlots(old => {
      const cur = old[side];
      if (!cur) return old;
      if (source === 'whole') {
        return {
          ...old,
          [side]: { ...cur, rangeSource: 'whole', range: undefined, labelId: undefined, rangeError: undefined },
        };
      }
      if (source === 'label') {
        const firstMarker = (cur.detail?.markers ?? []).find(
          m => (m.kind ?? 'scene') === 'scene' && m.interval && m.interval.to_ms > m.interval.from_ms,
        );
        return {
          ...old,
          [side]: {
            ...cur,
            rangeSource: 'label',
            labelId: firstMarker?.id ?? firstMarker?.marker_id ?? '',
            range: firstMarker?.interval,
            rangeError: firstMarker?.interval
              ? rangeError(firstMarker.interval, recordDurationMs(cur.detail?.record))
              : '该记录没有可分析的 Label',
          },
        };
      }
      const duration = recordDurationMs(cur.detail?.record ?? cur.info);
      const checked = validateCustomRange(cur.customFrom, cur.customTo, duration);
      return {
        ...old,
        [side]: {
          ...cur,
          rangeSource: 'custom',
          range: checked.range,
          rangeError: checked.error,
        },
      };
    });
  }, []);

  const setSlotLabel = useCallback((side: 'a' | 'b', labelId: string) => {
    setComparison(null);
    setSlots(old => {
      const cur = old[side];
      if (!cur) return old;
      const marker = (cur.detail?.markers ?? []).find(m => (m.id ?? m.marker_id) === labelId);
      return {
        ...old,
        [side]: {
          ...cur,
          rangeSource: 'label',
          labelId,
          range: marker?.interval,
          rangeError:
            marker?.interval
              ? rangeError(marker.interval, recordDurationMs(cur.detail?.record))
              : '此标记尚无可分析区间',
        },
      };
    });
  }, []);

  const setSlotCustomBounds = useCallback((side: 'a' | 'b', customFrom: string, customTo: string) => {
    setComparison(null);
    setSlots(old => {
      const cur = old[side];
      if (!cur) return old;
      const duration = recordDurationMs(cur.detail?.record ?? cur.info);
      const checked = validateCustomRange(customFrom, customTo, duration);
      return {
        ...old,
        [side]: {
          ...cur,
          rangeSource: 'custom',
          customFrom,
          customTo,
          range: checked.range,
          rangeError: checked.error,
        },
      };
    });
  }, []);

  const setSlotChartRange = useCallback((side: 'a' | 'b', range?: TimeRange) => {
    const slot = slots[side];
    if (!slot?.detail) return;
    const problem = range && rangeError(range, recordDurationMs(slot.detail.record));
    if (problem) {
      setSlotNotice(problem);
      return;
    }
    setSlotNotice(null);
    setComparison(null);
    setSlots(old => {
      const cur = old[side];
      if (!cur) return old;
      if (!range) {
        return {
          ...old,
          [side]: { ...cur, rangeSource: 'whole', range: undefined, rangeError: undefined },
        };
      }
      return {
        ...old,
        [side]: {
          ...cur,
          rangeSource: 'chart',
          range,
          customFrom: String((range.from_ms / 1000).toFixed(2)),
          customTo: String((range.to_ms / 1000).toFixed(2)),
          rangeError: undefined,
        },
      };
    });
  }, [slots]);

  const handleDeletedRecord = useCallback((deletedId: string) => {
    setSlots(old => {
      const hitA = old.a?.recordId === deletedId;
      const hitB = old.b?.recordId === deletedId;
      if (!hitA && !hitB) return old;
      setComparison(null);
      setSlotNotice('该记录已删除');
      return {
        a: hitA ? undefined : old.a,
        b: hitB ? undefined : old.b,
      };
    });
  }, []);

  const payload = {
      expected_a: revision(slots.a),
      expected_b: revision(slots.b),
      record_a: slots.a?.recordId ?? '',
      record_b: slots.b?.recordId ?? '',
      ...(slots.a?.range ? { interval_a: slots.a.range } : {}),
      ...(slots.b?.range ? { interval_b: slots.b.range } : {}),
      options: {
        ...(compareStatistic === 'auto' ? {} : { statistic: compareStatistic }),
        thresholds: {
          fps: {
            kind: 'relative',
            direction: [
              'fps_stddev',
              'fps_variance',
              'fps_interquartile_range',
              'fps_below_threshold_ratio',
              'fps_drop_per_hour',
            ].includes(compareStatistic)
              ? 'lower_is_better'
              : 'higher_is_better',
            max_regression: regression,
          },
        },
      },
  };
  const ready=!!slots.a?.detail && !!slots.b?.detail && !slots.a.loading && !slots.b.loading &&
    !slots.a.rangeError && !slots.b.rangeError && Number.isFinite(regression) && regression>=0 && core.getState().connected;
  const key=JSON.stringify([core.getState().snapshot?.core_instance_id,payload]);
  const active=useRef('');
  active.current=ready?key:'';
  const result=completed?.key===active.current?completed.result:undefined;
  const run=async()=>{
    if(!ready)return false;
    try{
      const response=await core.command<ComparisonResult>('compare_records',payload);
      if(active.current!==key)return false;
      setComparison({key,result:response});
      return true;
    }catch(e){if(active.current===key)throw e;return false;}
  };

  return {
    slots,
    generation: () => slotGen.current.a + slotGen.current.b,
    selectSlot,
    setSlotFromDetail,
    clearSlot,
    swapSlots,
    setSlotRangeMode,
    setSlotLabel,
    setSlotCustomBounds,
    setSlotChartRange,
    handleDeletedRecord,
    compareStatistic,
    setCompareStatistic,
    comparisonExport,
    setComparisonExport,
    comparison:result?.metrics??null, result,
    setComparison,
    autoOpenSlot,
    setAutoOpenSlot,
    slotNotice,
    setSlotNotice,
    payload, key, run, ready, regression,setRegression,
  };
}
