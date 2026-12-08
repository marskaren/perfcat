import {parsePackage} from './package.js';
/* global PerfCatAnalysis */
let kernel;
const generations=[0,0];
const stringArg=(text,action)=>{
  const ptr=kernel._malloc(kernel.lengthBytesUTF8(text)+1);
  if(!ptr)throw new Error('分析内存不足');
  try {kernel.stringToUTF8(text,ptr,kernel.lengthBytesUTF8(text)+1);return action(ptr);}
  finally {kernel._free(ptr);}
};
const result=()=>JSON.parse(kernel.UTF8ToString(kernel._ra_result()));
const checked=ok=>{if(!ok){const error=result();throw Object.assign(new Error(error.message),{code:error.error});}};
self.onmessage=async ({data})=>{
  const {id,type,slot=0}=data;
  try {
    if(type==='init'){
      kernel=await PerfCatAnalysis({wasmBinary:new Uint8Array(data.wasm)});
      postMessage({id,type:'ready'});return;
    }
    if(type==='load'){
      const loaded=await parsePackage(new Uint8Array(data.bytes));
      if(loaded.schema==='report-columns-v1'){
        try{
          checked(stringArg(JSON.stringify(loaded.metadata),meta=>stringArg(JSON.stringify(loaded.counts),counts=>kernel._ra_dataset_open(meta,counts))));
          for(const[index,column]of loaded.columns.entries()){
            const pointer=kernel._ra_dataset_column(index);
            if(column.length&&!pointer)throw new Error('无法分配分析列');
            kernel.HEAPU8.set(column,pointer);
          }
          checked(kernel._ra_dataset_seal());checked(kernel._ra_dataset_commit(slot));
        }catch(error){kernel._ra_close(2);throw error;}
        postMessage({id,type:'loaded',slot,metadata:loaded.metadata,fingerprint:loaded.fingerprint});return;
      }
      checked(stringArg(JSON.stringify(loaded.metadata),ptr=>kernel._ra_open(slot,ptr,loaded.count)));
      for(const [index,column] of loaded.columns.entries()){
        const pointer=kernel._ra_column(slot,index);
        if(loaded.count&&!pointer)throw new Error('无法分配分析列');
        kernel.HEAPU8.set(column,pointer);
      }
      checked(kernel._ra_seal(slot));
      postMessage({id,type:'loaded',slot,metadata:loaded.metadata,fingerprint:loaded.fingerprint});return;
    }
    if(type==='cancel'){
      ++generations[slot];checked(kernel._ra_cancel(slot));postMessage({id,type:'cancelled'});return;
    }
    if(type==='analyze'){
      const generation=++generations[slot];
      checked(stringArg(JSON.stringify(data.selection),ptr=>kernel._ra_begin(slot,ptr)));
      while(generation===generations[slot]){
        const state=kernel._ra_step(slot,4096);
        if(state===-1)checked(false);
        if(state===1){postMessage({id,type:'result',slot,result:result()});return;}
        await new Promise(resolve=>setTimeout(resolve,0));
      }
      postMessage({id,type:'cancelled'});return;
    }
    throw new Error('不支持的操作');
  }catch(error){postMessage({id,type:'error',error:error.code||'report_input',message:error.message});}
};
