import { relativeMilliseconds } from './protocol';
import type { Metric, Summary } from './protocol';
import type { Point } from './chart-data';

const batteryStatusNames:Record<string,string>={Unknown:'未知',Charging:'充电中',Discharging:'放电中','Not charging':'未充电',Full:'已充满','1':'未知','2':'充电中','3':'放电中','4':'未充电','5':'已充满'};
export function displayMetricValue(id:string,value:Metric['value']|undefined){
  return id==='battery.status'&&value!=null?(batteryStatusNames[String(value)]??null):value;
}

export function projectMetrics(metrics: Record<string, Metric>) {
  const result: Record<string, Metric> = {};
  for (const [id, metric] of Object.entries(metrics)) {
    if (!['battery','cpu_frequency','system_network','thermal'].includes(id) || !metric.details) { result[id] = metric; continue; }
    for (const detail of metric.details) {
      const key = detail.id || `${id}.legacy.${detail.label}`;
      result[key] = {...metric, ...detail, value:displayMetricValue(key,detail.value)??null, details: undefined,
        health: metric.health === 'valid' ? detail.health ?? 'valid' : metric.health,
        numeric: detail.numeric ?? (typeof detail.value !== 'string' && key !== 'battery.status' && detail.unit !== ''),
      };
    }
  }
  return result;
}

export function observationPoints(metrics: Record<string, Metric>, origin: string, fallback: number): Point[] {
  const points = new Map<number, Record<string, number | null>>();
  for (const [id, metric] of Object.entries(projectMetrics(metrics))) {
    if (metric.numeric === false || typeof metric.value === 'string') continue;
    const time = metric.observation_host_lower_ns ? relativeMilliseconds(metric.observation_host_lower_ns, origin) : null;
    const seconds = time === null ? fallback : time / 1000;
    const values = points.get(seconds) ?? {};
    values[id] = metric.health === 'valid' && typeof metric.value === 'number' ? metric.value : null;
    points.set(seconds, values);
  }
  return [...points].map(([seconds, values]) => ({seconds, values})).sort((a,b) => a.seconds-b.seconds);
}

export function summaryIds(summary: Summary): string[] {
  return summary.selected_metrics.flatMap(id => [id, ...Object.keys(summary.metrics).filter(key => summary.metrics[key].parent_metric_id === id)]);
}
export function summarySeries(summary: Summary): string[] {
  const parents = new Set(Object.values(summary.metrics).map(m => m.parent_metric_id));
  return summaryIds(summary).filter(id => {
    const metric = summary.metrics[id];
    return !parents.has(id) && metric?.count > 0 && metric.numeric !== false && id !== 'battery.status';
  });
}
export function validReading(metric?: Metric): metric is Metric & { value: number } {
  return metric?.health === 'valid' && metric.numeric !== false && typeof metric.value === 'number' && Number.isFinite(metric.value);
}
export function componentLabels(metrics: Record<string, {label?: string;unit?: string}>, labels: Record<string,string>) {
  const result = {...labels};
  for (const [id, metric] of Object.entries(metrics)) {
    const name = labels[id] || metric.label;
    if (name) {
      const suffix = metric.unit ? ' (' + metric.unit + ')' : '';
      result[id] = suffix && !name.endsWith(suffix) ? name + suffix : name;
    }
  }
  return result;
}
