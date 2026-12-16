import {element,number,metricTitle} from './format.js';
const palettes = {
  dark: { axis: '#9DAAC3', grid: '#1E273B', single: ['#5C94FA'], comparison: ['#AD8FFF', '#77A9FF'] },
  light: { axis: '#4F5F79', grid: '#C9D2E4', single: ['#2856B9'], comparison: ['#6541BA', '#2856B9'] },
};
export function drawChart(canvas,series,domain,{axis='stitched',label='',unit='',cursor=null,height=190,software=false,pixelRatio=null,theme='dark'}={}){
  const palette = palettes[theme];
  const ratio=pixelRatio??window.devicePixelRatio??1,width=Math.max(280,canvas.clientWidth||1000);
  canvas.width=Math.round(width*ratio);canvas.height=Math.round(height*ratio);canvas.style.height=`${height}px`;
  const ctx=canvas.getContext('2d',{willReadFrequently:software});ctx.scale(ratio,ratio);ctx.clearRect(0,0,width,height);
  const pad={left:52,right:16,top:18,bottom:28},w=width-pad.left-pad.right,h=height-pad.top-pad.bottom;
  const xkey=axis==='original'?'t':'x';const values=series.flatMap(s=>s.points.filter(p=>p[xkey]>=domain[0]&&p[xkey]<=domain[1]&&typeof p.value==='number').map(p=>p.value));
  const rawMin=values.length?Math.min(...values):0,rawMax=values.length?Math.max(...values):1;
  let min=rawMin,max=rawMax;
  if(values.length){
    if(min===max){min-=Math.abs(min)*.1||1;max+=Math.abs(max)*.1||1;}
    if(max-min<Math.max(Math.abs(max)*.02,.01)){const center=(max+min)/2,span=Math.max(Math.abs(max)*.02,.01);min=center-span/2;max=center+span/2;}
    const margin=(max-min)*.08;min-=margin;max+=margin;
    if(rawMin>=0&&min<0)min=0;
  }
  const x=t=>pad.left+(t-domain[0])/Math.max(.000001,domain[1]-domain[0])*w,y=v=>pad.top+(max-v)/(max-min)*h;
  ctx.font='11px "Segoe UI","Microsoft YaHei",sans-serif';ctx.fillStyle=palette.axis;ctx.strokeStyle=palette.grid;ctx.lineWidth=1;
  for(let i=0;i<=4;i++){const line=pad.top+i*h/4;ctx.beginPath();ctx.moveTo(pad.left,line);ctx.lineTo(width-pad.right,line);ctx.stroke();if(values.length)ctx.fillText(number(max-i*(max-min)/4),2,line+4);}
  for(let i=0;i<=4;i++){const t=domain[0]+i*(domain[1]-domain[0])/4;ctx.fillText(`${number(t)}s`,Math.min(width-64,x(t)-16),height-7);}
  const colors = series.length > 1 ? palette.comparison : palette.single;
  series.forEach((s,index)=>{
    if(axis==='stitched'&&s.segments?.length>1){ctx.strokeStyle=colors[index%colors.length];ctx.setLineDash([2,4]);ctx.beginPath();for(const boundary of s.segments.slice(1))if(boundary.x>=domain[0]&&boundary.x<=domain[1]){ctx.moveTo(x(boundary.x),pad.top);ctx.lineTo(x(boundary.x),height-pad.bottom);if(s.segments.length<=12){ctx.fillStyle=ctx.strokeStyle;ctx.fillText(`${index?'B':'A'} 拼接断点`,x(boundary.x)+3,pad.top+12+index*14);}}ctx.stroke();}
    ctx.strokeStyle=s.color||colors[index%colors.length];ctx.lineWidth=1.5;ctx.setLineDash(s.dashed?[5,3]:[]);let previous;
    for(const point of s.points){
      const time=point[xkey];if(time<domain[0]||time>domain[1]||typeof point.value!=='number'){previous=undefined;continue;}
      if(previous&&previous.run===point.run){ctx.beginPath();ctx.moveTo(x(previous[xkey]),y(previous.value));ctx.lineTo(x(time),y(point.value));ctx.stroke();}
      else{ctx.beginPath();ctx.arc(x(time),y(point.value),1.5,0,Math.PI*2);ctx.fillStyle=ctx.strokeStyle;ctx.fill();}
      previous=point;
    }
  });ctx.setLineDash([]);
  if(!values.length){ctx.fillStyle=palette.axis;ctx.font='14px "Microsoft YaHei",sans-serif';ctx.fillText('当前查看范围无有效数据',pad.left+16,pad.top+h/2);}
  if(cursor!==null&&cursor>=domain[0]&&cursor<=domain[1]){ctx.strokeStyle=palette.axis;ctx.beginPath();ctx.moveTo(x(cursor),pad.top);ctx.lineTo(x(cursor),height-pad.bottom);ctx.stroke();}
  return {left:pad.left,right:width-pad.right,width,domain};
}
export class Charts{
  constructor(container,onZoom,onCursor){this.container=container;this.onZoom=onZoom;this.onCursor=onCursor;this.cursor=null;this.items=[];}
  render({projection,comparisonProjection,summary,ids,axis,domain,labelSets=[]}){
    this.model={projection,comparisonProjection,summary,ids,axis,domain,labelSets};for(const item of this.items)item.canvas.width=item.canvas.height=1;this.container.replaceChildren();this.items=[];
    for(const id of ids){
      const section=element('section',null,{className:'report-chart'}),head=element('div',null,{className:'chart-heading'}),value=element('span','',{className:'cursor-value'});
      const labelText=metricTitle(id,summary),unitText=summary.metrics[id]?.unit||'';
      head.append(element('h3',labelText+(comparisonProjection?' · A 虚线 / B 实线':'')),element('span',unitText.toLowerCase()===labelText.toLowerCase()?'':unitText,{className:'unit'}),value);section.append(head);
      const canvas=element('canvas',null,{tabIndex:0,ariaLabel:`${metricTitle(id,summary)}曲线，可用滚轮缩放`});section.append(canvas);this.container.append(section);
      const item={id,canvas,value,points:projection.series[id]||[],b:comparisonProjection?.series[id]};this.items.push(item);
      canvas.onpointermove=event=>{
        const bounds=canvas.getBoundingClientRect(),t=domain[0]+Math.max(0,Math.min(1,(event.clientX-bounds.left-52)/(bounds.width-68)))*(domain[1]-domain[0]);this.cursor=t;this.redraw();this.onCursor(t);
      };
      canvas.onpointerleave=()=>{this.cursor=null;this.redraw();this.onCursor(null);};
      canvas.onwheel=event=>{event.preventDefault();const span=domain[1]-domain[0],center=this.cursor??(domain[0]+domain[1])/2,factor=event.deltaY>0?1.25:.8;this.onZoom([center-(center-domain[0])*factor,center+(domain[1]-center)*factor]);};
      canvas.onkeydown=event=>{if(event.key==='+'||event.key==='='){event.preventDefault();const center=(domain[0]+domain[1])/2;this.onZoom([center-(domain[1]-domain[0])*.4,center+(domain[1]-domain[0])*.4]);}if(event.key==='-'){event.preventDefault();const center=(domain[0]+domain[1])/2;this.onZoom([center-(domain[1]-domain[0])*.625,center+(domain[1]-domain[0])*.625]);}};
    }
    this.redraw();
  }
  redraw(){
    if(!this.model)return;const {axis,domain}=this.model,xkey=axis==='original'?'t':'x';
    for(const item of this.items){
      drawChart(item.canvas,[{points:item.points,dashed:!!item.b,segments:this.model.projection.segments},...(item.b?[{points:item.b,segments:this.model.comparisonProjection.segments}]:[])],domain,{axis,cursor:this.cursor});
      if(this.cursor===null){item.value.textContent='';continue;}
      const tolerance=(domain[1]-domain[0])*24/Math.max(280,item.canvas.clientWidth);
      item.value.textContent=[item.points,...(item.b?[item.b]:[])].map((points,i)=>{let nearest;for(const p of points)if(!nearest||Math.abs(p[xkey]-this.cursor)<Math.abs(nearest[xkey]-this.cursor))nearest=p;const label=nearest?(this.model.labelSets[i]||[]).find(l=>l.available_ranges.some(([a,b])=>BigInt(a)<=BigInt(nearest.ns)&&BigInt(nearest.ns)<BigInt(b))):null;return `${item.b?(i?'B ':'A '):''}${label?label.name+' ['+label.id+'] · ':''}`+(nearest&&Math.abs(nearest[xkey]-this.cursor)<=tolerance&&nearest.value!==null?`${number(nearest.value)} · 原始 ${number(nearest.t)}s · 拼接 ${number(nearest.x)}s`:'无邻近数据');}).join(' / ');
    }
  }
}
