import {comparisonNotes,conditionNames} from '../comparison-notes';
import {ReportClient,embedded} from './client.js';
import {element as el,number,seconds,relative,color,metricTitle,selection,metricHint,defaultColumns,extraStatistics,statisticNames,labels as metricNames,sourceDescription} from './format.js';
import {statNames} from '../comparison-statistics';
import {Charts} from './charts.js';
import {renderReport} from './export.js';
import {networkDetail,networkTotals} from '../network-display';

const $=id=>document.getElementById(id),client=new ReportClient();
const state={sources:[],sides:[{slot:0,selection:null},{slot:0,selection:null}],mode:'single',active:0,axis:'stitched',metrics:[],columns:defaultColumns,search:'',sort:'time',page:0,pairs:[],domain:null,completed:null,busy:true,revision:0,rowResults:new Map(),rowVersion:0};
let charts=new Charts($('charts'),zoom,cursor),resizeTimer;
let exporting=false,exportCancelled=false;
let projectionVersion=0,zoomTimer;
const comparisonOptions=JSON.parse($('report-comparison-options')?.textContent||'{}');
const pairResults=new Map(),pairPending=new Set();
const say=(text,error=false)=>{$('status').textContent=text;$('status').className=error?'status error':'status';};
const source=side=>state.sources[state.sides[side].slot];
const sideName=side=>side===0?'A':'B';
const title=src=>src?.metadata.title||src?.metadata.record_ref.id||'未载入';
const origin=src=>src.metadata.record_range[0];
const rowKey=(src,id=null)=>JSON.stringify([src.fingerprint,id]);
const labelList=side=>source(side).metadata.labels;
const selectedIds=side=>new Set(state.sides[side].selection.label_ids||[]);
const currentOptions=()=>({metric_ids:state.metrics,pixels:Math.min(2000,Math.max(64,Math.round($('charts').clientWidth||1000)))});
function button(text,action,props={}){const node=el('button',text,{type:'button',...props});node.onclick=action;return node;}
function option(text,value){return el('option',text,{value});}
function choose(mode,ids=[],unlabeled=false,side=state.active){state.sides[side].selection=selection(source(side).metadata,mode,ids,unlabeled);state.domain=null;refresh();}
function snapshot(){return structuredClone({sources:state.sources.map(s=>({metadata:s.metadata,fingerprint:s.fingerprint})),sides:state.sides,mode:state.mode,axis:state.axis,metrics:state.metrics,columns:state.columns,pairs:state.pairs,domain:state.domain});}
function sameSource(a,b){return a.fingerprint===b.fingerprint&&JSON.stringify(a.metadata.record_ref)===JSON.stringify(b.metadata.record_ref);}
function fullDomain(model=state.completed){
  if(!model)return[0,1];
  if(state.mode==='compare'||state.axis==='stitched')return[0,Math.max(.001,...model.results.map(r=>seconds(r.duration_ns)))];
  const ranges=model.results[0].ranges,src=state.sources[model.sides[0].slot];return ranges.length?[relative(ranges[0][0],origin(src)),relative(ranges.at(-1)[1],origin(src))]:[0,1];
}
async function refresh(){
  ++projectionVersion;state.projecting=false;delete window.reportFailure;
  const revision=++state.revision,view=snapshot();state.busy=true;setBusy();renderSources();renderTable();say('正在计算所选范围… 上次完整结果暂时保留');
  try{
    const results=[],projections=[];
    for(let side=0;side<(view.mode==='compare'?2:1);side++){
      const target=view.sides[side];const answer=await client.call('analyze',{slot:target.slot,selection:target.selection,options:currentOptions()});
      if(revision!==state.revision)return;results.push(answer.result);projections.push(answer.projection);
    }
    const comparison=view.mode==='compare'?await client.call('compare',{a:results[0],b:results[1],options:comparisonOptions}):null;
    if(revision!==state.revision)return;
    state.completed={...view,revision,results,projections,fullProjections:projections,comparison:comparison?.comparison};results.forEach((r,i)=>{if(view.sides[i].selection.mode==='all')state.rowResults.set(rowKey(state.sources[view.sides[i].slot]),r);});state.busy=false;setBusy();renderResults();renderTable();loadRows();
    say(results.every(r=>r.ranges.length===0)?'已清空选择；无统计范围':`已完成 · ${results.map((r,i)=>`${view.mode==='compare'?sideName(i)+' ':''}${number(seconds(r.duration_ns))} 秒`).join(' / ')} · 数据仅在本机处理`);
    window.reportReady=true;
  }catch(error){if(revision!==state.revision||error.code==='superseded')return;state.busy=false;setBusy();say(error.message,true);window.reportFailure=error.message;}
}
function setBusy(){
  $('results').setAttribute('aria-busy',String(state.busy||!!state.projecting));for(const id of ['export-current','export-full','save-view','save-pair'])$(id).disabled=state.busy||state.projecting||!state.completed||exporting;
  $('cancel').hidden=!state.busy;
  $('cancel-export').hidden=!exporting;
}
function renderSources(){
  $('source-title').textContent=title(source(0));
  const detailNode=$('source-detail');
  detailNode.textContent=state.sources.map((s,i)=>`${state.sources.length>1?`${i+1}. `:''}${sourceDescription(s.metadata)} · 原记录 ${number(relative(s.metadata.record_range[1],s.metadata.record_range[0]))} 秒`).join('　|　');
  detailNode.title=state.sources.map((s,i)=>`${i+1}. ${s.metadata.record_ref.id} · 数据/分析/元数据修订 ${s.metadata.record_ref.sealed_data_revision}/${s.metadata.record_ref.analysis_revision}/${s.metadata.record_ref.metadata_revision}`).join(' | ');
  const missing=state.sources.flatMap((s,i)=>(s.metadata.record.unavailable_metrics||[]).map(m=>`${state.sources.length>1?`${i+1}. `:''}${m.name}：${m.reason}`));
  if(missing.length)detailNode.textContent+=`　|　未采集：${missing.join('；')}`;
  $('compare-controls').hidden=state.mode!=='compare';$('pair-area').hidden=state.mode!=='compare';$('mode').value=state.mode;
  for(let i=0;i<2;i++){const node=$(`source-${sideName(i).toLowerCase()}`);node.replaceChildren(...state.sources.map((s,index)=>option(title(s),String(index))));node.value=String(state.sides[i].slot);}
  $('active-side').hidden=state.mode!=='compare';$('active-side').value=String(state.active);
  const s=state.sides[state.active].selection;$('unlabeled').checked=!!s.include_unlabeled;$('selection-kind').textContent=s.mode==='all'?'全程 All（全部可用范围）':`${new Set(s.label_ids).size} 个 Label${s.include_unlabeled?' + 未标记':''}`;
  const attachments=$('attachments');attachments.replaceChildren();const seen=new Set();for(const src of state.sources)for(const file of src.metadata.attachments||[]){const path=file.path;if(typeof path!=='string'||! /^(screenshots|logs)\//.test(path)||path.split('/').some(p=>!p||p==='.'||p==='..')||/[\\:\x00-\x1f]/.test(path)||seen.has(path))continue;seen.add(path);const row=el('p'),link=el('a',`${file.record_side||''} ${path}`,{href:path.split('/').map(encodeURIComponent).join('/'),target:'_blank',rel:'noopener'});row.append(link);attachments.append(row);}
  if(seen.size)attachments.prepend(el('p','分享时请连同附件目录一起复制。'));
  else attachments.append(el('p','本报告未携带外部截图或日志附件。'));
}
function availableMetrics(){return [...new Set((state.completed?.results||[]).flatMap(r=>Object.keys(r.summary.metrics)))];}
function metricOptions(host){
  const details=el('details'), items=el('div',null,{className:'options'});
  details.append(el('summary','网络明细'),items);
  host.replaceChildren();
  return (id,label)=>{
    if(!networkDetail(id)){host.append(label);return;}
    if(!details.parentNode)host.append(details);
    items.append(label);
  };
}
function renderMetrics(){
  const addCurve=metricOptions($('metric-options'));
  for(const id of availableMetrics()){
    if(id==='system_network')continue;
    const label=el('label',null),input=el('input',null,{type:'checkbox',checked:state.metrics.includes(id)});input.dataset.metric=id;
    input.onchange=()=>{if(input.checked){if(state.metrics.length>=64){input.checked=false;say('最多显示64条数值曲线',true);return;}state.metrics.push(id);}else state.metrics=state.metrics.filter(x=>x!==id);projectOnly();};label.append(input,el('span',metricTitle(id,state.completed.results[0].summary)));addCurve(id,label);
  }
  const columns=$('column-options'),addColumn=metricOptions(columns);
  for(const id of availableMetrics())for(const stat of extraStatistics[id]||['mean','min','max']){
    const key=`${id}.${stat}`,label=el('label',null),input=el('input',null,{type:'checkbox',checked:state.columns.some(c=>`${c[0]}.${c[1]}`===key)});
    input.onchange=()=>{if(input.checked)state.columns.push([id,stat,`${metricTitle(id,state.completed.results[0].summary)} ${statisticNames[stat]||stat}`]);else state.columns=state.columns.filter(c=>`${c[0]}.${c[1]}`!==key);renderTable();};label.append(input,el('span',`${metricTitle(id,state.completed.results[0].summary)} ${statisticNames[stat]||stat}`));addColumn(id,label);
  }
  for(const [id,name]of Object.entries(metricNames))if(!availableMetrics().includes(id)){const label=el('label');label.append(el('input',null,{type:'checkbox',disabled:true}),el('span',`${name} · 未采集`));columns.append(label);}
}
function renderTable(){
  const side=state.active,src=source(side);if(!src)return;
  const labels=[...labelList(side)].filter(l=>`${l.name} ${l.id}`.toLocaleLowerCase().includes(state.search.toLocaleLowerCase()));
  labels.sort((a,b)=>state.sort==='name'?a.name.localeCompare(b.name,'zh-CN')||a.id.localeCompare(b.id):state.sort==='duration'?Number((BigInt(b.range[1])-BigInt(b.range[0]))-(BigInt(a.range[1])-BigInt(a.range[0]))):BigInt(a.range[0])<BigInt(b.range[0])?-1:BigInt(a.range[0])>BigInt(b.range[0])?1:a.id.localeCompare(b.id));
  const pages=Math.max(1,Math.ceil(labels.length/20));state.page=Math.min(state.page,pages-1);state.visible=labels.slice(state.page*20,state.page*20+20);
  $('page-number').textContent=`${state.page+1} / ${pages} · ${labels.length} 个 Label`;$('previous').disabled=state.page===0;$('next').disabled=state.page+1===pages;$('previous').parentElement.hidden=labels.length===0&&pages===1;
  const head=el('tr');for(const h of ['选择','Label / ID','原始范围 · 秒','时长',...state.columns.map(c=>c[2]),'操作'])head.append(el('th',h));$('label-head').replaceChildren(head);
  const body=$('label-body');body.replaceChildren();
  const all=state.rowResults.get(rowKey(src));body.append(row('All · 本报告全范围',null,all,false));
  body.append(row('未标记区间汇总',null,state.rowResults.get(rowKey(src,{})),false,true));
  for(const label of state.visible)body.append(row(label.name,label,state.rowResults.get(rowKey(src,label.id)),true));
  const foot=el('tr',null,{className:'total-row'}),completed=state.completed;
  foot.append(el('td',''),el('th',state.busy?'计算中 · 上次合计':'当前合计'),el('td',completed?.results[side]?.ranges.map(r=>`${number(relative(r[0],origin(src)))}–${number(relative(r[1],origin(src)))}`).join(' ∪ ')||'—'),el('td',completed?`${number(seconds(completed.results[side]?.duration_ns||'0'))}s`:'—'));
  for(const[id,stat]of state.columns)foot.append(el('td',number(completed?.results[side]?.summary.metrics[id]?.[stat])));foot.append(el('td','并集重算'));$('label-foot').replaceChildren(foot);
  function row(name,label,result,selectable,unlabeled=false){
    const tr=el('tr');if(label)tr.dataset.labelId=label.id;const chosen=selectedIds(side),check=el('input',null,{type:'checkbox',checked:selectable?chosen.has(label.id):(unlabeled?!!state.sides[side].selection.include_unlabeled:state.sides[side].selection.mode==='all'),ariaLabel:selectable?`选择 ${name} (${label.id})`:unlabeled?'未标记区间':'全程 All'});
    check.onchange=()=>{if(unlabeled){choose('labels',[...selectedIds(side)],check.checked);return;}if(!label){choose('all');return;}const ids=selectedIds(side);check.checked?ids.add(label.id):ids.delete(label.id);choose('labels',[...ids],state.sides[side].selection.include_unlabeled);};
    const td=el('td');td.append(check);tr.append(td);const titleCell=el('td',null,{className:'label-name'}),nameNode=el('span',name,{title:name});
    if(label){const swatch=el('span','',{className:'swatch'});swatch.style.background=color(label.color);titleCell.append(swatch);}titleCell.append(nameNode,el('small',label?.id||(unlabeled?'派生范围 · 不改变 Label':'全部可用范围')));tr.append(titleCell);
    const ranges=result?.ranges||(label?[label.range]:unlabeled?[]:src.metadata.available_ranges);tr.append(el('td',ranges.map(r=>`${number(relative(r[0],origin(src)))}–${number(relative(r[1],origin(src)))}`).join(' ∪ ')),el('td',result?`${number(seconds(result.duration_ns))}s`:label?`${number(relative(label.range[1],label.range[0]))}s`:'…'));
    for(const[id,stat]of state.columns)tr.append(el('td',result?number(result.summary.metrics[id]?.[stat]):'…',{title:result?metricHint(result.summary.metrics[id],stat):'正在读取该段统计'}));
    const action=el('td');if(unlabeled)action.append(button('单独查看',()=>choose('labels',[],true),{className:'text-button'}));else if(label)action.append(button('单独查看',()=>choose('labels',[label.id]),{className:'text-button'}));else action.append(el('span',src.metadata.available_ranges.length>1?'非连续可用并集':'全程'));tr.append(action);return tr;
  }
}
async function loadRows(){
  const version=++state.rowVersion,side=state.active,src=source(side),missing=state.visible.filter(l=>!state.rowResults.has(rowKey(src,l.id)));
  const selections=missing.map(l=>selection(src.metadata,'labels',[l.id]));if(!state.rowResults.has(rowKey(src))){missing.unshift({id:null});selections.unshift(selection(src.metadata));}
  if(!state.rowResults.has(rowKey(src,{}))){missing.push({id:{}});selections.push(selection(src.metadata,'labels',[],true));}
  if(!selections.length)return;
  try{const answer=await client.call('rows',{slot:state.sides[side].slot,selections});answer.rows.forEach((r,i)=>state.rowResults.set(rowKey(src,missing[i].id),r));if(version===state.rowVersion)renderTable();}catch(error){if(error.code!=='superseded')say(error.message,true);}
}
function renderResults(){
  const model=state.completed;if(!model)return;renderMetrics();renderBands();renderCards();renderComparison();draw();
  $('statistics-range').textContent=`统计范围：${model.results.map((r,i)=>`${model.mode==='compare'?sideName(i)+' ':''}${model.sides[i].selection.mode==='all'?'All':r.labels.map(l=>l.name).join(' / ')||(model.sides[i].selection.include_unlabeled?'未标记区间':'未选择')} · ${number(seconds(r.duration_ns))} 秒`).join('；')}`;
  $('result-identity').textContent=model.results.map((r,i)=>`${model.mode==='compare'?sideName(i)+' ':''}${r.selection_hash.slice(0,16)}`).join(' / ');
}
function renderCards(){
  const host=$('cards');host.replaceChildren();for(const[id,stat,label]of state.columns.slice(0,8)){
    const card=el('div',null,{className:'metric-card'});card.append(el('span',label));
    state.completed.results.forEach((r,i)=>{const m=r.summary.metrics[id];card.append(el('strong',`${state.mode==='compare'?sideName(i)+' ':''}${number(m?.[stat])}`),el('small',metricHint(m,stat)));});host.append(card);
  }
  const details=$('quality-body');details.replaceChildren();for(const[id,m]of Object.entries(state.completed.results[0].summary.metrics)){
    const tr=el('tr');for(const t of [metricTitle(id,state.completed.results[0].summary),m.unit||'—',m.numeric===false&&typeof m.last==='string'?`状态：${m.last}`:number(m.observed_total??m.mean),number(m.count),number(seconds(m.effective_time_ns||'0')),`${number(m.coverage)}%`,(state.completed.results[0].metric_status[id]?.reasons||[]).join(' / ')||'有效',m.scope==='whole_device_battery'?metricHint(m,'observed_total'):m.aggregation||'—'])tr.append(el('td',t));details.append(tr);
  }
}
function renderBands(){
  const host=$('bands');host.replaceChildren();const hasAny=state.completed.results.some(r=>r.labels.length>0);host.hidden=state.mode!=='compare'&&!hasAny;if(host.hidden)return;state.completed.results.forEach((r,i)=>{const line=el('div',null,{className:'label-band'});line.append(el('b',state.mode==='compare'?sideName(i):'Label'));
    for(const label of r.labels){const span=el('span',`${label.name} · ${label.id}${label.clipped?'（已裁切）':''} · ${label.available_ranges.map(r=>`${number(relative(r[0],origin(state.completed.sources[state.completed.sides[i].slot])))}–${number(relative(r[1],origin(state.completed.sources[state.completed.sides[i].slot])))}s`).join(' ∪ ')}`,{title:label.name});span.style.borderColor=color(label.color);line.append(span);}if(!r.labels.length)line.append(el('span',r.ranges.length?'All / 未标记':'空选择'));host.append(line);
  });
}
function draw(){if(!state.completed)return;const domain=state.domain||fullDomain();$('view-range').textContent=`查看范围：${number(domain[0])}–${number(domain[1])} 秒（缩放不改变统计）`;
  charts.render({projection:state.completed.projections[0],comparisonProjection:state.mode==='compare'?state.completed.projections[1]:null,summary:state.completed.results[0].summary,ids:state.metrics,axis:state.mode==='compare'?'stitched':state.axis,domain,labelSets:state.completed.results.map(r=>r.labels)});
}
function zoom(range){const full=fullDomain(),span=Math.min(full[1]-full[0],Math.max(.001,range[1]-range[0])),lo=Math.max(full[0],Math.min(full[1]-span,range[0]));state.domain=[lo,lo+span];state.projecting=true;setBusy();draw();clearTimeout(zoomTimer);zoomTimer=setTimeout(projectOnly,80);}
function cursor(t){$('cursor-time').textContent=t===null?'移动到曲线上查看真实采样时间':`共享游标 ${number(t)} 秒 · 数值显示邻近真实采样点` ;}
async function projectOnly(){
  if(state.busy||!state.completed)return;const revision=state.revision,version=++projectionVersion,model=state.completed,domain=state.domain&&[...state.domain];
  state.projecting=true;setBusy();
  try{const projections=[],fullProjections=[];for(let i=0;i<model.results.length;i++){const side=model.sides[i],options=currentOptions();const full=await client.call('project',{slot:side.slot,selection:side.selection,options});if(revision!==state.revision||version!==projectionVersion)return;fullProjections.push(full.projection);
    if(domain){const bounds=domain.map(t=>BigInt(Math.round(t*1e9))),ranges=[];if(state.mode==='compare'||state.axis==='stitched'){let elapsed=0n;for(const r of model.results[i].ranges){const a=BigInt(r[0]),z=BigInt(r[1]),length=z-a,lo=bounds[0]>elapsed?bounds[0]:elapsed,hi=bounds[1]<elapsed+length?bounds[1]:elapsed+length;if(hi>lo)ranges.push([String(a+lo-elapsed),String(a+hi-elapsed)]);elapsed+=length;}}else{const start=BigInt(origin(state.sources[side.slot]));ranges.push(bounds.map(t=>String(start+t)));}options.view_ranges=ranges;const answer=await client.call('project',{slot:side.slot,selection:side.selection,options});if(revision!==state.revision||version!==projectionVersion)return;projections.push(answer.projection);}else projections.push(full.projection);
  }model.projections=projections;model.fullProjections=fullProjections;model.metrics=[...state.metrics];draw();loadRows();}catch(error){if(error.code!=='superseded')say(error.message,true);}finally{if(version===projectionVersion){state.projecting=false;setBusy();}}
}
function renderComparison(){
  const rows=state.completed.comparison?.metrics||[],notes=comparisonNotes(rows);
  const shared=$('shared-conditions');
  shared.hidden=!notes.shared;
  shared.textContent=notes.shared?'共同限制 · '+notes.shared:'';
  const host=$('comparison-body');host.replaceChildren();
  for(const [i,row] of rows.entries()){
    const tr=el('tr');
    tr.title=row.reason||'';
    for(const text of [metricTitle(row.metric_id,state.completed.results[0].summary),statNames[row.statistic]||statisticNames[row.statistic]||row.statistic,number(row.a),number(row.b),number(row.delta),row.relative_delta===null?'—':`${number(row.relative_delta)}%`,{comparable:'可比较',observation:'仅供观察',incompatible:'不可比较'}[row.level],[notes.individual[i],row.threshold_result?.status==='passed'?'回退门限通过':row.threshold_result?.status==='failed'?'超过回退门限':''].filter(Boolean).join(' · ')])tr.append(el('td',text));host.append(tr);}
  for(const row of state.completed.comparison?.single_sided_metrics||[]){const tr=el('tr');tr.append(el('td',`${metricTitle(row.metric_id,state.completed.results[row.side==='a'?0:1]?.summary)} · 仅 ${row.side.toUpperCase()} 侧`,{colSpan:8,title:row.reason}));host.append(tr);}
  const threshold=comparisonOptions.thresholds?.fps;
  $('comparison-notice').textContent=[state.completed.comparison?.notice,threshold?'FPS 最大回退 '+number(threshold.max_regression)+(threshold.kind==='relative'?'%':''):''].filter(Boolean).join(' · ');
  const conditions=$('comparison-conditions');conditions.replaceChildren();for(const side of ['a','b'])for(const row of state.completed.comparison?.condition_distribution?.[side]||[]){const p=el('p',`${side.toUpperCase()} · ${number(seconds(row.duration_ns))} 秒 · ${Object.entries(row.conditions).map(([key,value])=>`${conditionNames[key]??key} ${value===null?'未知':typeof value==='boolean'?value?'是':'否':String(value)}`).join(' / ')}`);conditions.append(p);}
  renderPairs();
}
function renderPairs(){
  const pairs=$('pairs');pairs.replaceChildren();
  state.pairs.forEach((pair,index)=>{
    const key=JSON.stringify([pair.sides,pair.sides.map(s=>state.sources[s.slot].fingerprint)]),result=pairResults.get(key);
    const row=el('div',null,{className:'pair-row'});row.dataset.pairId=pair.id;
    row.append(button(`${index+1}. ${pair.name}`,()=>{state.sides=structuredClone(pair.sides);state.mode='compare';state.domain=null;refresh();},{className:'text-button'}),button('移除',()=>{state.pairs.splice(index,1);renderPairs();},{ariaLabel:`移除配对 ${pair.name}`}));
    if(result){
      row.append(el('small',`A ${number(seconds(result.a.duration_ns))} 秒 / B ${number(seconds(result.b.duration_ns))} 秒 · ${result.a.selection_hash.slice(0,8)} / ${result.b.selection_hash.slice(0,8)}`));
      const wrap=el('div',null,{className:'table-wrap'}),table=el('table'),head=el('tr'),body=el('tr');wrap.style.width='100%';wrap.style.maxHeight='180px';head.append(el('th','指标'));body.append(el('td','A / B / B−A'));
      for(const metric of result.comparison.metrics){head.append(el('th',`${metricTitle(metric.metric_id,result.a.summary)} · ${statNames[metric.statistic]||statisticNames[metric.statistic]||metric.statistic}`));body.append(el('td',`${number(metric.a)} / ${number(metric.b)} / ${number(metric.delta)}`,{title:`${metric.level} · ${metric.reason}`}));}
      table.append(head,body);wrap.append(table);row.append(wrap);row.dataset.ready='true';
    }else{
      row.append(el('small','正在计算该配对的独立合计…'));
      if(!pairPending.has(key)&&!state.busy){pairPending.add(key);(async()=>{
        try{const results=[];for(const side of pair.sides){const answer=await client.call('rows',{slot:side.slot,selections:[side.selection]});results.push(answer.rows[0]);}
          const compared=await client.call('compare',{a:results[0],b:results[1],options:comparisonOptions});while(pairResults.size>=1000)pairResults.delete(pairResults.keys().next().value);pairResults.set(key,{a:results[0],b:results[1],comparison:compared.comparison});renderPairs();
        }catch(error){if(error.code!=='superseded')say(error.message,true);}finally{pairPending.delete(key);}
      })();}
    }
    pairs.append(row);
  });
}
async function saveBlob(blob,name){
  const url=URL.createObjectURL(blob),a=el('a',null,{href:url,download:name});document.body.append(a);
  try{a.click();say('已发起下载；请在浏览器下载列表确认保存结果');}
  catch(error){URL.revokeObjectURL(url);throw new Error(`浏览器未能开始保存：${error.message}；请检查下载权限后重试`);}
  finally{a.remove();setTimeout(()=>URL.revokeObjectURL(url),60000);}
}
async function exportImage(scope,{download=true,width=1600}={}){
  const exportStarted=performance.now();
  if(state.busy||state.projecting||!state.completed||exporting)throw new Error('请等待当前统计、曲线或图片任务完成');
  const model=structuredClone({...state.completed,axis:state.axis,columns:state.columns,metrics:state.completed.metrics,pairs:state.pairs,domain:state.domain}),rows=[];
  if(scope==='full')model.projections=structuredClone(state.completed.fullProjections||state.completed.projections);
  exporting=true;exportCancelled=false;setBusy();say('正在准备图片… 导出已固定当前完整结果');
  const check=()=>{if(exportCancelled)throw Object.assign(new Error('图片导出已取消，未保存'),{code:'export_cancelled'});};
  try{
    for(let i=0;i<model.results.length;i++){
      const side=model.sides[i],src=model.sources[side.slot];
      for(let offset=0;offset<model.results[i].labels.length;offset+=16){check();const labels=model.results[i].labels.slice(offset,offset+16);
        const answer=await client.call('rows',{slot:side.slot,frozen:true,fingerprint:src.fingerprint,columns:model.columns,selections:labels.map(label=>selection(src.metadata,'labels',[label.id]))});
        labels.forEach((label,index)=>rows.push({side:sideName(i),label,result:answer.rows[index]}));
      }
    }
    const rowsFinished=performance.now();const output=await renderReport(model,{scope,width,rows,check,progress:say});check();window.report.lastExport=output.manifest;window.report.lastExportTimings={rows_ms:rowsFinished-exportStarted,render_ms:performance.now()-rowsFinished};if(download)await saveBlob(output.blob,output.name);return output;
  }catch(error){say(error.message,true);throw error;}finally{exporting=false;setBusy();}
}
function viewDocument(){return {format:'perfcat-report-view-v1',sources:state.sources.map(s=>({record_ref:s.metadata.record_ref,fingerprint:s.fingerprint})),view:snapshot()};}
async function restoreView(document){
  if(document.format!=='perfcat-report-view-v1'||!Array.isArray(document.sources)||document.sources.length!==state.sources.length||!document.sources.every((s,i)=>s.fingerprint===state.sources[i].fingerprint&&JSON.stringify(s.record_ref)===JSON.stringify(state.sources[i].metadata.record_ref)))throw new Error('视图来源或修订不匹配，未应用');
  const view=document.view;if(!view||!['single','compare'].includes(view.mode)||!['original','stitched'].includes(view.axis)||!Array.isArray(view.sides)||view.sides.length!==2||!Array.isArray(view.metrics)||view.metrics.length>64||!Array.isArray(view.columns)||view.columns.length>256||!Array.isArray(view.pairs)||view.pairs.length>1000)throw new Error('视图格式不受支持');
  if(!view.metrics.every(m=>typeof m==='string')||!view.columns.every(c=>Array.isArray(c)&&c.length===3&&c.every(v=>typeof v==='string'))||!view.pairs.every(p=>p&&typeof p.id==='string'&&typeof p.name==='string'&&Array.isArray(p.sides)&&p.sides.length===2))throw new Error('视图字段无效，未应用');
  for(const side of [...view.sides,...view.pairs.flatMap(p=>p.sides||[])]){if(!state.sources[side.slot])throw new Error('视图来源不存在');await client.call('rows',{slot:side.slot,selections:[side.selection]});}
  if(view.domain!==null&&(!Array.isArray(view.domain)||view.domain.length!==2||!view.domain.every(Number.isFinite)||view.domain[1]<=view.domain[0]))throw new Error('视图范围无效');
  Object.assign(state,{sides:view.sides,mode:view.mode,axis:view.axis,metrics:view.metrics,columns:view.columns,pairs:view.pairs,domain:view.domain,active:0});$('axis').value=state.axis;await refresh();
}
async function importSource(file,slot){
  if(!file)return;if(file.size>256*1024*1024)throw new Error('分析包超过256MiB压缩预算');
  if(!Number.isInteger(slot)||slot<0||slot>1)throw new Error('最多载入两份记录，请先明确选择要替换的来源侧');
  if(!file.name.toLowerCase().endsWith('.pcr'))throw new Error('请从原记录重新导出 analysis.pcr；旧静态 HTML 不能作为原始事实重算');
  state.busy=true;setBusy();say('正在校验本地分析包…');
  try{const loaded=await client.load(await file.arrayBuffer(),slot);if(loaded.duplicate){say('相同分析包已载入，复用已有数据');return;}
    state.sources[slot]=loaded;for(let i=0;i<2;i++)if(state.sides[i].slot===slot)state.sides[i].selection=loaded.metadata.initial_selection||selection(loaded.metadata);
    if(slot===1){state.sides[1]={slot:1,selection:loaded.metadata.initial_selection||selection(loaded.metadata)};state.mode='compare';}
    state.pairs=state.pairs.filter(p=>p.sides.every(s=>s.slot!==slot));state.domain=null;await refresh();
  }finally{if(state.sources.length===2)$('replace-side').value='';state.busy=false;setBusy();}
}
function wire(){
  $('axis').value=state.axis;
  $('all').onclick=()=>choose('all');$('all-labels').onclick=()=>choose('labels',labelList(state.active).map(l=>l.id),$('unlabeled').checked);$('clear').onclick=()=>choose('labels');
  $('unlabeled').onchange=()=>choose('labels',[...selectedIds(state.active)],$('unlabeled').checked);
  $('search').oninput=()=>{state.search=$('search').value;state.page=0;renderTable();loadRows();};$('sort').onchange=()=>{state.sort=$('sort').value;renderTable();loadRows();};
  $('previous').onclick=()=>{state.page--;renderTable();loadRows();};$('next').onclick=()=>{state.page++;renderTable();loadRows();};
  $('reverse-columns').onclick=()=>{state.columns.reverse();renderTable();renderCards();};
  $('axis').onchange=()=>{state.axis=$('axis').value;state.domain=null;state.completed.projections=state.completed.fullProjections;draw();};$('reset-view').onclick=()=>{state.domain=null;state.completed.projections=state.completed.fullProjections;draw();};
  $('pan-left').onclick=()=>{const d=state.domain||fullDomain(),shift=(d[1]-d[0])*.2;zoom([d[0]-shift,d[1]-shift]);};$('pan-right').onclick=()=>{const d=state.domain||fullDomain(),shift=(d[1]-d[0])*.2;zoom([d[0]+shift,d[1]+shift]);};
  $('mode').onchange=()=>{state.mode=$('mode').value;if(state.mode==='single')state.active=0;state.domain=null;refresh();};
  $('active-side').onchange=()=>{state.active=Number($('active-side').value);state.page=0;renderSources();renderTable();loadRows();};
  for(let i=0;i<2;i++)$(`source-${sideName(i).toLowerCase()}`).onchange=event=>{const slot=Number(event.target.value);state.sides[i]={slot,selection:selection(state.sources[slot].metadata)};state.domain=null;refresh();};
  $('swap').onclick=()=>{state.sides.reverse();for(const pair of state.pairs)pair.sides.reverse();state.domain=null;refresh();};
  $('save-pair').onclick=()=>{state.pairs.push({id:crypto.randomUUID(),name:$('pair-name').value.trim()||`配对 ${state.pairs.length+1}`,sides:structuredClone(state.sides)});renderComparison();};
  $('save-view').onclick=()=>saveBlob(new Blob([JSON.stringify(viewDocument(),null,2)],{type:'application/json'}),'report-view.json').catch(error=>say(error.message,true));
  $('export-current').onclick=()=>exportImage('current').catch(()=>{});$('export-full').onclick=()=>exportImage('full').catch(()=>{});$('cancel-export').onclick=()=>{exportCancelled=true;say('正在取消图片导出…');};
  $('view-file').onchange=async event=>{try{const file=event.target.files[0];if(!file)return;if(file.size>4*1024*1024)throw new Error('视图文件超过4MiB');await restoreView(JSON.parse(await file.text()));}catch(error){say(error.message,true);}finally{event.target.value='';}};
  $('import-file').onchange=async event=>{try{const file=event.target.files[0];if(!file)return;await importSource(file,$('replace-side').value===''?null:Number($('replace-side').value));}catch(error){say(error.message,true);}finally{event.target.value='';}};
  $('cancel').onclick=async()=>{++state.revision;await Promise.all(state.sources.map((s,slot)=>client.call('cancel',{slot})));if(state.completed){state.sides=structuredClone(state.completed.sides);state.mode=state.completed.mode;state.domain=state.completed.domain;renderSources();renderResults();renderTable();}state.busy=false;setBusy();say('已取消；保留上次完整结果');};
  window.addEventListener('resize',()=>{clearTimeout(resizeTimer);resizeTimer=setTimeout(draw,100);});
}
async function start(){
  wire();await client.initialize();const a=await client.loadEmbedded('report-package-a',0);state.sources[0]=a;
  state.sides=[{slot:0,selection:a.metadata.initial_selection||selection(a.metadata)},{slot:0,selection:selection(a.metadata)}];
  if($('report-package-b')){const loaded=await client.loadEmbedded('report-package-b',1);if(!loaded.duplicate)state.sources[1]=loaded;state.sides[1]={slot:loaded.slot,selection:loaded.metadata.initial_selection||selection(loaded.metadata)};state.mode='compare';}
  if($('report-shared-selections')){const selections=JSON.parse($('report-shared-selections').textContent);if(!Array.isArray(selections)||selections.length!==2)throw new Error('同记录比较初始选择无效');state.sides=selections.map(selected=>({slot:0,selection:selected}));state.mode='compare';}
  if(state.sources.length===2)$('replace-side').value='';
  state.columns=defaultColumns.filter(([id])=>a.metadata.record.selected_metrics.includes(id));
  state.metrics=a.metadata.record.selected_metrics.flatMap(id=>id==='system_network'?networkTotals:
    ['battery','cpu_frequency'].includes(id)?[]:[id]).slice(0,16);
  await refresh();
}
window.report={state,client,choose,refresh,restoreView,viewDocument,importSource,saveBlob,projectOnly,snapshot,exportImage};
start().catch(error=>{say(error.message,true);window.reportFailure=error.message;});
