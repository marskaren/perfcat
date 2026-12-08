import type {FrameTarget} from './protocol';
import './window-selection.css';

export function WindowSelection({target,disabled,onSelect}:{target?:FrameTarget;disabled:boolean;onSelect:(name:string)=>void}) {
 if(!target)return null;
 const eligible=target.candidates.filter(candidate=>candidate.eligible);
 const selected=target.selected_layer;
 return <div className="window-selection">
  <label>采集窗口<select aria-label="采集窗口" value={selected} disabled={disabled} onChange={event=>onSelect(event.target.value)}>
   <option value="">自动选择（优先游戏渲染层）</option>
   {selected&&!eligible.some(candidate=>candidate.layer_name===selected)&&<option value={selected} disabled>{selected} · 当前不可用</option>}
   {eligible.map(candidate=><option key={candidate.layer_name} value={candidate.layer_name}>{candidate.layer_name}</option>)}
  </select></label>
  {target.mode==='automatic'&&!target.active_layer&&eligible.length>1&&<p role="status">无法唯一确定采集窗口，请手动选择。</p>}
  {selected&&<p className="subtle">已锁定此窗口实例。窗口销毁或重建后，帧指标记为未知，结束测试后重新选择。</p>}
  {!selected&&target.active_layer&&<p className="subtle" title={target.active_layer}>自动选中：{target.active_layer}</p>}
  {target.active_layer&&target.reason&&<p className="subtle">{target.reason}</p>}
  <details><summary>窗口验证结果（{eligible.length} / {target.candidates.length} 可选）</summary>
   {target.candidates.length>0&&target.reason&&<p className="subtle">{target.reason}</p>}
   {target.candidates.length?target.candidates.map(candidate=><p key={candidate.layer_name}><span className="window-raw-name">{candidate.layer_name}</span><small>{candidate.eligible?'可选':candidate.reason}</small></p>):<p className="subtle">{target.reason||'检查能力后显示窗口候选。'}</p>}
  </details>
 </div>;
}
