import {useEffect,useRef,useState} from 'react';
import type {CoreBridge} from './bridge';
import {AttachmentPanel} from './AttachmentPanel';
import {errorText} from './bridge';
import type {RecordInfo,Session} from './protocol';
import type {TimeRange} from './workspace-model';

interface AttachmentSummary {enabled:boolean;config?:{screenshots:string;logs:string};counts?:Record<string,number>;files?:{kind:string}[];events?:{code:string;reason:string}[]}
export function EvidenceDock({core,record,liveSession,origin,range,onRange,onError,tab,setTab}:{core:CoreBridge;record?:RecordInfo;liveSession?:Session|null;origin:string;range?:TimeRange;onRange:(range:TimeRange)=>void;onError:(text:string)=>void;tab:string|null;setTab:(tab:string|null)=>void}){
 const [listing,setListing]=useState<AttachmentSummary|null>(null);
 const id=record?.id??liveSession?.id;const errorRef=useRef(onError);errorRef.current=onError;
 const config=liveSession?.attachment_config??record?.attachment_config;
 useEffect(()=>{setListing(null);},[id]);
 useEffect(()=>{
  if(!id||(config?.screenshots==='off'&&config.logs==='off'))return;
  let alive=true,loading=false;
  const load=async()=>{if(loading)return;loading=true;try{const result=await core.command<AttachmentSummary>('list_attachments',{record_id:id,limit:50});if(alive)setListing(result);}catch(e){if(alive)errorRef.current(errorText(e));}finally{loading=false;}};
  void load();const timer=liveSession?setInterval(()=>void load(),3000):undefined;
  return()=>{alive=false;if(timer)clearInterval(timer);};
 },[core,id,!!liveSession,config?.screenshots,config?.logs]);
 const count=(kind:string)=>listing?.counts?.[kind]??listing?.files?.filter(f=>f.kind===kind).length??0;
 const shots=count('screenshot'),logs=count('device_log');
 const modes=listing?.config??config;
 const shotsVisible=shots>0||!!liveSession&&!!modes?.screenshots&&modes.screenshots!=='off';
 const logsVisible=logs>0||!!liveSession&&!!modes?.logs&&modes.logs!=='off';
 const tabs=[...(shotsVisible?[['shots',`截图${shots?` · ${shots}`:''}`]]:[]),...(logsVisible?[['logs','设备日志']]:[])];
 const current=tabs.some(([key])=>key===tab)?tab:null;
 if(!tabs.length)return null;
 return <section className={`evidence-dock surface-card top-lit-frame ${current?'expanded':''}`} aria-label="采集附件">
  <div className="dock-tabs">{tabs.map(([key,label])=><button type="button" key={key} aria-expanded={current===key} onClick={()=>setTab(current===key?null:key)}>{label}</button>)}{current&&<button type="button" className="dock-toggle" onClick={()=>setTab(null)}>收起</button>}</div>
  {current&&<div className="dock-body">
   {(current==='shots'||current==='logs')&&<AttachmentPanel core={core} recordId={id} tab={current} live={!!liveSession} origin={origin} range={range} onRange={onRange} onError={onError}/>}
  </div>}
 </section>;
}
