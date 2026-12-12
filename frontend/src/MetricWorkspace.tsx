import {validateCustomRange} from './hooks/useCompareSlots';
export const outsideComparisonRange = '该时段没有 B 侧数据，请在 B 的有效区间内拖选。';
import type {ReactNode} from 'react';
import type {Marker} from './protocol';
import {lazy,Suspense,useCallback,useEffect,useMemo,useRef,useState} from 'react';
import type {CoreBridge} from './bridge';
import {errorText} from './bridge';
import {FloatingPanel} from './FloatingPanel';
import {sceneLabels,shiftedLabels} from './labels';
import type {SceneLabel} from './labels';
const Chart=lazy(()=>import('./Chart').then(module=>({default:module.Chart})));
import type {Point} from './Chart';
import type {TimeRange,Timeline} from './workspace-model';
import {rangeText,displayedMetrics,preference} from './workspace-model';

export function MetricWorkspace({viewport,core,recordId,durationMs,origin='0',fpsThreshold,metrics,labels,live,points=[],selection,onSelection,onError,compare,status,onEditLabel,metadataRevision,currentLabel,savedLabels=[],onVisibleMetricsChange}:{viewport?:{current:{view?:TimeRange;follow:boolean;record?:string}};currentLabel?:Marker;savedLabels?:Marker[];onEditLabel?:(label:SceneLabel)=>void;onVisibleMetricsChange?:(ids:string[])=>void;metadataRevision?:string;status?:ReactNode|((timeline:Timeline|null)=>ReactNode);core:CoreBridge;recordId?:string;durationMs:number;origin?:string;fpsThreshold?:number;metrics:string[];labels:Record<string,string>;live:boolean;points?:Point[];selection?:TimeRange;onSelection:(range?:TimeRange)=>void;onError:(e:string)=>void;compare?:{recordId:string;range?:TimeRange}}){
 const [view,setView]=useState<TimeRange|undefined>(viewport?.current.record===recordId?viewport?.current.view:undefined);const [follow,setFollow]=useState(viewport?.current.record===recordId?(viewport?.current.follow??true):true);const [timeline,setTimeline]=useState<Timeline|null>(null);const [baseline,setBaseline]=useState<Timeline|null>(null);const [from,setFrom]=useState('0'),[to,setTo]=useState('');const [overview,setOverview]=useState<Timeline|null>(null);const generation=useRef(0);const latestError=useRef(onError);latestError.current=onError;
 const [visible,setVisible]=useState(()=>displayedMetrics(metrics,preference<string[]|null>('chart-order',null)));const onDisplay=useCallback((ids:string[])=>setVisible(old=>old.join('|')===ids.join('|')?old:ids),[]);
 useEffect(()=>onVisibleMetricsChange?.(visible),[visible,onVisibleMetricsChange]);
 const queried=Array.from(new Set([...visible,...metrics.filter(id=>id==='tool_jank'||id==='tool_big_jank')]));const key=queried.join('|');const tick=live?Math.floor(durationMs/1000):0;
 useEffect(()=>{if(viewport)viewport.current={view,follow,record:recordId};},[viewport,view,follow,recordId]);
 const lastRecord=useRef(recordId);
 useEffect(()=>{
   if(lastRecord.current===recordId)return;
   lastRecord.current=recordId;
   setView(undefined);setTimeline(null);setBaseline(null);setOverview(null);setFollow(true);setFrom('0');setTo('');
 },[recordId]);
 useEffect(()=>{
  if(!recordId||durationMs<=0)return;const current=++generation.current;let alive=true;const queryId=crypto.randomUUID();
  const range=view??{from_ms:live&&follow?Math.max(0,durationMs-600000):0,to_ms:durationMs};
  const timer=setTimeout(()=>void core.command<Timeline>('query_timeline',{record_id:recordId,...range,metric_ids:queried,max_points:1000,pixel_width:1200,query_id:queryId}).then(result=>{if(!result?.series)throw new Error('时间轴查询返回格式无效，请更新采集服务。');if(alive&&current===generation.current){setTimeline(result);if(range.from_ms===0&&range.to_ms===durationMs)setOverview(result);}}).catch(e=>{if(alive&&current===generation.current)latestError.current(errorText(e));}),180);
  return()=>{alive=false;clearTimeout(timer);void core.command('cancel_query',{query_id:queryId}).catch(()=>{});};
 },[core,recordId,key,view,follow,tick,live,metadataRevision]);
 useEffect(()=>{
  setBaseline(null);if(!compare?.recordId||!recordId||!durationMs)return;let alive=true;const queryId=crypto.randomUUID();
  void core.command<Timeline>('query_timeline',{record_id:compare.recordId,...(compare.range?{from_ms:compare.range.from_ms,to_ms:compare.range.to_ms}:{}),metric_ids:visible,max_points:1000,query_id:queryId}).then(result=>{if(alive)setBaseline(result);}).catch(e=>{if(alive)latestError.current(errorText(e));});return()=>{alive=false;void core.command('cancel_query',{query_id:queryId}).catch(()=>{});};
 },[core,recordId,compare?.recordId,compare?.range?.from_ms,compare?.range?.to_ms,key]);
 const overviewTick=live?Math.floor(durationMs/30000):0;
 useEffect(()=>{if(!recordId||durationMs<=600000||!visible.length)return;let alive=true;const queryId=crypto.randomUUID();const timer=setTimeout(()=>void core.command<Timeline>('query_timeline',{record_id:recordId,from_ms:0,to_ms:durationMs,metric_ids:visible.slice(0,1),max_points:200,query_id:queryId}).then(r=>{if(alive)setOverview(r);}).catch(()=>{}),500);return()=>{alive=false;clearTimeout(timer);void core.command('cancel_query',{query_id:queryId}).catch(()=>{});};},[core,recordId,overviewTick,live]);
 const overviewPath=useMemo(()=>{const values=Object.values(overview?.series??{})[0]??[];const valid=values.flatMap(([,v])=>v===null?[]:[v]);if(!valid.length)return '';const min=Math.min(0,...valid),max=Math.max(0,...valid);let gap=true;return values.map(([seconds,value])=>{if(value===null){gap=true;return '';}const prefix=gap?'M':'L';gap=false;return `${prefix}${1000*seconds/Math.max(1,durationMs/1000)},${17-14*(value-min)/Math.max(.001,max-min)}`;}).join(' ');},[overview,durationMs]);
 const visibleRange=view??{from_ms:live&&follow?Math.max(0,durationMs-600000):0,to_ms:durationMs};
 const chartPoints=useMemo(()=>{const values=timeline?Object.entries(timeline.series??{}).flatMap(([id,values])=>values.map(([seconds,value])=>({seconds,values:{[id]:value}}))).sort((a,b)=>a.seconds-b.seconds):(live?[]:points);if(!compare)return values;const origin=selection?.from_ms??0;return values.filter(p=>!selection||(p.seconds*1000>=selection.from_ms&&p.seconds*1000<=selection.to_ms)).map(p=>({...p,seconds:p.seconds-origin/1000}));},[timeline,points,live,compare?.recordId,selection?.from_ms,selection?.to_ms]);
 const baselinePoints=useMemo(()=>baseline?Object.entries(baseline.series??{}).flatMap(([id,values])=>values.map(([seconds,value])=>({seconds:seconds-(compare?.range?.from_ms??0)/1000,values:{[id]:value}}))).sort((a,b)=>a.seconds-b.seconds):[],[baseline,compare?.range?.from_ms]);
 const chartSelection=compare&&selection?{from_ms:0,to_ms:selection.to_ms-selection.from_ms}:selection;
 const allLabels=sceneLabels(timeline?.labels??savedLabels,origin,durationMs,live,currentLabel);
 const bRange=compare?(selection??{from_ms:0,to_ms:durationMs}):visibleRange;
 const bLabels=compare?shiftedLabels(allLabels,bRange,bRange.from_ms):allLabels;
 const aRange=compare?.range??baseline?.actual_range??{from_ms:0,to_ms:0};
 const aLabels=baseline?shiftedLabels(sceneLabels(baseline.labels??[],baseline.origin_host_ns??'0',baseline.duration_ms??aRange.to_ms,false),aRange,aRange.from_ms):[];
 const comparisonRange={from_ms:0,to_ms:Math.max(1,bRange.to_ms-bRange.from_ms,aRange.to_ms-aRange.from_ms)};
 const select=(range?:TimeRange)=>{if(range&&live){setFollow(false);setView(visibleRange);}onSelection(range);if(range){setFrom(String(range.from_ms/1000));setTo(String(range.to_ms/1000));}};
 const selectFromChart=(range:TimeRange)=>{
   if(!compare){select(range);return;}
   const from=bRange.from_ms+Math.max(0,range.from_ms);
   const to=Math.min(bRange.to_ms,bRange.from_ms+range.to_ms);
   if(from>=to){
     latestError.current(outsideComparisonRange);
     return;
   }
   select({from_ms:from,to_ms:to});
 };
 return <section className="metric-workspace" aria-label="连续曲线工作台"><div className="chart-scroller"><Suspense fallback={<div className="empty-chart">正在加载图表…</div>}><Chart sceneLabels={bLabels} baselineLabels={aLabels} comparing={!!compare} onEditLabel={onEditLabel} status={typeof status==='function'?status(timeline):status} fpsThreshold={fpsThreshold} onDisplayChange={onDisplay} points={chartPoints} metrics={metrics} labels={labels} selection={chartSelection} viewRange={compare?comparisonRange:visibleRange} collectionEvents={(timeline?.collection_events??[]).filter(event=>!compare||!selection||event.from_ms<=selection.to_ms&&(event.to_ms??durationMs)>=selection.from_ms).map(event=>compare?{...event,from_ms:event.from_ms-(selection?.from_ms??0),to_ms:event.to_ms==null?null:event.to_ms-(selection?.from_ms??0)}:event)} eventsTruncated={timeline?.collection_events_truncated} onSelect={selectFromChart} onView={range=>{setFollow(false);const base=compare?selection?.from_ms??0:0;setView({from_ms:range.from_ms+base,to_ms:range.to_ms+base});}} baseline={baselinePoints}/></Suspense></div><div className="overview-track" title="全程概览 · 拖动控制点改变查看范围，不改变统计选区"><svg viewBox="0 0 1000 20" preserveAspectRatio="none" aria-hidden="true"><path d={overviewPath} fill="none" stroke="#7ca3c5" strokeWidth="1"/></svg><span style={{left:`${100*(visibleRange.from_ms)/Math.max(1,durationMs)}%`,width:`${100*((visibleRange.to_ms)-(visibleRange.from_ms))/Math.max(1,durationMs)}%`}}/><input type="range" className="overview-thumb-start" style={{zIndex:visibleRange.from_ms>=durationMs*0.85?4:2}} aria-label="查看范围起点" min={0} max={Math.max(1,durationMs)} step={Math.max(1,durationMs/1000)} value={visibleRange.from_ms} onChange={e=>{setFollow(false);setView({from_ms:Math.min(Number(e.target.value),visibleRange.to_ms-1),to_ms:visibleRange.to_ms});}}/><input type="range" className="overview-thumb-end" style={{zIndex:visibleRange.from_ms>=durationMs*0.85?2:3}} aria-label="查看范围终点" min={0} max={Math.max(1,durationMs)} step={Math.max(1,durationMs/1000)} value={visibleRange.to_ms} onChange={e=>{setFollow(false);setView({from_ms:visibleRange.from_ms,to_ms:Math.max(visibleRange.from_ms+1,Number(e.target.value))});}}/></div><div className="range-tools"><span className="range-selection">统计：{rangeText(selection)}{selection&&<button aria-label="取消统计选区，恢复全程统计" title="恢复全程统计" onClick={()=>select(undefined)}>×</button>}</span>{view&&(view.from_ms>1||view.to_ms<durationMs-1)&&<button onClick={()=>{setView(undefined);setFollow(false);}}>还原缩放</button>}{live&&<button onClick={()=>{setFollow(v=>!v);setView(undefined);}}>{follow?'暂停跟随':'恢复实时跟随'}</button>}<FloatingPanel label="精确范围" trigger="精确范围" className="range-form"><label>区间起点（秒）<input type="number" min={0} step={0.1} value={from} onChange={e=>setFrom(e.target.value)}/></label><label>区间终点（秒）<input type="number" min={0} step={0.1} value={to} onChange={e=>setTo(e.target.value)}/></label><button onClick={()=>{const checked=validateCustomRange(from,to,durationMs);
 if(!checked.range){latestError.current(checked.error??'请检查起止时间');return;}
 select(checked.range);}}>应用区间</button></FloatingPanel></div></section>;
}
