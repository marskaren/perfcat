import {number,seconds,relative,metricTitle,metricHint,filename,sourceDescription} from './format.js';
import {comparisonNotes} from '../comparison-notes';
import {drawChart} from './charts.js';
const yieldChannel=new MessageChannel(),pendingTurns=[];yieldChannel.port1.onmessage=()=>pendingTurns.shift()?.();
const pause=()=>new Promise(resolve=>{pendingTurns.push(resolve);yieldChannel.port2.postMessage(0);});
const encoder=new TextEncoder(),crcTable=Array.from({length:256},(_,n)=>{for(let k=0;k<8;k++)n=n&1?0xedb88320^(n>>>1):n>>>1;return n>>>0;});
async function crc32(bytes,check){let crc=0xffffffff;for(let offset=0;offset<bytes.length;offset+=262144){check();for(let i=offset;i<Math.min(bytes.length,offset+262144);i++)crc=crcTable[(crc^bytes[i])&255]^(crc>>>8);await pause();}return(crc^0xffffffff)>>>0;}
export async function zipFiles(files,check=()=>{}){
  const locals=[],central=[];let offset=0,centralSize=0;
  for(const file of files){const name=encoder.encode(file.name),bytes=new Uint8Array(await file.blob.arrayBuffer()),crc=await crc32(bytes,check),header=new Uint8Array(30+name.length),v=new DataView(header.buffer);
    v.setUint32(0,0x04034b50,true);v.setUint16(4,20,true);v.setUint16(6,0x800,true);v.setUint32(14,crc,true);v.setUint32(18,bytes.length,true);v.setUint32(22,bytes.length,true);v.setUint16(26,name.length,true);header.set(name,30);locals.push(header,bytes);
    const entry=new Uint8Array(46+name.length),e=new DataView(entry.buffer);e.setUint32(0,0x02014b50,true);e.setUint16(4,20,true);e.setUint16(6,20,true);e.setUint16(8,0x800,true);e.setUint32(16,crc,true);e.setUint32(20,bytes.length,true);e.setUint32(24,bytes.length,true);e.setUint16(28,name.length,true);e.setUint32(42,offset,true);entry.set(name,46);central.push(entry);centralSize+=entry.length;offset+=header.length+bytes.length;
  }
  const end=new Uint8Array(22),e=new DataView(end.buffer);e.setUint32(0,0x06054b50,true);e.setUint16(8,files.length,true);e.setUint16(10,files.length,true);e.setUint32(12,centralSize,true);e.setUint32(16,offset,true);return new Blob([...locals,...central,end],{type:'application/zip'});
}
function wrap(ctx,text,width){const lines=[];let line='';for(const char of String(text)){if(char==='\n'){lines.push(line);line='';continue;}if(line&&ctx.measureText(line+char).width>width){lines.push(line);line=char;}else line+=char;}lines.push(line);return lines;}
const blobOf=canvas=>new Promise((resolve,reject)=>canvas.toBlob(blob=>blob?resolve(blob):reject(new Error('图片编码失败，未保存；可降低图片宽度后重试')),'image/png'));
export async function renderReport(model,{width=1600,scope='full',rows=[],check=()=>{},progress=()=>{}}={}){
  if(!Number.isInteger(width)||width<800||width>2400)throw new Error('图片宽度应为800–2400像素');
  width*=2; // Logical layout width, rendered at the specified 2× pixel density.
  const scale=width/1600,margin=48*scale,body=width-margin*2,maxHeight=Math.min(3600*scale,Math.floor(32000000/width),16384),files=[],pages=[];
  const axis=model.mode==='compare'?'stitched':model.axis;
  const full=axis==='stitched'?[0,Math.max(.001,...model.results.map(r=>seconds(r.duration_ns)))]:model.results[0].ranges.length?[relative(model.results[0].ranges[0][0],model.sources[model.sides[0].slot].metadata.record_range[0]),relative(model.results[0].ranges.at(-1)[1],model.sources[model.sides[0].slot].metadata.record_range[0])]:[0,1];
  const domain=scope==='current'&&model.domain?model.domain:full;
  let canvas,ctx,y;
  const font=(size=18,bold=false)=>{ctx.textBaseline='top';ctx.font=`${bold?'600 ':''}${size*scale}px "Segoe UI","Microsoft YaHei",sans-serif`;};
  const text=(value,{size=18,bold=false,tint='#121C33',indent=0}={})=>{font(size,bold);ctx.fillStyle=tint;for(const line of wrap(ctx,value,body-indent)){ctx.fillText(line,margin+indent,y);y+=(size+8)*scale;}};
  async function newPage(){
    if(canvas)await finishPage();check();canvas=document.createElement('canvas');canvas.width=width;canvas.height=Math.floor(maxHeight);ctx=canvas.getContext('2d',{willReadFrequently:true});ctx.fillStyle='#fff';ctx.fillRect(0,0,canvas.width,canvas.height);y=48*scale;
    text('PERFCAT / PERFORMANCE REPORT',{size:17,bold:true,tint:'#2856B9'});text(model.sources[model.sides[0].slot].metadata.title||'Label 分析报告',{size:30,bold:true});text(`第 ${pages.length+1} 页 · ${model.mode==='compare'?'A/B 对比 · B − A':'单记录分析'} · ${scope==='current'?'当前查看范围':'所选全范围'}`,{size:16,tint:'#4F5F79'});
    for(let i=0;i<model.results.length;i++){const r=model.results[i],m=model.sources[model.sides[i].slot].metadata;
      text(`${model.mode==='compare'?i?'B':'A':'来源'}：${sourceDescription(m)} · ${m.record_ref.id} · 修订 ${m.record_ref.sealed_data_revision}/${m.record_ref.analysis_revision}/${m.record_ref.metadata_revision}`,{size:14});
      for(const item of m.record.unavailable_metrics||[])text(`未采集 · ${item.name}：${item.reason}`,{size:14,tint:'#905500'});
      text(`统计范围 ${number(seconds(r.duration_ns))} 秒 · ${r.selection_hash}`,{size:13,tint:'#4F5F79'});
    }
    text(`查看范围 ${number(domain[0])}–${number(domain[1])} 秒 · ${axis==='original'?'原始时间':'所选拼接时间'} · ${model.mode==='compare'?'A 紫色虚线 / B 蓝色实线':'蓝色实线'}`,{size:15});y+=15*scale;
  }
  async function finishPage(){
    check();font(13);ctx.fillStyle='#4F5F79';ctx.fillText(`第 ${pages.length+1} 页 · 空值不等于 0；图像绑定导出启动时已完成的选择`,margin,y+22*scale);
    // Full pages need no second bitmap/readback. Crop only short final pages.
    let output=canvas;const contentHeight=Math.ceil(y+50*scale);
    if(contentHeight<canvas.height*.9){output=document.createElement('canvas');output.width=width;output.height=contentHeight;output.getContext('2d',{willReadFrequently:true}).drawImage(canvas,0,0);}
    const height=output.height,blob=await blobOf(output);pages.push({number:pages.length+1,width,height});files.push({name:`report-${String(pages.length).padStart(3,'0')}.png`,blob});canvas.width=canvas.height=output.width=output.height=1;await pause();
  }
  const room=async height=>{if(y+height*scale>maxHeight-80*scale)await newPage();check();};
  await newPage();
  text('所选范围合计',{size:23,bold:true});
  for(let i=0;i<model.results.length;i++){const r=model.results[i];for(const[id,stat,label]of model.columns){await room(85);const m=r.summary.metrics[id];text(`${model.mode==='compare'?i?'B · ':'A · ':''}${label}：${number(m?.[stat])} ${m?.unit||''}`,{size:19,bold:true});text(metricHint(m,stat),{size:14,tint:'#4F5F79'});}}
  if(model.comparison){
    const notes=comparisonNotes(model.comparison.metrics);
    await room(180);
    text('比较结果 · B − A',{size:23,bold:true});
    if(notes.shared)text('共同限制 · '+notes.shared,{size:13,tint:'#4F5F79'});
    for(const [i,row] of model.comparison.metrics.entries()){await room(120);text(`${metricTitle(row.metric_id,model.results[0].summary)} · A ${number(row.a)} / B ${number(row.b)} / 差 ${number(row.delta)} ${row.unit} / 相对 ${row.relative_delta===null?'—':number(row.relative_delta)+'%'}`,{size:17,bold:true});text(`${{comparable:'可比较',observation:'仅供观察',incompatible:'不可比较'}[row.level]}${notes.individual[i]?' · '+notes.individual[i]:''}`,{size:13,tint:'#4F5F79'});}await room(80);text(model.comparison.notice,{size:14,tint:'#905500'});}
  for(const id of model.metrics){await room(330);text(`${metricTitle(id,model.results[0].summary)} · ${model.results[0].summary.metrics[id]?.unit||(id==='frame_interval'?'ms':'')}`,{size:20,bold:true});const chart=document.createElement('canvas');Object.defineProperty(chart,'clientWidth',{value:body/scale});drawChart(chart,[{points:model.projections[0].series[id]||[],segments:model.projections[0].segments,dashed:!!model.projections[1]},...(model.projections[1]?[{points:model.projections[1].series[id]||[],segments:model.projections[1].segments}]:[])],domain,{axis,height:240,software:true,pixelRatio:scale,theme:'light'});ctx.drawImage(chart,margin,y,body,240*scale);y+=260*scale;chart.width=chart.height=1;await pause();check();}
  text('逐 Label 统计 · 全部所选行',{size:23,bold:true});
  let tablePage=-1;
  for(const row of rows){
    if(model.columns.length>0&&model.columns.length<=8){
      const nameWidth=440*scale,cellWidth=(body-nameWidth)/model.columns.length;
      font(16,true);const names=wrap(ctx,`${row.side} · ${row.label.name}`,nameWidth-16*scale);
      const origin=model.sources[model.sides[row.side==='B'?1:0].slot].metadata.record_range[0];
      const ranges=(row.label.available_ranges||[row.label.range]).map(r=>`${number(relative(r[0],origin))}–${number(relative(r[1],origin))}s`).join(' ∪ ');
      font(13);const metadata=wrap(ctx,`${row.label.id} · ${number(seconds(row.result.duration_ns))} 秒 · 原始 ${ranges}${row.result.labels[0]?.clipped?' · 已裁切':''}`,nameWidth-16*scale);
      const height=Math.max(56,names.length*24+metadata.length*19+10)*scale;
      if(y+height+80*scale>maxHeight-80*scale)await newPage();
      if(tablePage!==pages.length){
        font(15,true);ctx.fillStyle='#121C33';ctx.fillText('Label · ID · 时长',margin,y);
        let lines=1;model.columns.forEach((c,i)=>{const parts=wrap(ctx,c[2],cellWidth-10*scale);lines=Math.max(lines,parts.length);parts.forEach((line,j)=>ctx.fillText(line,margin+nameWidth+i*cellWidth,y+j*23*scale));});y+=(lines*23+12)*scale;tablePage=pages.length;
      }
      font(16,true);ctx.fillStyle='#121C33';names.forEach((line,i)=>ctx.fillText(line,margin,y+i*24*scale));
      font(13);ctx.fillStyle='#4F5F79';metadata.forEach((line,i)=>ctx.fillText(line,margin,y+(names.length*24+i*19)*scale));
      font(16);ctx.fillStyle='#121C33';model.columns.forEach(([id,stat],i)=>ctx.fillText(number(row.result.summary.metrics[id]?.[stat]),margin+nameWidth+i*cellWidth,y));
      y+=height;ctx.strokeStyle='#C9D2E4';ctx.beginPath();ctx.moveTo(margin,y-5*scale);ctx.lineTo(width-margin,y-5*scale);ctx.stroke();
    }else{
      await room(150+Math.ceil(model.columns.length/3)*30);font(18,true);const lines=wrap(ctx,`${row.side} · ${row.label.name} [${row.label.id}]`,body);for(const line of lines){await room(40);text(line,{size:18,bold:true});}text(`时长 ${number(seconds(row.result.duration_ns))} 秒`,{size:14});for(let start=0;start<model.columns.length;start+=3){await room(35);text(model.columns.slice(start,start+3).map(([id,stat,label])=>`${label} ${number(row.result.summary.metrics[id]?.[stat])}`).join('　 |　 '),{size:15});}y+=8*scale;
    }
    check();progress(`正在绘制 ${row.side} ${row.label.id}`);await pause();
  }
  await finishPage();check();
  const manifest={format:'perfcat-report-image-v1',scope,axis,view_range:domain,pages,selection_hashes:model.results.map(r=>r.selection_hash),sources:model.sources.map(s=>({fingerprint:s.fingerprint,record_ref:s.metadata.record_ref})),rows:rows.map(r=>({side:r.side,label_id:r.label.id,selection_hash:r.result.selection_hash})),created_at:new Date().toISOString()};
  const name=Array.from(model.sources[0].metadata.title||'PerfCat').slice(0,32).join(''),suffix=`${model.mode==='compare'?'对比':'分析'}_${rows.length}Label_${scope}_${manifest.created_at.replace(/[-:.]/g,'')}_${manifest.selection_hashes.join('').slice(0,8)}`;
  if(files.length===1)return{blob:files[0].blob,name:filename(name,`${suffix}.png`),manifest};
  const view={sides:model.sides,mode:model.mode,axis:model.axis,metrics:model.metrics,columns:model.columns,pairs:model.pairs,domain:model.domain};
  files.push({name:'manifest.json',blob:new Blob([JSON.stringify(manifest,null,2)],{type:'application/json'})},{name:'report-view.json',blob:new Blob([JSON.stringify({format:'perfcat-report-view-v1',sources:manifest.sources,view},null,2)],{type:'application/json'})});
  return{blob:await zipFiles(files,check),name:filename(name,`${suffix}.zip`),manifest};
}
