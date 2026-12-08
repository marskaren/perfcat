export function embedded(id){const text=document.getElementById(id)?.textContent.trim();return text?Uint8Array.from(atob(text),c=>c.charCodeAt(0)):null;}
export class ReportClient{
  constructor(){
    const url=URL.createObjectURL(new Blob([embedded('report-worker')],{type:'text/javascript'}));
    this.worker=new Worker(url);URL.revokeObjectURL(url);this.next=0;this.pending=new Map();this.trace=[];
    this.worker.onmessage=({data})=>{
      if(data.type==='progress'){this.trace.push(data);if(this.trace.length>200)this.trace.shift();return;}
      const request=this.pending.get(data.id);if(!request)return;this.pending.delete(data.id);
      this.trace.push({id:data.id,type:request.type,elapsed:performance.now()-request.start,selection_hash:data.result?.selection_hash||data.projection?.selection_hash,error:data.error});
      if(this.trace.length>200)this.trace.shift();
      if(data.type==='error')request.reject(Object.assign(new Error(data.message),{code:data.error}));else request.resolve(data);
    };
    this.worker.onerror=event=>{for(const request of this.pending.values())request.reject(new Error(event.message));this.pending.clear();};
  }
  call(type,data={},transfer=[]){return new Promise((resolve,reject)=>{const id=++this.next;this.pending.set(id,{resolve,reject,type,start:performance.now()});this.worker.postMessage({type,id,...data},transfer);});}
  async initialize(){const wasm=embedded('report-wasm').buffer;await this.call('init',{wasm},[wasm]);}
  async load(bytes,slot){const buffer=bytes instanceof ArrayBuffer?bytes:bytes.buffer.slice(bytes.byteOffset,bytes.byteOffset+bytes.byteLength);return this.call('load',{slot,bytes:buffer},[buffer]);}
  async loadEmbedded(id,slot){const node=document.getElementById(id),encoded=node?.textContent;if(!encoded)throw new Error('报告缺少嵌入数据');const pending=this.call('load',{slot,encoded});node.remove();return pending;}
}
