import {useEffect,useId,useRef,useState} from 'react';
import type {ReactNode} from 'react';
import {createPortal} from 'react-dom';
import './floating-panel.css';

// Native popovers live above scroll containers and light-dismiss one another.
export function FloatingPanel({label,trigger,children,className=''}:{label:string;trigger:ReactNode;children:ReactNode;className?:string}){
 const button=useRef<HTMLButtonElement>(null),panel=useRef<HTMLDivElement>(null);
 const id=useId();
 const [open,setOpen]=useState(false);
 useEffect(()=>{
  if(!open)return;
  const place=()=>{
   const anchor=button.current,popup=panel.current;if(!anchor||!popup||!popup.matches(':popover-open'))return;
   const rect=anchor.getBoundingClientRect(),margin=12,gap=8;
   if(rect.bottom<0||rect.top>innerHeight){popup.hidePopover();return;}
   const below=innerHeight-rect.bottom-gap-margin,above=rect.top-gap-margin;
   const useBelow=below>=Math.min(popup.scrollHeight,300)||below>=above;
   popup.style.maxHeight=`${Math.max(100,Math.min(440,useBelow?below:above))}px`;
   const bounds=popup.getBoundingClientRect();
   popup.style.left=`${Math.max(margin,Math.min(rect.left,innerWidth-bounds.width-margin))}px`;
   popup.style.top=`${Math.max(margin,Math.min(useBelow?rect.bottom+gap:rect.top-gap-bounds.height,innerHeight-bounds.height-margin))}px`;
  };
  place();window.addEventListener('resize',place);window.addEventListener('scroll',place,true);
  const observer=new ResizeObserver(place);if(panel.current)observer.observe(panel.current);if(button.current?.parentElement)observer.observe(button.current.parentElement);
  return()=>{observer.disconnect();window.removeEventListener('resize',place);window.removeEventListener('scroll',place,true);};
 },[open]);
 return <><button ref={button} type="button" popoverTarget={id} popoverTargetAction="toggle" className="floating-panel-trigger" aria-haspopup="dialog" aria-label={typeof trigger==='string'?trigger:undefined} aria-expanded={open}>{trigger}</button>{createPortal(<div id={id} ref={panel} popover="auto" role="dialog" aria-label={label} className={`floating-panel ${className}`} onToggle={e=>setOpen(e.currentTarget.matches(':popover-open'))}><header><b>{label}</b><button type="button" aria-label={`关闭${label}`} onClick={()=>panel.current?.hidePopover()}>关闭</button></header><div className="floating-panel-body">{children}</div></div>,document.body)}</>;
}
