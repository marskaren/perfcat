import {useState} from 'react';
import type {CoreBridge} from './bridge';
import {errorText} from './bridge';
export function SaveDirectory({core,disabled,current}:{core:CoreBridge;disabled:boolean;current?:string}){
  const [path,setPath]=useState(''),[error,setError]=useState(''),[message,setMessage]=useState(''),[busy,setBusy]=useState(false);
  async function apply(){setBusy(true);setError('');setMessage('');try{await core.command('set_save_directory',{path:path.trim()});setMessage('新测试将保存到此目录；已有记录保持原位置。');}catch(e){setError(errorText(e));}finally{setBusy(false);}}
  return <section className="panel"><h3>新测试保存位置</h3><p className="data-path">{current||'使用默认本地数据目录'}</p><p className="subtle">已有记录可在结果页单独迁移。</p><label>本地目录<input value={path} onChange={e=>setPath(e.target.value)}/></label><div className="actions"><button disabled={disabled||busy} onClick={()=>void core.chooseDirectory().then(p=>{if(p)setPath(p);}).catch(e=>setError(errorText(e)))}>选择保存目录</button><button disabled={disabled||busy||!path.trim()} onClick={()=>void apply()}>校验并用于新测试</button></div>{error&&<p role="alert">{error}</p>}{message&&<p role="status">{message}</p>}</section>;
}
