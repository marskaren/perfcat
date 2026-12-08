// M0 technical route harness. It is not installed into the production exporter.
const decode=id=>Uint8Array.from(atob(document.getElementById(id).textContent.trim()),c=>c.charCodeAt(0));
const workerURL=URL.createObjectURL(new Blob([decode('worker')],{type:'text/javascript'}));
const worker=new Worker(workerURL);
URL.revokeObjectURL(workerURL);
let sequence=0;
const pending=new Map();
worker.onmessage=({data})=>{
  const entry=pending.get(data.id);if(!entry)return;
  pending.delete(data.id);
  if(data.type==='error')entry.reject(Object.assign(new Error(data.message),{code:data.error}));
  else entry.resolve(data);
};
worker.onerror=event=>{
  document.getElementById('status').textContent=event.message;
  for(const entry of pending.values())entry.reject(new Error(event.message));pending.clear();
};
const call=(type,data={},transfer=[])=>new Promise((resolve,reject)=>{
  const id=++sequence;pending.set(id,{resolve,reject});worker.postMessage({type,id,...data},transfer);
});
let metadata,completed;
async function select(mode,ids=[],unlabeled=false){
  document.getElementById('status').textContent='正在计算…';
  document.getElementById('png').disabled=true;
  const reply=await call('analyze',{slot:0,selection:{selection_version:1,record_ref:metadata.record_ref,mode,label_ids:ids,include_unlabeled:unlabeled}});
  completed=reply.result;
  document.getElementById('status').textContent='计算完成';
  document.getElementById('result').textContent=JSON.stringify(completed,null,2);
  document.getElementById('cpu').textContent=completed.metrics.app_cpu.mean===null?'—':completed.metrics.app_cpu.mean.toFixed(2)+'%';
  document.getElementById('png').disabled=false;
  return completed;
}
document.getElementById('all').onclick=()=>select('all');
document.getElementById('labels').onclick=()=>select('labels',['L22','L23','L24']);
document.getElementById('clear').onclick=()=>select('labels');
document.getElementById('png').onclick=async()=>{
  const snapshot=structuredClone(completed);
  const canvas=document.createElement('canvas');canvas.width=1440;canvas.height=600;
  const context=canvas.getContext('2d');context.fillStyle='#f5f7fa';context.fillRect(0,0,1440,600);
  context.fillStyle='#23384c';context.font='bold 34px "Microsoft YaHei", sans-serif';
  context.fillText('PerfCat · 离线分析验收（测试数据）',48,76);
  context.font='24px "Microsoft YaHei", sans-serif';
  context.fillText('已选场景：'+snapshot.labels.map(l=>l.name).join(' / '),48,142);
  context.fillText('主进程 CPU：'+(snapshot.metrics.app_cpu.mean===null?'无有效数据':snapshot.metrics.app_cpu.mean.toFixed(2)+'%'),48,208);
  context.fillText('统计时长：'+(Number(BigInt(snapshot.duration_ns)/1000000n)/1000)+' 秒',48,264);
  context.font='18px Consolas, monospace';context.fillText(snapshot.selection_hash,48,330);
  context.font='20px "Microsoft YaHei", sans-serif';context.fillText('原生与网页共享统计模块 · 仅用于 M0 路线验证',48,430);
  const blob=await new Promise(resolve=>canvas.toBlob(resolve,'image/png'));
  if(!blob)throw new Error('图片生成失败');
  const url=URL.createObjectURL(blob),a=document.createElement('a');a.href=url;a.download='M0-中文分析.png';a.click();
  setTimeout(()=>URL.revokeObjectURL(url),1000);
};
window.reportHarness={call,select,get completed(){return completed;}};
(async()=>{
  const wasm=decode('wasm').buffer;await call('init',{wasm},[wasm]);
  const bytes=decode('package').buffer;
  const loaded=await call('load',{slot:0,bytes},[bytes]);metadata=loaded.metadata;
  const second=decode('package-b').buffer;await call('load',{slot:1,bytes:second},[second]);
  document.getElementById('sources').textContent='已载入两份本地报告数据；关闭 PerfCat、断网可计算';
  await select('all');window.reportReady=true;
})().catch(error=>{document.getElementById('status').textContent=error.message;window.reportError=error.message;});
