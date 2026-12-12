import type {Session,StartOperation} from './protocol';
import './startup-loading.css';
export interface StartupProgress {phase:string;elapsed_ms:number;ready_metrics:string[];pending_metrics:string[]}

type StartupProps = {
 progress?:StartupProgress;
 session?:Session;
 operation?:StartOperation|null;
 selected:string[];
 labels:Record<string,string>;
};

export function StartupLoading({progress,selected,labels,session,operation}:StartupProps){
 // Only the active operation or its matching session can specify the policy.
 const policy=session?.startup_policy;
 const mode=policy==='selected_sources_ready_v1'?'strict':policy==='available_sources_ready_v2'?'available':
  operation?.startup_mode??session?.startup_mode;
 const cancelling=operation?.status==='cancelling';
 const phase=cancelling?'正在取消启动':!progress?'正在提交测试':
  progress.phase==='target_check'?'正在核验设备与应用':
  progress.phase==='capability_check'?'正在检查所选采集来源':
  progress.phase==='waiting_previous_check'?'正在结束上一次能力检查':'正在校时并建立所选指标的采集基线';
 const ready=progress?.ready_metrics??[];
 const pending=progress?.pending_metrics??selected;
 return <section className="startup-loading" role="status" aria-live="polite" aria-label="采集准备中">
  <span className="startup-spinner" aria-hidden="true"/>
  <h3>{phase}</h3>
  {!cancelling&&<p className="subtle">{mode==='strict'?'全部所选指标就绪后计时':mode==='available'?'首个可用指标就绪后计时':'尚未开始计时'}</p>}
  <div className="startup-metrics">{selected.map(id=><span key={id} data-ready={ready.includes(id)}>{ready.includes(id)?'已就绪':'准备中'} · {labels[id]??id}</span>)}</div>
  <small>准备耗时 {((progress?.elapsed_ms??0)/1000).toFixed(1)} 秒{pending.length?` · 等待 ${pending.length} 项`:''}</small>
 </section>;
}
