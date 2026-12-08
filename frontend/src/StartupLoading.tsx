import './startup-loading.css';
export interface StartupProgress {phase:string;elapsed_ms:number;ready_metrics:string[];pending_metrics:string[]}
export function StartupLoading({progress,selected,labels}:{progress?:StartupProgress;selected:string[];labels:Record<string,string>}){
 const ready=progress?.ready_metrics??[];
 const pending=progress?.pending_metrics??selected;
 return <section className="startup-loading" role="status" aria-live="polite" aria-label="采集准备中">
  <span className="startup-spinner" aria-hidden="true"/>
  <h3>采集准备中</h3>
  <p>{progress?.phase==='target_check'?'正在核验设备与应用':progress?.phase==='capability_check'?'正在检查所选采集来源':progress?.phase==='waiting_previous_check'?'正在结束上一次能力检查':'正在校时并建立所选指标的采集基线'}</p>
  <p className="subtle">首项达到本次启动条件后自动开始计时。现在可以在上方取消。</p>
  <div className="startup-metrics">{selected.map(id=><span key={id} data-ready={ready.includes(id)}>{ready.includes(id)?'已就绪':'准备中'} · {labels[id]??id}</span>)}</div>
  <small>准备耗时 {((progress?.elapsed_ms??0)/1000).toFixed(1)} 秒{pending.length?` · 等待 ${pending.length} 项`:''}</small>
 </section>;
}
