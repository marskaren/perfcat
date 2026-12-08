// Data-only exchange format. Code is supplied by the report, never by a package.
export const FORMAT = 'perfcat-report-analysis-v1';
export const LIMITS = Object.freeze({header: 1024*1024, compressed: 256*1024*1024, expanded: 512*1024*1024, facts: 7000000});
const magic = 'PCARv1\r\n';
const widths = [8,8,8,8,8,4,4];
const hex = bytes => [...new Uint8Array(bytes)].map(n => n.toString(16).padStart(2,'0')).join('');
export async function digest(bytes) { return hex(await crypto.subtle.digest('SHA-256', bytes)); }
async function inflate(bytes, expected,check,target) {
  const reader = new Blob([bytes]).stream().pipeThrough(new DecompressionStream('deflate')).getReader();
  const output = target??new Uint8Array(expected);
  if(output.length!==expected)throw new Error('分析列目标长度不一致');
  let position = 0;
  try {
    while (true) {
      const {done,value} = await reader.read();
      check();
      if (done) break;
      if (position+value.length > expected) throw new Error('展开长度超出声明或预算');
      output.set(value,position);position+=value.length;
    }
    if (position !== expected) throw new Error('展开长度与声明不一致');
    return output;
  } finally { await reader.cancel().catch(()=>{}); }
}
export async function parsePackage(bytes,{check=()=>{},prepare}={}) {
  if (!(bytes instanceof Uint8Array) || bytes.length<12 || bytes.length>LIMITS.compressed+LIMITS.header+12) throw new Error('报告数据长度超出预算');
  if (new TextDecoder().decode(bytes.subarray(0,8)) !== magic) throw new Error('请选择 analysis.pcr；旧静态 HTML 需从原记录重新导出');
  const headerLength=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength).getUint32(8,true);
  if (headerLength>LIMITS.header || 12+headerLength>bytes.length) throw new Error('数据包头长度无效');
  const header=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(bytes.subarray(12,12+headerLength)));
  if (header.format!==FORMAT || header.codec!=='deflate' || !['resource-columns-v1','report-columns-v1'].includes(header.schema)) throw new Error('不支持的数据包版本或数据列');
  let expected;
  if(header.schema==='resource-columns-v1'){
    if(!Number.isSafeInteger(header.count)||header.count<0||header.count>LIMITS.facts)throw new Error('无效事实数量');
    expected=widths.map(width=>header.count*width);
  }else{
    const counts=header.counts;
    if(!counts||['frames','events','event_bytes','presentations'].some(key=>!Number.isSafeInteger(counts[key])||counts[key]<0)||counts.frames>3500000||counts.events>1000000||counts.presentations>7000000)throw new Error('无效分析事实数量');
    expected=[...Array(7).fill(counts.frames*8),...Array(3).fill(counts.frames*4),(counts.events+1)*4,counts.event_bytes,counts.presentations*8];
  }
  if(!Array.isArray(header.blocks)||header.blocks.length!==expected.length)throw new Error('无效块目录');
  let expanded=0,compressed=0;
  for (const [index,block] of header.blocks.entries()) {
    if (block.column!==index || !Number.isSafeInteger(block.bytes)||block.bytes<0 || block.expanded!==expected[index] || !/^[a-f0-9]{64}$/.test(block.sha256)) throw new Error('无效块描述');
    if(Object.hasOwn(block,'alias_of')){const source=header.blocks[block.alias_of];if(!Number.isInteger(block.alias_of)||block.alias_of<0||block.alias_of>=index||block.bytes!==0||!source||source.expanded!==block.expanded||source.sha256!==block.sha256)throw new Error('无效的重复列引用');}
    expanded+=block.expanded;compressed+=block.bytes;
  }
  if (expanded>LIMITS.expanded||compressed>LIMITS.compressed||12+headerLength+compressed!==bytes.length) throw new Error('数据包预算或总长度不一致');
  if (header.metadata?.format!==FORMAT) throw new Error('元数据格式不一致');
  const metadataText=header.metadata_json??JSON.stringify(header.metadata);
  if(typeof metadataText!=='string'||JSON.stringify(JSON.parse(metadataText))!==JSON.stringify(header.metadata))throw new Error('元数据表示不一致');
  if (header.metadata_sha256!==await digest(new TextEncoder().encode(metadataText))) throw new Error('元数据摘要不一致');
  const descriptor={metadata:header.metadata,count:header.count,counts:header.counts,schema:header.schema,fingerprint:await digest(bytes)};
  check();const target=prepare?.(descriptor);
  // An already-validated identical package can reuse its frozen dataset.
  if(target===false)return {...descriptor,columns:[]};
  let position=12+headerLength;
  const columns=[];
  for (const block of header.blocks) {
    check();let raw;
    if(Object.hasOwn(block,'alias_of')){const source=target?target(block.alias_of,block.expanded):columns[block.alias_of];raw=target?target(block.column,block.expanded):new Uint8Array(block.expanded);raw.set(source);}
    else raw=await inflate(bytes.subarray(position,position+block.bytes),block.expanded,check,target?.(block.column,block.expanded));
    if (await digest(raw)!==block.sha256) throw new Error('数据块摘要不一致');
    if(!target)columns.push(raw);position+=block.bytes;
  }
  return {...descriptor,columns};
}
