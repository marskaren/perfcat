import {FloatingPanel} from './FloatingPanel';
import type {Snapshot,Summary} from './protocol';

export function LiveFrameCounts({ids,snapshot,summary}:{ids:string[];snapshot:Snapshot;summary?:Summary|null}){
 const counts=ids.flatMap(id=>{
  const raw=snapshot.metrics[id];const metric=summary?.metrics[id];
  const count=metric?.event_count??raw?.event_count;
  if(typeof count!=='number'||!Number.isFinite(count))return [];
  const name=id==='tool_big_jank'?'BigJank':'Jank';
  return [<FloatingPanel key={id} label={`${name} 累计统计`} trigger={<>{name} <b>{count} 次</b></>} className="collection-detail">
   <p>全程已确认的 {name} 累计次数：{count}。</p>
   <p>只统计有效帧区间；采集中断时段不计为 0 次。</p>
   {raw?.health==='not_applicable'&&<p>{raw.reason}</p>}
   {metric?.evaluation_coverage!=null&&<p>算法可判定覆盖率：{metric.evaluation_coverage.toFixed(1)}%</p>}
  </FloatingPanel>];
 });
 return counts.length ? <div className="live-frame-counts">{counts}<span>全程累计</span></div> : null;
}
