import {useState} from 'react';
import { ModalDialog } from './ui/ModalDialog';
import type {CoreBridge} from './bridge';
import {errorText} from './bridge';
import type {RecordInfo} from './protocol';

export interface Conditions {target_fps:number|null;update_expectation:string;graphics_preset?:string}
export function ConditionFields({value,onChange}:{value:Conditions;onChange:(value:Conditions)=>void}){
  return <div className="details-form"><label>本段目标帧率<input type="number" min={1} max={480} placeholder="例如 60" value={value.target_fps??''} onChange={e=>onChange({...value,target_fps:e.target.value?Number(e.target.value):null})}/></label><label>本段更新预期<select value={value.update_expectation} onChange={e=>onChange({...value,update_expectation:e.target.value})}><option value="unknown">未知</option><option value="continuous">持续更新</option><option value="on_demand">按需更新 / 静止画面</option></select></label><label>本段画质（手动声明）<input value={value.graphics_preset??''} placeholder="例如 极致画质" onChange={e=>onChange({...value,graphics_preset:e.target.value})}/></label></div>;
}
export function SceneConditions({enabled,value,onApply}:{enabled:boolean;value:Conditions;onApply:(enabled:boolean,value:Conditions)=>void}){
  const [open,setOpen]=useState(false),[draftEnabled,setDraftEnabled]=useState(enabled),[draft,setDraft]=useState(value);
 const close = () => setOpen(false);
 return <ModalDialog label="场景条件" className="scene-conditions-dialog" open={open}
   trigger={enabled ? '场景条件 · 已配置' : '场景条件'}
   onOpenChange={next => {
     if (next) { setDraftEnabled(enabled); setDraft({...value}); }
     setOpen(next);
   }}
   descriptionId="scene-conditions-description"
   footer={<>
     <button type="button" onClick={close}>取消</button>
     <button type="submit" form="scene-form" className="primary">保存条件</button>
   </>}>
   <form id="scene-form" onSubmit={e=>{e.preventDefault();onApply(draftEnabled,draft);close();}}>
      <div className="scene-conditions-body"><p id="scene-conditions-description">下次标点生效，不修改游戏设置。</p>
        <label className="scene-conditions-toggle"><input type="checkbox" data-initial-focus checked={draftEnabled} onChange={e=>setDraftEnabled(e.target.checked)}/>本次切换同时修改条件</label>
        {!draftEnabled&&<p className="scene-conditions-hint">沿用上一段条件</p>}
        <fieldset disabled={!draftEnabled}><legend>下一段测试条件</legend><ConditionFields value={draft} onChange={setDraft}/></fieldset>
      </div>
   </form>
 </ModalDialog>;
}
export function RecoverRecord({core,record,onJob,onPreserved}:{core:CoreBridge;record:RecordInfo;onJob:(id:string)=>Promise<void>;onPreserved:()=>Promise<void>}){
  const [directory,setDirectory]=useState(''),[error,setError]=useState(''),[busy,setBusy]=useState(false);
  async function recover(){setBusy(true);setError('');try{const r=await core.command<{job_id:string}>('recover_record',{record_id:record.id,...(directory.trim()?{destination_dir:directory.trim()}:{})});await onJob(r.job_id);}catch(e){setError(errorText(e));}finally{setBusy(false);}}
  return <div className="notice warning"><div><b>此记录尚未确认保存完成</b><p>恢复会校验已提交数据并生成新版本，原异常记录保留。可以改选有足够空间的目录。</p><label>恢复目录（留空使用当前位置）<input value={directory} onChange={e=>setDirectory(e.target.value)}/></label><div className="actions"><button type="button" aria-busy={busy} disabled={busy} onClick={()=>void core.chooseDirectory().then(p=>{if(p)setDirectory(p);}).catch(e=>setError(errorText(e)))}>选择恢复目录</button><button type="button" aria-busy={busy} disabled={busy} onClick={()=>void recover()}>校验并恢复已存数据</button><button type="button" aria-busy={busy} disabled={busy} onClick={()=>{setBusy(true);void core.command('preserve_recovery',{record_id:record.id}).then(onPreserved).catch(e=>setError(errorText(e))).finally(()=>setBusy(false));}}>保留异常记录，稍后恢复</button></div>{error&&<p role="alert">{error}</p>}</div></div>;
}
