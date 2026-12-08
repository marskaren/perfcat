export interface FrameTailEvidence {start_host_ns?:string;observed_until_host_ns?:string;minimum_open_duration_ns?:string;classification?:string}
export function FrameTail({event}:{event?:FrameTailEvidence|null}){
  if(!event)return null;
  const value=event.minimum_open_duration_ns;
  const seconds=typeof value==='string'&&/^\d+$/.test(value)?(Number(BigInt(value))/1e9).toLocaleString('zh-CN',{maximumFractionDigits:3}):'—';
  return <div className="notice warning"><div><b>结束时存在尚未闭合的帧间隔</b><p>已观察到的持续时间至少 {seconds} 秒。结束后是否出现下一帧未知；此证据不作为已闭合帧间隔计入分位数，也不据此判定应用卡死。</p><details><summary>查看尾部原始证据</summary><pre>{JSON.stringify(event,null,2)}</pre></details></div></div>;
}
