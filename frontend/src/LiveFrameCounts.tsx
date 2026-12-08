import {FloatingPanel} from './FloatingPanel';
import type {Snapshot,Summary} from './protocol';

export function LiveFrameCounts({ids,snapshot,summary}:{ids:string[];snapshot:Snapshot;summary?:Summary|null}){
 return <div className="live-frame-counts">{ids.map(id=>{
  const raw=snapshot.metrics[id];const metric=summary?.metrics[id];
  const count=metric?.event_count??raw?.event_count;
  const name=id==='tool_big_jank'?'BigJank':'Jank';
  return <FloatingPanel key={id} label={`${name} 累计统计`} trigger={<>{name} <b>{typeof count==='number'?`${count} 次`:'统计中'}</b></>} className="collection-detail">
   <p>全程已确认的 {name} 累计次数：{typeof count==='number'?count:'尚无可判定数据'}。</p>
   <p>只统计有效帧区间；采集中断时段不计为 0 次。</p>
   {raw?.health==='not_applicable'&&<p>{raw.reason}</p>}
   {metric?.evaluation_coverage!=null&&<p>算法可判定覆盖率：{metric.evaluation_coverage.toFixed(1)}%</p>}
  </FloatingPanel>;
 })}{!!ids.length&&<span>全程累计</span>}</div>;
}
