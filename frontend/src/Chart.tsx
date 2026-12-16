import { Icon } from './ui/icons';
import type {ReactNode} from 'react';
import {useEffect,useMemo,useRef,useState} from 'react';
import * as echarts from 'echarts/core';
import {LineChart,BarChart} from 'echarts/charts';
import {GridComponent,TooltipComponent,AriaComponent,MarkAreaComponent,MarkLineComponent} from 'echarts/components';
import {CanvasRenderer} from 'echarts/renderers';
import {metricSeries} from './chart-data';
import type {Point} from './chart-data';
import {preference,savePreference,displayedMetrics} from './workspace-model';
import type {ChartFilter,TimeRange,CollectionEvent} from './workspace-model';
import {CollectionTrack} from './CollectionTrack';
import {FloatingPanel} from './FloatingPanel';
import {LabelTrack} from './LabelTrack';
import type {SceneLabel} from './labels';
echarts.use([LineChart,BarChart,GridComponent,TooltipComponent,AriaComponent,MarkAreaComponent,MarkLineComponent,CanvasRenderer]);
export type {Point} from './chart-data';

import { areaStyle, chartTooltip, chartPalette as SERIES_COLORS } from './ui/chart-theme';

import { PlotHeaders, groupPlots } from './components/PlotHeaders';
import { NetworkChoices } from './NetworkChoices';
import { networkDetail } from './network-display';
import { zoomWindow } from './timeline-view';

interface ChartProps {
  activeInterfaces?: string[];
  sceneLabels?: SceneLabel[];
  baselineLabels?: SceneLabel[];
  comparing?: boolean;
  onEditLabel?: (label: SceneLabel) => void;
  status?: ReactNode;
  initialFilter?: ChartFilter;
  onDisplayChange?: (ids: string[], filter: ChartFilter) => void;
  points: Point[];
  fpsThreshold?: number;
  metrics: string[];
  labels: Record<string, string>;
  selection?: TimeRange;
  viewRange?: TimeRange;
  extentMs?: number;
  collectionEvents?: CollectionEvent[];
  eventsTruncated?: boolean;
  onSelect?: (range: TimeRange) => void;
  onView?: (range: TimeRange) => void;
  onResetView?: () => void;
  baseline?: Point[];
}

