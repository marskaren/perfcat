import type {Marker} from './protocol';
import type {TimeRange} from './workspace-model';

export const labelColors=['#5B8DEF','#36A58D','#AA78CE','#DBA341','#D47C91','#48A2B8','#9A9F49','#A4856F'];
export type SceneLabel=Marker & {id:string;color:string;interval:TimeRange;active:boolean};
export function safeLabelColor(color?:string,ordinal=1){return color&&/^#[\da-f]{6}$/i.test(color)?color:labelColors[(Math.max(1,ordinal)-1)%labelColors.length];}
export function sceneLabels(markers:Marker[],origin:string,durationMs:number,live:boolean,current?:Marker):SceneLabel[]{
 const items=markers.filter(m=>(m.kind??'scene')==='scene'&&(m.id??m.marker_id));
 if(current?.id){const index=items.findIndex(m=>m.id===current.id);if(index<0)items.push(current);else items[index]={...items[index],...current};}
 const start=(m:Marker)=>m.interval?.from_ms??Number((BigInt(m.host_time_ns??m.host_timestamp_ns??origin)-BigInt(origin))/1000000n);
 return items.sort((a,b)=>start(a)-start(b)).map((m,i)=>({...m,id:(m.id??m.marker_id)!,color:safeLabelColor(m.color,m.ordinal??i+1),active:live&&i===items.length-1,interval:{from_ms:Math.max(0,start(m)),to_ms:Math.max(0,i+1<items.length?start(items[i+1]):live?durationMs:m.interval?.to_ms??durationMs)}}));
}
export function shiftedLabels(labels:SceneLabel[],range:TimeRange,offset=0):SceneLabel[]{
 return labels.filter(m=>m.interval.to_ms>=range.from_ms&&m.interval.from_ms<=range.to_ms).map(m=>({...m,interval:{from_ms:Math.max(range.from_ms,m.interval.from_ms)-offset,to_ms:Math.min(range.to_ms,m.interval.to_ms)-offset}}));
}
