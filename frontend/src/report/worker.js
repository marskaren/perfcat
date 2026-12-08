import {parsePackage} from './package.js';
/* global PerfCatAnalysis */
let kernel,busy=false;
const slots=[null,null],generation=[0,0],queue=[],cache=new Map(),projectionCache=new Map();
// MessageChannel yields to pending cancellation/input without the nested
// setTimeout 4ms clamp, which otherwise dominates small analysis batches.
const turn=new MessageChannel(),turns=[];turn.port1.onmessage=()=>turns.shift()?.();
const tick=()=>new Promise(resolve=>{turns.push(resolve);turn.port2.postMessage(0);});
const result=()=>JSON.parse(kernel.UTF8ToString(kernel._ra_result()));
const check=ok=>{if(!ok){const e=result();throw Object.assign(new Error(e.message),{code:e.error});}};
const arg=(text,fn)=>{const size=kernel.lengthBytesUTF8(text)+1,p=kernel._malloc(size);if(!p)throw new Error('分析内存不足');try{kernel.stringToUTF8(text,p,size);return fn(p);}finally{kernel._free(p);}};
const fail=(id,error)=>postMessage({id,type:'error',error:error.code||'report_input',message:error.message});
function key(slot,selection){return JSON.stringify([slots[slot]?.fingerprint,selection.selection_version,selection.record_ref,selection.mode,[...new Set(selection.label_ids||[])].sort(),!!selection.include_unlabeled]);}
async function analyze(slot,selection,version,columns){
  const identity=key(slot,selection);if(cache.has(identity))return cache.get(identity);
  if(columns)check(arg(JSON.stringify(selection),s=>arg(JSON.stringify(columns),c=>kernel._ra_row_begin(slot,s,c))));
  else check(arg(JSON.stringify(selection),p=>kernel._ra_begin(slot,p)));
  for(;;){
    if(version!==null&&version!==generation[slot])throw Object.assign(new Error('已由新选择替代'),{code:'superseded'});
    const state=kernel._ra_step(slot,4096);if(state<0)check(false);
    if(state===1){const completed=result();if(!columns){while(cache.size>=256)cache.delete(cache.keys().next().value);cache.set(identity,completed);}return completed;}
    await tick();
  }
}
async function project(slot,selection,options,version){
  const identity=key(slot,selection)+'|'+JSON.stringify(options||{});if(projectionCache.has(identity)){const value=projectionCache.get(identity);projectionCache.delete(identity);projectionCache.set(identity,value);return value;}
  check(arg(JSON.stringify(selection),s=>arg(JSON.stringify(options||{}),o=>kernel._ra_project_begin(slot,s,o))));
  for(;;){
    if(version!==generation[slot])throw Object.assign(new Error('已由新选择替代'),{code:'superseded'});
    const state=kernel._ra_project_step(slot,4096);if(state<0)check(false);
    if(state===1){const completed=result();while(projectionCache.size>=4)projectionCache.delete(projectionCache.keys().next().value);projectionCache.set(identity,completed);return completed;}await tick();
  }
}
async function execute(job){
  const {id,type,slot=0,version}=job;
  if(type==='init'){
    kernel=await PerfCatAnalysis({wasmBinary:new Uint8Array(job.wasm)});postMessage({id,type:'ready'});return;
  }
  if(type==='compare'){
    check(arg(JSON.stringify(job.a),a=>arg(JSON.stringify(job.b),b=>arg(JSON.stringify(job.options||{}),o=>kernel._ra_compare(a,b,o)))));
    postMessage({id,type:'comparison',comparison:result()});return;
  }
  if(type==='memory'){postMessage({id,type:'memory',wasm_bytes:kernel.HEAPU8.byteLength,result_cache:cache.size,projection_cache:projectionCache.size});return;}
  if(type==='load'){
    const started=performance.now(),progress=stage=>postMessage({id,type:'progress',stage,elapsed:performance.now()-started});progress('decode');
    const checkLoad=()=>{if(version!==generation[slot])throw Object.assign(new Error('载入已取消'),{code:'superseded'});};
    let bytes;
    if(job.encoded){
      const encoded=job.encoded;if(encoded.length%4||encoded.length>358000000)throw new Error('嵌入分析数据超过预算或编码无效');
      bytes=new Uint8Array(encoded.length/4*3-(encoded.endsWith('==')?2:encoded.endsWith('=')?1:0));let offset=0;
      for(let start=0;start<encoded.length;start+=1048576){checkLoad();const part=atob(encoded.slice(start,start+1048576));for(let i=0;i<part.length;i++)bytes[offset++]=part.charCodeAt(i);await tick();}job.encoded=null;
    }else bytes=new Uint8Array(job.bytes);
    try{
      // Inflate each validated block directly into the staging dataset. This
      // avoids a second expanded copy and its GC-delayed lifetime at 3.5M frames.
      progress('inflate');let duplicate=-1;
      const loaded=await parsePackage(bytes,{check:checkLoad,prepare:descriptor=>{
        if(descriptor.schema!=='report-columns-v1')throw new Error('此报告数据仅供早期路线验证，请从原记录重新导出完整分析包');
        duplicate=slots.findIndex(s=>s?.fingerprint===descriptor.fingerprint);if(duplicate>=0)return false;
        progress('allocate');check(arg(JSON.stringify(descriptor.metadata),m=>arg(JSON.stringify(descriptor.counts),c=>kernel._ra_dataset_open(m,c))));
        return(index,length)=>{const p=kernel._ra_dataset_column(index);if(length&&!p)throw new Error('分析内存不足');return new Uint8Array(kernel.HEAPU8.buffer,p,length);};
      }});checkLoad();bytes=null;job.bytes=null;
      if(duplicate>=0){postMessage({id,type:'loaded',slot:duplicate,duplicate:true,...slots[duplicate]});return;}
      progress('validate');for(;;){checkLoad();const sealed=kernel._ra_dataset_seal_step();if(sealed<0)check(false);if(sealed===1)break;await tick();}
      progress('analyze');
      // Validate executable analysis of the candidate before replacing either
      // existing source. Bad event JSON must not discard the current report.
      const initial=loaded.metadata.initial_selection||{selection_version:1,record_ref:loaded.metadata.record_ref,mode:'all'};
      check(arg(JSON.stringify(initial),p=>kernel._ra_begin(2,p)));
      let batches=0;
      for(;;){if(version!==generation[slot])throw Object.assign(new Error('载入已取消'),{code:'superseded'});const state=kernel._ra_step(2,4096);if(state<0)check(false);if(state===1)break;if(++batches%128===0)progress(`analyze_batch_${batches}`);await tick();}
      const initialResult=result();check(kernel._ra_dataset_commit(slot));
      progress('committed');
      slots[slot]={metadata:loaded.metadata,fingerprint:loaded.fingerprint};cache.set(key(slot,initial),initialResult);
      postMessage({id,type:'loaded',slot,...slots[slot],initialResult});
    }catch(error){kernel._ra_close(2);throw error;}
    return;
  }
  if(!slots[slot])throw new Error('请先载入报告数据');
  if(!job.frozen&&version!==generation[slot])throw Object.assign(new Error('已由新选择替代'),{code:'superseded'});
  if(job.fingerprint&&slots[slot].fingerprint!==job.fingerprint)throw new Error('导出来源已替换，请重新开始导出');
  if(type==='analyze'){
    const completed=await analyze(slot,job.selection,version);
    const projection=await project(slot,job.selection,job.options,version);
    postMessage({id,type:'result',slot,result:completed,projection});return;
  }
  if(type==='project'){
    postMessage({id,type:'projection',slot,projection:await project(slot,job.selection,job.options,version)});return;
  }
  if(type==='rows'){
    const rows=[];
    for(const selection of job.selections){const completed=await analyze(slot,selection,job.frozen?null:version,job.columns);
      // Formatting exports only need the requested cells. Preserve Core values
      // verbatim, without cloning all quality/detail structures for every row.
      if(job.columns){const metrics={};for(const[id,stat]of job.columns){metrics[id]??={};metrics[id][stat]=completed.summary.metrics[id]?.[stat]??null;}rows.push({duration_ns:completed.duration_ns,selection_hash:completed.selection_hash,labels:completed.labels,summary:{metrics}});}else rows.push(completed);await tick();}
    postMessage({id,type:'rows',slot,rows});return;
  }
  throw new Error('不支持的报告操作');
}
async function pump(){
  if(busy)return;busy=true;
  try{while(queue.length){const job=queue.shift();try{await execute(job);}catch(error){fail(job.id,error);}}}
  finally{busy=false;}
}
self.onmessage=({data})=>{
  const slot=data.slot??0;
  if(!Number.isInteger(slot)||slot<0||slot>1){fail(data.id,new Error('无效记录侧'));return;}
  if(data.type==='cancel'){++generation[slot];postMessage({id:data.id,type:'cancelled'});return;}
  if(['load','analyze','project'].includes(data.type))++generation[slot];
  const job={...data,version:generation[slot]};
  if(data.type==='rows')queue.push(job);else queue.unshift(job);
  pump();
};