export function Chart({
  points, fpsThreshold, metrics: available, labels, selection, onSelect, onView, onResetView, extentMs,
  onEditLabel, sceneLabels = [], baselineLabels = [], comparing = false, baseline = [], status,
  initialFilter, onDisplayChange, viewRange, collectionEvents = [], eventsTruncated = false, activeInterfaces = [],
}: ChartProps) {
 const [usedRange,setUsedRange]=useState(()=>preference('chart-range-used',false));
 const gesture='拖动选择统计区间 · Ctrl + 滚轮缩放 · 双击时间轴还原';
 const [filter,setFilter]=useState<ChartFilter>(()=>initialFilter??{hidden:[],order:[]});
 const [focusKey,setFocusKey]=useState<string|null>(null);
 const shown=displayedMetrics(available,filter);
 const plots=groupPlots(shown);
 const enlarged=plots.find(plot=>plot.key===focusKey);
 const groups=enlarged?[enlarged]:plots;
 const metrics=enlarged?.ids??shown;
 useEffect(()=>{if(!enlarged)setFocusKey(null);},[enlarged?.key]);
 const toggle=(key:string)=>{
   setFocusKey(key===focusKey?null:key);
   const scroller=element.current?.closest('.chart-scroller');
   if(scroller)scroller.scrollTop=0;
 };
 const move=(from:number,to:number)=>{
   if(from===to||!plots[from]||!plots[to])return;
   const ordered=plots.slice();
   const [moved]=ordered.splice(from,1);
   ordered.splice(to,0,moved);
   setFilter({...filter,order:ordered.flatMap(plot=>plot.ids)});
 };
 useEffect(()=>onDisplayChange?.(metrics,filter),[metrics.join('|'),filter,onDisplayChange]);
 const dragStart=useRef<{seconds:number;x:number;min:number;max:number;left:number;width:number}|null>(null);
 const [preview,setPreview]=useState<{left:number;width:number;fromSec:number;toSec:number}|null>(null);
 const layoutKey=useRef('');
 const element=useRef<HTMLDivElement>(null),instance=useRef<echarts.EChartsType|null>(null);
 const bounds=useMemo(()=>{if(viewRange)return {min:viewRange.from_ms/1000,max:viewRange.to_ms/1000};let min=Infinity,max=-Infinity;for(const p of [...points,...baseline]){min=Math.min(min,p.seconds);max=Math.max(max,p.seconds);}return {min:Number.isFinite(min)?min:0,max:Number.isFinite(max)&&max>min?max:min+1};},[points,baseline,viewRange?.from_ms,viewRange?.to_ms]);
 const [plotHeight,setPlotHeight]=useState(0);
 // Only viewport/toolbar changes alter plot geometry. No DOM measurement on a sample tick.
 const cell=enlarged?Math.max(comparing?128:88,plotHeight||280):comparing?128:plotHeight
  ? Math.max(88,Math.min(280,Math.floor(plotHeight/Math.max(1,groups.length)))):110;
 useEffect(()=>{
  const plot=element.current, view=plot?.closest('.chart-scroller');
  if(!plot||!view)return;
  const size=new ResizeObserver(()=>{
   const offset=plot.getBoundingClientRect().top-view.getBoundingClientRect().top+view.scrollTop;
   setPlotHeight(Math.max(0,Math.floor(view.clientHeight-offset-2)));
  });
  size.observe(view);
  view.querySelectorAll('.chart-display-tools,.label-track-group,.collection-track').forEach(node=>size.observe(node));
  return ()=>size.disconnect();
 },[!!metrics.length,comparing,!!sceneLabels.length,!!baselineLabels.length,!!collectionEvents.length]);

 // Do not register ECharts' inside dataZoom: it consumes plain wheel events,
 // and its local zoom would compete with the shared viewport on refresh.
 const wheelState=useRef({viewRange,extentMs,onView});
 wheelState.current={viewRange,extentMs,onView};
 useEffect(()=>{
  const container=element.current?.parentElement;
  if(!container)return;
  const wheel=(event:WheelEvent)=>{
    const {viewRange,extentMs,onView}=wheelState.current;
    if(!event.ctrlKey||!viewRange||!extentMs||!onView)return;
    event.preventDefault();
    const rect=container.getBoundingClientRect();
    const position=(event.clientX-rect.left-64)/Math.max(1,rect.width-88);
    const unit=event.deltaMode===1?16:event.deltaMode===2?rect.height:1;
    const next=zoomWindow(viewRange,extentMs,position,event.deltaY*unit);
    if(next.from_ms!==viewRange.from_ms||next.to_ms!==viewRange.to_ms)onView(next);
  };
  container.addEventListener('wheel',wheel,{passive:false});
  return ()=>container.removeEventListener('wheel',wheel);
 },[!!metrics.length]);
 useEffect(()=>{
  if(!element.current)return;const chart=echarts.init(element.current,undefined,{renderer:'canvas'});instance.current=chart;layoutKey.current='';const observer=new ResizeObserver(()=>chart.resize());observer.observe(element.current);
  return()=>{observer.disconnect();chart.dispose();instance.current=null;};
 },[metrics.length>0]);
 useEffect(()=>{
  const chart=instance.current;if(!chart||!metrics.length)return;
  // Rebuild only after an intentional layout change. Routine snapshots merge
  // into the existing tooltip view so its stationary pointer stays visible.
  const layout=JSON.stringify([metrics,comparing,enlarged?.key]);
  chart.setOption({backgroundColor:'#0E1320',animation:false,aria:{enabled:true},color:SERIES_COLORS,tooltip:{...chartTooltip,trigger:'axis',confine:true,transitionDuration:0,valueFormatter:(v:unknown)=>typeof v==='number'?v.toFixed(2):'无有效数据'},axisPointer:{link:[{xAxisIndex:'all'}]},grid:groups.map((group,i)=>({id:group.key,left:64,right:24,top:i*cell+29,height:cell-51})),xAxis:groups.map((group,i)=>({id:group.key,type:'value',gridIndex:i,min:bounds.min,max:bounds.max,name:'秒',nameGap:8,nameTextStyle:{color:'#9DAAC3'},axisLabel:{fontSize:11,color:'#9DAAC3',formatter:(v:number)=>Number(v.toFixed(2)).toString()},splitLine:{show:false}})),yAxis:groups.map((group,i)=>({id:group.key,type:'value',gridIndex:i,axisLabel:{color:'#9DAAC3',fontSize:11,hideOverlap:true},splitNumber:3,scale:false,min:(extent:{min:number})=>Math.min(0,extent.min),splitLine:{lineStyle:{color:'#1E273B'}}})),series:metrics.flatMap((id,i)=>{
   const bar = !comparing && (id === 'tool_jank' || id === 'tool_big_jank');
   const color=comparing ? '#77A9FF' : SERIES_COLORS[i%4];
   const data=metricSeries(points,id);const axis=groups.findIndex(group=>group.ids.includes(id));const series:Record<string,unknown>[]=[{id:id+'-B',name:`${labels[id]??id}${comparing?' · B':''}`,type:bar?'bar':'line',xAxisIndex:axis,yAxisIndex:axis,showSymbol:true,showAllSymbol:true,symbolSize:(_value:unknown,params:{dataIndex:number})=>{const n=params.dataIndex;return data[n]?.[1]!=null&&(n===0||data[n-1][1]==null)&&(n===data.length-1||data[n+1][1]==null)?5:0;},connectNulls:false,lineStyle:{width:1.6},itemStyle:{color},areaStyle:bar?undefined:areaStyle(color),data,markLine:id==='fps'&&fpsThreshold!=null&&!comparing?{silent:true,symbol:'none',lineStyle:{color:'#fabe52',type:'dashed'},label:{position:'insideEndTop',offset:[-72,0],formatter:'门限 {c}',color:'#fabe52',fontSize:11},data:[{yAxis:fpsThreshold}]}:undefined,markArea:{silent:true,itemStyle:{color:'#5c94fa1a'},data:[...(!comparing&&groups[axis].ids[0]===id?sceneLabels.filter(label=>label.interval.to_ms>bounds.min*1000&&label.interval.from_ms<bounds.max*1000).map(label=>[{xAxis:Math.max(bounds.min,label.interval.from_ms/1000),itemStyle:{color:label.color+'24'}},{xAxis:Math.min(bounds.max,label.interval.to_ms/1000)}]):[]),...(selection?[[{xAxis:selection.from_ms/1000,itemStyle:{color:'#5c94fa1a',borderColor:'#5c94fa',borderWidth:1}},{xAxis:selection.to_ms/1000}]]:[]),...collectionEvents.filter(event=>event.metric_ids.includes(id)).map(event=>[{xAxis:Math.max(bounds.min,event.from_ms/1000),itemStyle:{color:'#c1832420'}},{xAxis:Math.min(bounds.max,(event.to_ms??bounds.max*1000)/1000)}])]}}];
   if(comparing)series.push({id:id+'-A',name:`${labels[id]??id} · A`,type:'line',xAxisIndex:axis,yAxisIndex:axis,showSymbol:false,connectNulls:false,lineStyle:{type:'dashed',width:1.5,color:'#ad8fff'},itemStyle:{color:'#ad8fff'},areaStyle:areaStyle('#ad8fff'),data:metricSeries(baseline,id)});return series;
  })},{notMerge:layoutKey.current!==layout});layoutKey.current=layout;
  const height=groups.length*cell;if(chart.getHeight()!==height)chart.resize({height});
 },[points,metrics.join('|'),labels,selection,baseline,bounds,enlarged?.key,fpsThreshold,collectionEvents,sceneLabels,comparing,cell]);

 const range={from_ms:bounds.min*1000,to_ms:bounds.max*1000};
 const primary = available.filter(id => !networkDetail(id));
 const choice = (id: string) => (
   <label key={id}>
     <input type="checkbox" checked={shown.includes(id)} onChange={event => {
       const checked = event.target.checked;
       const key = networkDetail(id) ? 'network' : 'hidden';
       const list = filter[key] ?? [];
       setFilter({...filter, [key]: checked === (key === 'network') ? [...list,id] : list.filter(x => x !== id)});
     }} />
     {labels[id] ?? id}
   </label>
 );
 return <>
   <div className="chart-display-tools">
     <FloatingPanel label="显示指标" trigger={<>显示指标 · {shown.length}{primary.length===available.length ? `/${available.length}` : ' 项'}</>} className="metric-popover">
       {primary.map(choice)}
       <NetworkChoices available={available} shown={shown} active={activeInterfaces} choice={choice} />
       <button type="button" onClick={()=>{setFilter({hidden:[],order:[]});setFocusKey(null);}}>恢复默认曲线</button>
     </FloatingPanel>
     <FloatingPanel label="图表顺序 / 放大" trigger="图表顺序 / 放大" triggerTitle={gesture} className="metric-popover">
       <p>拖动标题排序，双击标题放大或恢复。</p>
       {onView&&<p>{gesture}</p>}
       {plots.map(({key,ids},i)=>{
         const name=ids.map(id=>labels[id]??id).join(' / ');
         return <div className="chart-order" key={key}>
           <span>{name}</span>
           <button type="button" aria-label={`上移 ${name}`} disabled={i===0} onClick={()=>move(i,i-1)}><Icon name="up" /></button>
           <button type="button" aria-label={`下移 ${name}`} disabled={i===plots.length-1} onClick={()=>move(i,i+1)}><Icon name="down" /></button>
           <button type="button" onClick={()=>toggle(key)}>{enlarged?.key===key?'恢复多图':'放大'}</button>
         </div>;
       })}
     </FloatingPanel>
     {enlarged&&<button type="button" onClick={()=>toggle(enlarged.key)}>恢复多图</button>}
     {status}
     {comparing?<span>实线 B · 虚线 A · 起点对齐</span>:onView&&!usedRange&&<span>{gesture}</span>}
   </div>
   {comparing&&<LabelTrack title="A · Label" items={baselineLabels} range={range}/>}
   <LabelTrack title={comparing?'B · Label':'Label'} items={sceneLabels} range={range}
     onEdit={onEditLabel} onSelect={onSelect}/>
   <CollectionTrack events={collectionEvents} range={range} labels={labels} onSelect={onSelect} truncated={eventsTruncated}/>
   {!metrics.length?<div className="empty-chart">{!available.length?'暂无有效数据':primary.length?'请选择需要查看的曲线。':'暂无可汇总的网络读数，请在“显示指标 → 网络明细”中选择接口。'}</div>:<div className="curve-container">
     <div ref={element} onDoubleClick={event=>{
       const y=event.clientY-event.currentTarget.getBoundingClientRect().top;
       if(y%cell>=cell-22)onResetView?.();
     }} onPointerDownCapture={e=>{
   if(e.button!==0||!onSelect)return;const rect=e.currentTarget.getBoundingClientRect(),chart=instance.current;
   const x=e.clientX-rect.left,y=e.clientY-rect.top;
   if(!chart||!groups.some((_,i)=>chart.containPixel({gridIndex:i},[x,y])))return;
   dragStart.current={seconds:bounds.min+Math.max(0,Math.min(1,(x-64)/Math.max(1,rect.width-88)))*(bounds.max-bounds.min),x:e.clientX,min:bounds.min,max:bounds.max,left:rect.left,width:rect.width};
   e.currentTarget.setPointerCapture(e.pointerId);
  }} onPointerMoveCapture={e=>{
   const drag=dragStart.current;if(!drag)return;const begin=drag.x-drag.left,end=Math.max(64,Math.min(drag.width-24,e.clientX-drag.left));
   if(Math.abs(e.clientX-drag.x)>=4){
    const endSec=drag.min+Math.max(0,Math.min(1,(end-64)/Math.max(1,drag.width-88)))*(drag.max-drag.min);
    setPreview({left:Math.min(begin,end),width:Math.abs(begin-end),fromSec:Math.min(drag.seconds,endSec),toSec:Math.max(drag.seconds,endSec)});
   }
  }} onPointerCancelCapture={()=>{dragStart.current=null;setPreview(null);}} onLostPointerCapture={()=>{dragStart.current=null;setPreview(null);}} onPointerUpCapture={e=>{
   const drag=dragStart.current;dragStart.current=null;setPreview(null);if(!drag||Math.abs(e.clientX-drag.x)<4)return;
   const end=drag.min+Math.max(0,Math.min(1,(e.clientX-drag.left-64)/Math.max(1,drag.width-88)))*(drag.max-drag.min);
   if(Math.abs(end-drag.seconds)>.001&&onSelect){
     onSelect({from_ms:Math.max(0,Math.min(drag.seconds,end)*1000),to_ms:Math.max(drag.seconds,end)*1000});
     if(!usedRange&&!comparing){setUsedRange(true);savePreference('chart-range-used',true);}
   }
  }} role="img" aria-label="性能时间曲线，拖动选择统计区间，缺失样本保留断点" style={{width:'100%',height:groups.length*cell}}/>
     <PlotHeaders plots={groups} metrics={metrics} labels={labels} cell={cell} enlarged={!!enlarged}
       onToggle={toggle} onMove={move}/>
     {preview&&<div className="chart-drag-preview" style={{left:preview.left,width:preview.width}}>
       <span className="chart-drag-label">{`${preview.fromSec.toFixed(1)}s – ${preview.toSec.toFixed(1)}s (${(preview.toSec-preview.fromSec).toFixed(1)}s)`}</span>
     </div>}
   </div>}
   {!points.length&&!baseline.length&&!!metrics.length&&<p className="chart-waiting">等待有效数据 · 只有已选择且实际采到的指标会出现在这里。</p>}
 </>;
}
