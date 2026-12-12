import {useEffect,useRef,useState} from 'react';
import type {CSSProperties} from 'react';
import {createPortal} from 'react-dom';
import {FloatingPanel} from './FloatingPanel';
import type {TimeRange} from './workspace-model';
import {rangeText} from './workspace-model';
import {errorText} from './bridge';
import {labelColors,safeLabelColor} from './labels';
import type {SceneLabel} from './labels';
import './labels.css';

export function LabelTrack({items,range,onEdit,onSelect,title='Label'}:{items:SceneLabel[];range:TimeRange;onEdit?:(label:SceneLabel)=>void;onSelect?:(range:TimeRange)=>void;title?:string}){
 if(!items.length)return null;
 const visible=items.filter(m=>m.interval.to_ms>=range.from_ms&&m.interval.from_ms<=range.to_ms);
 return <div className="label-track-group">
  <div className="label-track-heading"><strong>{title}</strong><span>{onEdit?'点击标签修改名称和颜色':items.length?'时间段标签':'尚未标记'}</span>{items.length>0&&<FloatingPanel label={`${title} 列表`} trigger={<><span className="sr-only">全部标签 · {items.length}</span><span aria-hidden="true">{title.replace(" · Label","")} {items.length}</span></>} className="label-list-panel"><ul className="label-list">{items.map(m=><li key={m.id}><span className="label-swatch" style={{background:m.color}}/>{onEdit?<button className="label-name-button" onClick={()=>onEdit(m)}>{m.name}</button>:<span className="label-list-name">{m.name}</span>}<small>{rangeText(m.interval)}{m.active?' · 进行中':''}</small>{onSelect&&<button disabled={m.interval.to_ms<=m.interval.from_ms} onClick={()=>onSelect(m.interval)}>查看统计</button>}</li>)}</ul></FloatingPanel>}</div>
  <div className="label-track" aria-label={`${title} 时间段`}>
   {!items.length&&<span className="label-unmarked">未标记</span>}
   {visible.map(m=>{const left=100*Math.max(0,m.interval.from_ms-range.from_ms)/Math.max(1,range.to_ms-range.from_ms);const right=100*Math.min(range.to_ms-range.from_ms,m.interval.to_ms-range.from_ms)/Math.max(1,range.to_ms-range.from_ms);const style={left:`${left}%`,width:`${Math.max(0,right-left)}%`,'--label-color':m.color} as CSSProperties;const content=<><span>{m.name}</span>{m.active&&<i aria-label="进行中"/>}</>;const tooltip=`${m.name} · ${rangeText(m.interval)}${m.active?' · 进行中':''}`;return onEdit?<button key={m.id} className="label-segment" style={style} title={tooltip} aria-label={`编辑 Label ${m.name}`} onClick={()=>onEdit(m)}>{content}</button>:<span key={m.id} className="label-segment" style={style} title={tooltip}>{content}</span>;})}
  </div>
 </div>;
}

export function LabelEditor({label,onSave,onClose}:{label:SceneLabel;onSave:(name:string,color:string)=>Promise<void>;onClose:()=>void}){
 const dialog=useRef<HTMLDialogElement>(null);const pendingRef=useRef(false);
 const [name,setName]=useState(label.name),[color,setColor]=useState(safeLabelColor(label.color)),[pending,setPending]=useState(false),[error,setError]=useState('');
 useEffect(()=>{dialog.current?.showModal();},[]);
 const close=()=>{if(!pendingRef.current)onClose();};
 return createPortal(<dialog ref={dialog} className="scene-conditions-dialog label-editor" aria-labelledby="label-editor-title" onCancel={e=>{e.preventDefault();close();}}><form onSubmit={e=>{e.preventDefault();if(pendingRef.current||!name.trim())return;pendingRef.current=true;setPending(true);setError('');void onSave(name.trim(),color).then(onClose).catch(e=>setError(errorText(e))).finally(()=>{pendingRef.current=false;setPending(false);});}}>
  <header><h2 id="label-editor-title">编辑 Label</h2><button type="button" disabled={pending} onClick={close}>关闭</button></header>
  <div className="scene-conditions-body"><label>标签名称<input autoFocus value={name} disabled={pending} onChange={e=>setName(e.target.value)} maxLength={50} required/></label><fieldset disabled={pending}><legend>标签颜色</legend><div className="label-palette">{labelColors.map(value=><button key={value} type="button" aria-label={`颜色 ${value}`} aria-pressed={color.toUpperCase()===value} style={{'--label-color':value} as CSSProperties} onClick={()=>setColor(value)}>{color.toUpperCase()===value?'✓':''}</button>)}<label className="label-custom-color">自定义<input type="color" aria-label="自定义标签颜色" value={color} onChange={e=>setColor(e.target.value)}/></label></div></fieldset><div className="label-preview" style={{'--label-color':color} as CSSProperties}>{name.trim()||'Label'}</div>{error&&<p role="alert">{error}</p>}</div>
  <footer><button type="button" disabled={pending} onClick={close}>取消</button><button type="submit" className="primary" disabled={pending||!name.trim()}>{pending?'正在保存…':'保存'}</button></footer>
 </form></dialog>,document.body);
}
