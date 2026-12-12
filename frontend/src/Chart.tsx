import type {ReactNode} from 'react';
import {useEffect,useMemo,useRef,useState} from 'react';
import * as echarts from 'echarts/core';
import {LineChart,BarChart} from 'echarts/charts';
import {GridComponent,TooltipComponent,DataZoomComponent,AriaComponent,MarkAreaComponent,MarkLineComponent} from 'echarts/components';
import {CanvasRenderer} from 'echarts/renderers';
import {metricSeries} from './chart-data';
import type {Point} from './chart-data';
import {metricUnits,preference,savePreference,displayedMetrics,formatAxisName} from './workspace-model';
import type {TimeRange,CollectionEvent} from './workspace-model';
import {CollectionTrack} from './CollectionTrack';
import {FloatingPanel} from './FloatingPanel';
import {LabelTrack} from './LabelTrack';
import type {SceneLabel} from './labels';
echarts.use([LineChart,BarChart,GridComponent,TooltipComponent,DataZoomComponent,AriaComponent,MarkAreaComponent,MarkLineComponent,CanvasRenderer]);
export type {Point} from './chart-data';

import { chartPalette as SERIES_COLORS } from './ui/chart-theme';

export function Chart({points,fpsThreshold,metrics:available,labels,selection,onSelect,onView,onEditLabel,sceneLabels=[],baselineLabels=[],comparing=false,baseline=[],status,onDisplayChange,viewRange,collectionEvents=[],eventsTruncated=false}:{sceneLabels?:SceneLabel[];baselineLabels?:SceneLabel[];comparing?:boolean;onEditLabel?:(label:SceneLabel)=>void;onDisplayChange?:(ids:string[])=>void;status?:ReactNode;points:Point[];fpsThreshold?:number;metrics:string[];labels:Record<string,string>;selection?:TimeRange;viewRange?:TimeRange;collectionEvents?:CollectionEvent[];eventsTruncated?:boolean;onSelect?:(range:TimeRange)=>void;onView?:(range:TimeRange)=>void;baseline?:Point[]}){
 const [usedRange,setUsedRange]=useState(()=>preference('chart-range-used',false));
 const gesture=onSelect?'拖动选择统计区间 · 滚轮缩放':'共享时间轴 · 滚轮缩放';
 const [chosen,setChosen]=useState<string[]|null>(()=>preference('chart-order',null));const [enlarged,setEnlarged]=useState<string|null>(null);
 const shown=displayedMetrics(available,chosen);const metrics=enlarged&&shown.includes(enlarged)?[enlarged]:shown;
 useEffect(()=>onDisplayChange?.(metrics),[metrics.join('|'),onDisplayChange]);
 const dragStart=useRef<{seconds:number;x:number;min:number;max:number;left:number;width:number}|null>(null);
 const [preview,setPreview]=useState<{left:number;width:number;fromSec:number;toSec:number}|null>(null);
 const layoutKey=useRef('');
 const groupKey=(id:string)=>id==='tool_jank'||id==='tool_big_jank'?'tool-events':id==='app_cpu_normalized'||id==='system_cpu'?'cpu-capacity':id;
 const groups=Array.from(new Set(metrics.map(groupKey))).map(key=>({key,ids:metrics.filter(id=>groupKey(id)===key)}));
 const element=useRef<HTMLDivElement>(null),instance=useRef<echarts.EChartsType|null>(null);const callbacks=useRef({onSelect,onView});callbacks.current={onSelect,onView};
 const bounds=useMemo(()=>{if(viewRange)return {min:viewRange.from_ms/1000,max:viewRange.to_ms/1000};let min=Infinity,max=-Infinity;for(const p of [...points,...baseline]){min=Math.min(min,p.seconds);max=Math.max(max,p.seconds);}return {min:Number.isFinite(min)?min:0,max:Number.isFinite(max)&&max>min?max:min+1};},[points,baseline,viewRange?.from_ms,viewRange?.to_ms]);
 const choose=(next:string[]|null)=>{setChosen(next);savePreference('chart-order',next);};
 const [plotHeight,setPlotHeight]=useState(0);
 // Only viewport/toolbar changes alter plot geometry. No DOM measurement on a sample tick.
 const cell=enlarged?420:comparing?128:plotHeight
  ? Math.max(88,Math.min(280,Math.floor(plotHeight/Math.max(1,groups.length)))):110;
 useEffect(()=>{
  const plot=element.current, view=plot?.closest('.chart-scroller');
  if(!plot||!view||comparing||enlarged)return;
  const size=new ResizeObserver(()=>{
   const offset=plot.getBoundingClientRect().top-view.getBoundingClientRect().top+view.scrollTop;
   setPlotHeight(Math.max(0,Math.floor(view.clientHeight-offset-2)));
  });
  size.observe(view);
  view.querySelectorAll('.chart-display-tools,.label-track-group').forEach(node=>size.observe(node));
  return ()=>size.disconnect();
 },[!!metrics.length,comparing,enlarged,!!sceneLabels.length]);
 useEffect(()=>{
  if(!element.current)return;const chart=echarts.init(element.current,undefined,{renderer:'canvas'});instance.current=chart;layoutKey.current='';const observer=new ResizeObserver(()=>chart.resize());observer.observe(element.current);
  chart.on('datazoom',(event:unknown)=>{const option=chart.getOption() as {xAxis?:{min:number;max:number}[]};const raw=event as {batch?:{start?:number;end?:number}[];start?:number;end?:number};const e=raw.batch?.[0]??raw;const x=option.xAxis?.[0];if(x&&e.start!=null&&e.end!=null)callbacks.current.onView?.({from_ms:(x.min+(x.max-x.min)*e.start/100)*1000,to_ms:(x.min+(x.max-x.min)*e.end/100)*1000});});
  return()=>{observer.disconnect();chart.dispose();instance.current=null;};
 },[metrics.length>0]);
 useEffect(()=>{
  const chart=instance.current;if(!chart||!metrics.length)return;
  // Rebuild only after an intentional layout change. Routine snapshots merge
  // into the existing tooltip view so its stationary pointer stays visible.
  const layout=JSON.stringify([metrics,!!baseline.length,enlarged]);
  chart.setOption({animation:false,aria:{enabled:true},color:SERIES_COLORS,tooltip:{backgroundColor:'#202020',borderColor:'#444',textStyle:{color:'#f5f5f5'},trigger:'axis',confine:true,transitionDuration:0,valueFormatter:(v:unknown)=>typeof v==='number'?v.toFixed(2):'无有效数据'},axisPointer:{link:[{xAxisIndex:'all'}]},grid:groups.map((group,i)=>({id:group.key,left:64,right:24,top:i*cell+29,height:cell-51})),xAxis:groups.map((group,i)=>({id:group.key,type:'value',gridIndex:i,min:bounds.min,max:bounds.max,name:'秒',nameGap:8,nameTextStyle:{color:'#aaa'},axisLabel:{fontSize:11,color:'#aaa',formatter:(v:number)=>Number(v.toFixed(2)).toString()},splitLine:{show:false}})),yAxis:groups.map((group,i)=>({id:group.key,type:'value',gridIndex:i,name:formatAxisName(group.ids,labels,metricUnits),nameTextStyle:{align:'left',fontSize:12,color:'#d2d2d2'},axisLabel:{color:'#aaa',fontSize:11,hideOverlap:true},splitNumber:3,scale:false,min:(extent:{min:number})=>Math.min(0,extent.min),splitLine:{lineStyle:{color:'#303030'}}})),dataZoom:[{id:'time-window',type:'inside',start:0,end:100,xAxisIndex:groups.map((_,i)=>i),filterMode:'none',zoomOnMouseWheel:true,moveOnMouseMove:false,moveOnMouseWheel:false}],series:metrics.flatMap((id,i)=>{
   const data=metricSeries(points,id);const axis=groups.findIndex(group=>group.key===groupKey(id));const series:Record<string,unknown>[]=[{id:id+'-B',name:`${labels[id]??id}${baseline.length?' · B':''}`,type:id==='tool_jank'||id==='tool_big_jank'?'bar':'line',xAxisIndex:axis,yAxisIndex:axis,showSymbol:true,showAllSymbol:true,symbolSize:(_value:unknown,params:{dataIndex:number})=>{const n=params.dataIndex;return data[n]?.[1]!=null&&(n===0||data[n-1][1]==null)&&(n===data.length-1||data[n+1][1]==null)?5:0;},connectNulls:false,lineStyle:{width:1.6},itemStyle:{color:comparing ? SERIES_COLORS[0] : SERIES_COLORS[i%4]},data,markLine:id==='fps'&&fpsThreshold!=null&&!baseline.length?{silent:true,symbol:'none',lineStyle:{color:'#fabe52',type:'dashed'},label:{position:'insideEndTop',formatter:'门限 {c}',color:'#fabe52',fontSize:11},data:[{yAxis:fpsThreshold}]}:undefined,markArea:{silent:true,itemStyle:{color:'#5c94fa1a'},data:[...(!comparing&&groups[axis].ids[0]===id?sceneLabels.filter(label=>label.interval.to_ms>bounds.min*1000&&label.interval.from_ms<bounds.max*1000).map(label=>[{xAxis:Math.max(bounds.min,label.interval.from_ms/1000),itemStyle:{color:label.color+'24'}},{xAxis:Math.min(bounds.max,label.interval.to_ms/1000)}]):[]),...(selection?[[{xAxis:selection.from_ms/1000,itemStyle:{color:'#5c94fa1a',borderColor:'#5c94fa',borderWidth:1}},{xAxis:selection.to_ms/1000}]]:[]),...collectionEvents.filter(event=>event.metric_ids.includes(id)).map(event=>[{xAxis:Math.max(bounds.min,event.from_ms/1000),itemStyle:{color:'#c1832420'}},{xAxis:Math.min(bounds.max,(event.to_ms??bounds.max*1000)/1000)}])]}}];
   if(baseline.length)series.push({id:id+'-A',name:`${labels[id]??id} · A`,type:'line',xAxisIndex:axis,yAxisIndex:axis,showSymbol:false,connectNulls:false,lineStyle:{type:'dashed',width:1.5,color:'#ad8fff'},itemStyle:{color:'#ad8fff'},data:metricSeries(baseline,id)});return series;
  })},{notMerge:layoutKey.current!==layout});layoutKey.current=layout;
  const height=groups.length*cell;if(chart.getHeight()!==height)chart.resize({height});
 },[points,metrics.join('|'),labels,selection,baseline,bounds,enlarged,fpsThreshold,collectionEvents,sceneLabels,comparing,cell]);

 return <><div className="chart-display-tools"><FloatingPanel label="显示指标" trigger={<>显示指标 · {shown.length}/{available.length}</>} className="metric-popover"><p>仅调整显示，不改变采集项。</p>{available.map(id=><label key={id}><input type="checkbox" checked={shown.includes(id)} disabled={!shown.includes(id)&&shown.length>=8} onChange={e=>choose(e.target.checked?[...shown,id]:shown.filter(x=>x!==id))}/>{labels[id]??id}</label>)}<button onClick={()=>choose(null)}>恢复默认曲线</button></FloatingPanel><FloatingPanel label="图表顺序 / 放大" trigger="图表顺序 / 放大" triggerTitle={gesture} className="metric-popover">{usedRange&&<p>{gesture}</p>}{shown.map((id,i)=><div className="chart-order" key={id}><span>{labels[id]??id}</span><button aria-label={`上移 ${labels[id]??id}`} disabled={i===0} onClick={()=>{const next=[...shown];[next[i-1],next[i]]=[next[i],next[i-1]];choose(next);}}>↑</button><button onClick={()=>setEnlarged(enlarged===id?null:id)}>{enlarged===id?'恢复多图':'放大'}</button></div>)}</FloatingPanel>{enlarged&&<button onClick={()=>setEnlarged(null)}>恢复多图</button>}{status}{baseline.length?<span>实线 B · 虚线 A · 起点对齐</span>:!usedRange&&<span>{gesture}</span>}</div>{comparing&&<LabelTrack title="A · Label" items={baselineLabels} range={{from_ms:bounds.min*1000,to_ms:bounds.max*1000}}/>}<LabelTrack title={comparing?"B · Label":"Label"} items={sceneLabels} range={{from_ms:bounds.min*1000,to_ms:bounds.max*1000}} onEdit={onEditLabel} onSelect={onSelect}/><CollectionTrack events={collectionEvents} range={{from_ms:bounds.min*1000,to_ms:bounds.max*1000}} labels={labels} onSelect={onSelect} truncated={eventsTruncated}/>{!metrics.length?<div className="empty-chart">请选择需要查看的曲线。</div>:<div className="curve-container"><div ref={element} onPointerDownCapture={e=>{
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
  }} role="img" aria-label="性能时间曲线，拖动选择统计区间，缺失样本保留断点" style={{width:'100%',height:groups.length*cell}}/>{groups.map((group,i)=>group.ids.length>1?(<div key={group.key} className="subplot-legend" style={{top:i*cell+4}} aria-label="同轴曲线图例">{group.ids.map(id=>{const idx=metrics.indexOf(id);return <span key={id} className="subplot-legend-item"><i className="legend-swatch" style={{background:SERIES_COLORS[(idx>=0?idx:0)%4]}}/>{labels[id]??id}</span>;})}</div>):null)}{preview&&<div className="chart-drag-preview" style={{left:preview.left,width:preview.width}}><span className="chart-drag-label">{`${preview.fromSec.toFixed(1)}s – ${preview.toSec.toFixed(1)}s (${(preview.toSec-preview.fromSec).toFixed(1)}s)`}</span></div>}</div>}{!points.length&&<p className="chart-waiting">等待有效数据 · 只有已选择且实际采到的指标会出现在这里。</p>}</>;
}
