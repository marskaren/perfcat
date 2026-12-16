import { names } from './constants';
export interface UnavailableMetric {id:string;name:string;reason:string;unit?:string}
export function CaptureAvailability({items}:{items?:UnavailableMetric[]}){
 if(!items?.length)return null;
 return <aside className="notice warning" role="status"><b>本次有 {items.length} 项未采集</b><ul>{items.map(item=><li key={item.id}>{names[item.id] || item.name}：{item.reason}</li>)}</ul><p>缺失项不参与达标判定，数值显示为“—”。</p></aside>;
}
