import {useEffect,useMemo,useState} from 'react';
import {sceneLabels} from './labels';
import {rangeText} from './workspace-model';
import {recordDurationMs} from './hooks/useCompareSlots';
import type {CoreBridge} from './bridge';
import type {RecordDetail} from './protocol';
export type ExportSelection={enabled:boolean;selectedOnly:boolean;a?:Record<string,unknown>;b?:Record<string,unknown>};
const reference=(d:RecordDetail)=>({id:d.record.id,sealed_data_revision:d.record.sealed_data_revision,analysis_revision:d.record.analysis_revision,metadata_revision:d.record.metadata_revision});
// The same time origin and marker ordering as replay. Older records may lack a time base.
function exportLabels(detail: RecordDetail | undefined) {
  if (!detail) return [];
  const markers = detail.markers.filter(m => (m.kind ?? 'scene') === 'scene' && (m.id || m.marker_id));
  const origin = detail.record.actual_start_host_ns;
  const timed = markers.every(m => m.interval || (origin && /^\d+$/.test(m.host_time_ns ?? m.host_timestamp_ns ?? '')));
  if (!timed || (origin && !/^\d+$/.test(origin)))
    return markers.map(m => ({id:(m.id || m.marker_id)!, name:m.name, interval:undefined}));
  return sceneLabels(markers, origin || '0', recordDurationMs(detail.record) || detail.summary.duration_ms, false);
}

export function exportScope(enabled:boolean, selectedOnly:boolean, ranged:boolean, shots:boolean, logs:string) {
  const analysis = enabled ? selectedOnly ? '分析仅选段' : '分析含全记录' : ranged ? '分析按所选区间' : '分析全程';
  return [analysis, shots ? '截图随范围' : '不带截图',
    logs === 'full' ? '完整日志' : logs === 'selection' ? '选区日志' : '不带日志'].join(' · ');
}

export function ReportSelection({core,detail,comparison,recordA,value,onChange}:{core:CoreBridge;detail:RecordDetail;comparison:boolean;recordA:string;value:ExportSelection;onChange:(value:ExportSelection)=>void}){
 const [a,setA]=useState<RecordDetail>(),[error,setError]=useState('');
 useEffect(()=>{let alive=true;setA(undefined);setError('');if(comparison&&recordA){if(recordA===detail.record.id)setA(detail);else void core.command<RecordDetail>('read_record',{record_id:recordA,offset:0,limit:0}).then(record=>{if(alive)setA(record);}).catch(e=>{if(alive)setError(String(e));});}return()=>{alive=false;};},[core,comparison,recordA,detail]);
 const all=(d:RecordDetail)=>({selection_version:1,record_ref:reference(d),mode:'all',label_ids:[],include_unlabeled:false});
 useEffect(()=>{if(value.enabled&&a&&((value.a?.record_ref as {id?:string}|undefined)?.id!==a.record.id))onChange({...value,a:all(a)});},[a,value,onChange]);
 const change=(side:'a'|'b',d:RecordDetail,ids:string[],unlabeled:boolean)=>onChange({...value,[side]:{selection_version:1,record_ref:reference(d),mode:'labels',label_ids:ids,include_unlabeled:unlabeled}});
 const labelsA = useMemo(() => exportLabels(a), [a]);
 const labelsB = useMemo(() => exportLabels(detail), [detail]);
 const side=(d:RecordDetail,key:'a'|'b')=>{
   const current=value[key]??all(d),ids=(current.label_ids??[]) as string[],unlabeled=!!current.include_unlabeled;
   const labels=key==='a'?labelsA:labelsB;
   return <fieldset key={key}>
     <legend>{comparison?key.toUpperCase()+' · ':''}{d.record.name} · 打开时的选择</legend>
     <div className="actions">
       <button type="button" aria-pressed={current.mode==='all'} onClick={()=>onChange({...value,[key]:all(d)})}>全程</button>
       <button type="button" onClick={()=>change(key,d,[],false)}>清空</button>
       {current.mode!=='all'&&<small>{ids.length} 个 Label{unlabeled?' + 未标记':''}</small>}
     </div>
     <div className="export-label-list">
       {labels.map(({id,name,interval},i)=>
         <label className="inline-choice" key={id} title={id}>
           <input type="checkbox" aria-description={id} checked={ids.includes(id)}
             onChange={e=>change(key,d,e.target.checked?[...ids,id]:ids.filter(v=>v!==id),unlabeled)}/>
           <span>{name} · 第 {i+1} 段</span>
           <small>{interval?rangeText(interval):'时间未知'}</small>
         </label>)}
     </div>
     <label className="inline-choice"><input type="checkbox" checked={unlabeled}
       onChange={e=>change(key,d,ids,e.target.checked)}/>包含未标记时间</label>
   </fieldset>;
 };
 return <section>
   <label className="inline-choice"><input type="checkbox" checked={value.enabled}
     onChange={e=>onChange({...value,enabled:e.target.checked,b:all(detail),a:a?all(a):undefined})}/>选择报告打开时的 Label</label>
   {value.enabled&&<>
     <label>报告包含的数据
       <select value={value.selectedOnly?'selected':'all'} onChange={e=>onChange({...value,selectedOnly:e.target.value==='selected'})}>
         <option value="all">全记录，含未选段</option>
         <option value="selected">分析数据仅含所选区间</option>
       </select>
     </label>
     {comparison&&(a?side(a,'a'):<p role="status">{error||'正在读取 A 侧 Label…'}</p>)}
     {side(detail,'b')}
   </>}
 </section>;
}
