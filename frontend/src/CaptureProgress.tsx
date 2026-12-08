import type {Snapshot} from './protocol';

export function CaptureProgress({snapshot,labels}:{snapshot:Snapshot;labels:Record<string,string>}){
 const pending=snapshot.session?.startup?.pending_metrics??[];
 const noBudget=(id:string)=>id==='slow_frames'&&(snapshot.session?.target_fps===null||snapshot.session?.update_expectation==='on_demand');
 const inactive=pending.filter(id=>noBudget(id)||snapshot.metrics[id]?.health==='not_applicable');
 const waiting=pending.filter(id=>!inactive.includes(id));
 if(!waiting.length&&!inactive.length)return null;
 return <aside className={`capture-progress ${waiting.length?'waiting':''}`} role="status">
  {!!waiting.length&&<p>等待首批数据：{waiting.map(id=>labels[id]??id).join('、')}。其他指标继续采集。</p>}
  {inactive.map(id=><p key={id}>{labels[id]??id}：{noBudget(id)?snapshot.session?.update_expectation==='on_demand'?'按需更新场景不计算工具慢帧':'需要先设置目标帧率':snapshot.metrics[id]?.reason||'当前场景不适用'}{id==='slow_frames'?'，可在“场景条件”中设置。':''}</p>)}
 </aside>;
}
