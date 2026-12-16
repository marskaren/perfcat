import {FloatingPanel} from './FloatingPanel';
import type {CollectionEvent,TimeRange} from './workspace-model';

export function CollectionTrack({events,range,labels,onSelect,truncated}:{events:CollectionEvent[];range:TimeRange;labels:Record<string,string>;onSelect?:(range:TimeRange)=>void;truncated?:boolean}){
 if(!events.length)return null;
 const visible=events.filter(event=>event.from_ms<range.to_ms&&(event.to_ms??range.to_ms)>range.from_ms);
 if(!visible.length)return null;
 const waiting=visible.some(event=>event.status==='interrupted');
 return <div className="collection-track" aria-label="采集中断与恢复">
  <FloatingPanel label="采集中断与恢复详情" trigger={`采集波动 · ${visible.length}${truncated?'+':''} 段${waiting?' · 等待恢复':''}`} className="collection-detail">
   <p>下方色带标出采集波动的位置。缺失时段无法用于判断游戏帧率或卡顿。</p>
   {visible.map(event=><section className="collection-event" key={event.id}>
     <p><b>{(event.from_ms/1000).toFixed(2)} 秒</b> 开始中断{event.to_ms!=null?`，${(event.to_ms/1000).toFixed(2)} 秒恢复`:'，尚无恢复后的有效采样'}。</p>
     <p>{collectionReason(event.reason)}</p><p className="subtle">影响：{event.metric_ids.map(id=>labels[id]??id).join('、')}</p>
     <details><summary>诊断详情</summary><p>{event.reason}</p>{event.recovery_reason&&<p>{event.recovery_reason}</p>}</details>
     {onSelect&&(event.to_ms??range.to_ms)>event.from_ms&&<button type="button" onClick={()=>onSelect({from_ms:event.from_ms,to_ms:event.to_ms??range.to_ms})}>统计此区间</button>}
   </section>)}
   {truncated&&<p className="subtle">仅显示最近 100 处中断</p>}
  </FloatingPanel>
  <div className="collection-spans" aria-hidden="true">{visible.map(event=>{
   const width=range.to_ms-range.from_ms;
   return <span key={event.id} className={event.status} style={{left:`${100*(Math.max(range.from_ms,event.from_ms)-range.from_ms)/width}%`,width:`${100*(Math.min(range.to_ms,event.to_ms??range.to_ms)-Math.max(range.from_ms,event.from_ms))/width}%`}}/>;
  })}</div>
 </div>;
}

function collectionReason(reason:string){
 if(/ADB|设备连接|设备响应/.test(reason))return '设备通信曾中断。恢复连接后继续读取可确认的历史帧。';
 if(/TTL|有效期/.test(reason))return '数据未及时到达，后续有效帧会自动补齐可确认的区间。';
 if(/查询超时/.test(reason))return '手机响应较慢，本次读取未完成。';
 if(/overlap_anchor_missing|frame_history_empty_or_regressed/.test(reason))return '手机保留的帧记录未覆盖整个区间，缺失部分保留为空。';
 if(/baseline_required/.test(reason))return '正在重新建立帧采集基线。';
 return reason;
}
