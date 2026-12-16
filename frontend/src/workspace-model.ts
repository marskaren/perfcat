import { metrics } from './constants';
import { networkDetail } from './network-display';
export type TimeRange = {from_ms:number;to_ms:number};
export type ChartFilter = { hidden: string[]; order: string[]; network?: string[] };
export function displayedMetrics(available: string[], filter?: ChartFilter) {
  // Store explicit network selections so newly discovered interfaces stay folded.
  const { hidden = [], order = [], network = [] } = filter ?? {};
  return [...order.filter(id => available.includes(id)), ...available.filter(id => !order.includes(id))]
    .filter(id => networkDetail(id) ? network.includes(id) : !hidden.includes(id));
}
export interface CollectionEvent {id:string;from_ms:number;to_ms:number|null;status:'interrupted'|'recovered';reason:string;recovery_reason:string;metric_ids:string[]}
export interface Timeline {labels?:import('./protocol').Marker[];origin_host_ns?:string;duration_ms?:number;series:Record<string,[number,number|null][]>;events:import('./protocol').Marker[];collection_events?:CollectionEvent[];collection_events_truncated?:boolean;gaps:unknown[];actual_range:TimeRange;resolution_ms:number;query_id:string;source_revisions:Record<string,unknown>;presentation_delay_ms?:number;projection_algorithm?:string}
export const metricUnits: Record<string, string> = {
  ...Object.fromEntries(Object.entries(metrics).map(([id, [,unit]]) => [id, unit])),
  tool_jank: '次 / 完整 1 秒',
  tool_big_jank: '次 / 完整 1 秒',
};
export const statisticLabels:Record<string,string>={observed_total:'有效区间累计',mean_power_mw:'有效区间平均功率 mW',mean_current_ma:'有效区间平均电流 mA',mean:'均值',max:'峰值',one_percent_low_fps:'1% Low FPS',fps_stddev:'FPS 标准差',fps_variance:'FPS 方差',fps_median:'FPS 中位数',fps_med_range:'MedRange FPS %',fps_interquartile_range:'FPS 四分位距',fps_below_threshold_ratio:'低于 FPS 门限的时间 %',fps_drop_count:'FPS Drop 次数',fps_drop_per_hour:'FPS Drop / 小时',stddev_ms:'帧间隔标准差 ms',variance_ms2:'帧间隔方差 ms²',p95_ms:'P95 ms',p99_ms:'P99 ms',event_count:'Jank 事件',stutter_time_ratio:'卡顿时间占比 %（有效区间）',stutter_coverage:'可判定时长覆盖 %',small_jank_count:'SmallJank 次数',delta_event_count:'Delta >100ms 次数'};
export function preference<T>(key:string,fallback:T):T {try{return JSON.parse(localStorage.getItem(`perfcat.${key}`)??'null')??fallback;}catch{return fallback;}}
export function savePreference(key:string,value:unknown){try{localStorage.setItem(`perfcat.${key}`,JSON.stringify(value));}catch{/* View preferences never prevent collection. */}}
export function rangeText(range:TimeRange|undefined){return range?`${(range.from_ms/1000).toFixed(2)}–${(range.to_ms/1000).toFixed(2)} 秒`:'全程';}

export function formatAxisName(
  ids: string[],
  labels: Record<string, string>,
  units: Record<string, string> = metricUnits,
): string {
  if (!ids.length) return '';
  if (ids.length === 1) {
    const id = ids[0];
    const label = (metrics[id]?.[0] ?? labels[id] ?? id).trim();
    const unit = (units[id] ?? '').trim();
    if (!unit) return label;
    if (label.toUpperCase().includes(unit.toUpperCase())) return label;
    const paren = label.match(/^(.*?)（([^）]+)）$/);
    if (paren) {
      const base = paren[1].trim();
      const inner = paren[2].trim();
      const unitParts = unit.split('·').map(p => p.trim()).filter(Boolean);
      const mergedParts: string[] = [];
      for (const part of unitParts) {
        if (inner.includes(part) || part.includes(inner)) continue;
        // Avoid duplicating near-identical phrasing like 整机占比 vs 整机时间占比
        if (inner.includes('占比') && part.includes('占比')) continue;
        mergedParts.push(part);
      }
      mergedParts.push(inner);
      return `${base}（${mergedParts.join(' · ')}）`;
    }
    return `${label}（${unit}）`;
  }
  if (ids.every(id => id === 'tool_jank' || id === 'tool_big_jank')) {
    const names = ids.map(id => (metrics[id]?.[0] ?? labels[id] ?? id).replace(/（[^）]*）/g, '').trim());
    const unit = (units[ids[0]] ?? '').trim();
    return unit ? `${names.join(' / ')}（${unit}）` : names.join(' / ');
  }
  if (ids.every(id => id === 'app_cpu_normalized' || id === 'system_cpu')) {
    const names = ids.map(id => (metrics[id]?.[0] ?? labels[id] ?? id).trim());
    return `${names.join(' / ')}（%）`;
  }
  const names = ids.map(id => (metrics[id]?.[0] ?? labels[id] ?? id).trim());
  const unit = (units[ids[0]] ?? '').trim();
  const joined = names.join(' / ');
  if (!unit || joined.toUpperCase().includes(unit.toUpperCase())) return joined;
  return `${joined}（${unit}）`;
}
