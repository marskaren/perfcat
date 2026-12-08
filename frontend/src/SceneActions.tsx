import {useEffect,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import type {CoreBridge} from './bridge';
import {errorText} from './bridge';
import type {RecordInfo} from './protocol';
import './scene-conditions.css';

export interface Conditions {target_fps:number|null;update_expectation:string;graphics_preset?:string}
export function ConditionFields({value,onChange}:{value:Conditions;onChange:(value:Conditions)=>void}){
  return <div className="details-form"><label>本段目标帧率<input type="number" min={1} max={480} placeholder="未知" value={value.target_fps??''} onChange={e=>onChange({...value,target_fps:e.target.value?Number(e.target.value):null})}/></label><label>本段更新预期<select value={value.update_expectation} onChange={e=>onChange({...value,update_expectation:e.target.value})}><option value="unknown">未知</option><option value="continuous">持续更新</option><option value="on_demand">按需更新 / 静止画面</option></select></label><label>本段画质（手动声明）<input value={value.graphics_preset??''} placeholder="未知" onChange={e=>onChange({...value,graphics_preset:e.target.value})}/></label></div>;
}
export function SceneConditions({enabled,value,onApply}:{enabled:boolean;value:Conditions;onApply:(enabled:boolean,value:Conditions)=>void}){
  const dialog=useRef<HTMLDialogElement>(null);
  const [open,setOpen]=useState(false),[draftEnabled,setDraftEnabled]=useState(enabled),[draft,setDraft]=useState(value);
  useEffect(()=>{if(open)dialog.current?.showModal();},[open]);
  const close=()=>{dialog.current?.close();setOpen(false);};
  return <><button type="button" aria-haspopup="dialog" aria-expanded={open} onClick={()=>{setDraftEnabled(enabled);setDraft({...value});setOpen(true);}}>场景条件{enabled?' · 已配置':''}</button>{open&&createPortal(<dialog ref={dialog} className="scene-conditions-dialog" aria-labelledby="scene-conditions-title" aria-describedby="scene-conditions-description" onCancel={e=>{e.preventDefault();close();}} onClose={()=>setOpen(false)} onClick={e=>{if(e.target===e.currentTarget){const box=e.currentTarget.getBoundingClientRect();if(e.clientX<box.left||e.clientX>box.right||e.clientY<box.top||e.clientY>box.bottom)close();}}}>
    <form onSubmit={e=>{e.preventDefault();onApply(draftEnabled,draft);close();}}>
      <header><h2 id="scene-conditions-title">场景条件</h2><button type="button" aria-label="关闭场景条件" onClick={close}>关闭</button></header>
      <div className="scene-conditions-body"><p id="scene-conditions-description">保存后，在下一次点击“标点”时生效。这里填写的条件不会修改游戏设置。</p>
        <label className="scene-conditions-toggle"><input type="checkbox" autoFocus checked={draftEnabled} onChange={e=>setDraftEnabled(e.target.checked)}/>本次切换同时修改条件</label>
        <p className="scene-conditions-hint">不勾选时，新 Label 沿用上一段条件。</p>
        <fieldset disabled={!draftEnabled}><legend>下一段测试条件</legend><ConditionFields value={draft} onChange={setDraft}/></fieldset>
      </div>
      <footer><button type="button" onClick={close}>取消</button><button type="submit" className="primary">保存条件</button></footer>
    </form>
  </dialog>,document.body)}</>;
}
export function RecoverRecord({core,record,onJob,onPreserved}:{core:CoreBridge;record:RecordInfo;onJob:(id:string)=>Promise<void>;onPreserved:()=>Promise<void>}){
  const [directory,setDirectory]=useState(''),[error,setError]=useState(''),[busy,setBusy]=useState(false);
  async function recover(){setBusy(true);setError('');try{const r=await core.command<{job_id:string}>('recover_record',{record_id:record.id,...(directory.trim()?{destination_dir:directory.trim()}:{})});await onJob(r.job_id);}catch(e){setError(errorText(e));}finally{setBusy(false);}}
  return <div className="notice warning"><div><b>此记录尚未确认保存完成</b><p>恢复会校验已提交数据并生成新版本，原异常记录保留。可以改选有足够空间的目录。</p><label>恢复目录（留空使用当前位置）<input value={directory} onChange={e=>setDirectory(e.target.value)}/></label><div className="actions"><button disabled={busy} onClick={()=>void core.chooseDirectory().then(p=>{if(p)setDirectory(p);}).catch(e=>setError(errorText(e)))}>选择恢复目录</button><button disabled={busy} onClick={()=>void recover()}>校验并恢复已存数据</button><button disabled={busy} onClick={()=>{setBusy(true);void core.command('preserve_recovery',{record_id:record.id}).then(onPreserved).catch(e=>setError(errorText(e))).finally(()=>setBusy(false));}}>保留异常记录，稍后恢复</button></div>{error&&<p role="alert">{error}</p>}</div></div>;
}
