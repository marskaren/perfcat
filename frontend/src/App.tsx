import { useCallback, useEffect, useMemo, useRef, useState, useSyncExternalStore } from 'react';
import type { CSSProperties, ReactNode } from 'react';
import { bridge, errorText } from './bridge';
import type { CoreBridge } from './bridge';
import {UIStartTiming} from './start-timing';
import type {StartTiming} from './start-timing';
import { active, relativeMilliseconds } from './protocol';
import type { AppInfo, Comparison, Device, ExportJob, RecordDetail, RecordInfo } from './protocol';
import { MetricWorkspace } from './MetricWorkspace';
import { StartupLoading } from './StartupLoading';
import {CaptureProgress} from './CaptureProgress';
import {LiveFrameCounts} from './LiveFrameCounts';
import {CaptureAvailability} from './CaptureAvailability';
import { WindowSelection } from './WindowSelection';
import { WirelessConnection } from './WirelessConnection';
import { RangeInspector } from './RangeInspector';
import { EvidenceDock } from './EvidenceDock';
import {FloatingPanel} from './FloatingPanel';
import {LabelEditor} from './LabelTrack';
import type {SceneLabel} from './labels';
import {preference,savePreference,rangeText} from './workspace-model';
import type {TimeRange} from './workspace-model';
import type {Summary} from './protocol';
import {ThresholdSettings} from './ThresholdSettings';
import type {ThresholdRule} from './ThresholdSettings';
import {AttachmentSettings,attachmentsOff} from './AttachmentSettings';
import type {AttachmentOptions} from './AttachmentSettings';
import {BatteryApiControl} from './BatteryApiControl';
import type {ProcessCandidate} from './protocol';
import {AuxJobs,ImportRecord,RecordActions} from './HistoryActions';
import type {AuxJob} from './HistoryActions';
import {SceneConditions,RecoverRecord} from './SceneActions';
import type {Conditions} from './SceneActions';
import {SaveDirectory} from './SaveDirectory';
import {FrameTail} from './FrameTail';
import {ReportSelection} from './ReportSelection';
import type {ExportSelection} from './ReportSelection';
import {displayMetricValue,projectMetrics, summaryIds, componentLabels} from './metric-components';

const isToolJank=(id:string)=>id==='tool_jank'||id==='tool_big_jank';
const names: Record<string, string> = { battery_current:'整机电池净电流',battery_voltage:'电池电压',battery_power:'整机电池侧净功率',battery_charge:'整机电池侧累计电荷',battery_energy:'整机电池侧累计能耗',thermal:'热传感器与热限制等级', battery: '电池状态（电量 / 温度 / 充电）', cpu_frequency: 'CPU 逐核频率', system_network: '整机各接口流量', fps: '显示 FPS', frame_interval: '显示帧间隔', slow_frames: '工具慢帧', long_frames: '长帧（超过 100 ms）', system_jank: '系统 Jank', tool_jank: 'Jank（帧间隔算法）', tool_big_jank: 'BigJank（帧间隔算法）', app_cpu: 'App 主进程 CPU（单核等效）', app_cpu_normalized: 'App 主进程 CPU（整机占比）', system_cpu: '整机 CPU', app_rss: 'App 主进程 RSS', app_pss: 'App 主进程 PSS' };
export function capabilityTiming(id:string, period:number, unit:string) {
  if (['fps','frame_interval','slow_frames','long_frames','system_jank','tool_jank','tool_big_jank'].includes(id))
    return '图层轮询 ' + period/1000 + ' 秒 · 逐帧呈现时间戳' + (id==='fps'?' · 回放 FPS 按 1 秒分桶':'') + ' · ' + unit;
  return period/1000 + ' 秒采样 · ' + unit;
}
const framePreset = ['fps','frame_interval','slow_frames','tool_jank','tool_big_jank','app_cpu','system_cpu','app_rss'];
const resourcePreset = ['app_cpu','system_cpu','app_rss'];
const lifecycleNames: Record<string, string> = { idle: '准备测试', starting: '采集准备中', recording: '正在采集', stopping: '正在结束测试', saving: '正在保存', ended: '测试已结束' };
const jobNames: Record<string,string> = { queued: '排队中', preparing: '准备报告', generating: '正在生成', validating: '正在校验', waiting_resources: '优先保证当前测试，导出等待中', publishing: '正在发布', succeeded: '导出完成', failed: '导出失败', cancelled: '已取消' };
const stopReasons:Record<string,string>={user_stop:'手动结束',duration_limit:'达到 8 小时上限',user_cancel_start:'已取消开始',startup_timeout:'启动超时',startup_failed:'启动失败',device_rebooted:'设备已重启',app_version_changed:'应用版本已变化',core_interrupted:'采集服务中断',unobservable_timeout:'等待恢复超时',storage_failed:'本地保存失败',queue_overflow:'采集队列超限'};
const stopText=(reason:string|null|undefined)=>reason?(stopReasons[reason]||`异常结束：${reason}`):'结束原因待确认';
const integrityNames: Record<string,string> = { complete: '完整', gaps: '含缺失区间', with_gaps: '含缺失区间', missing: '含缺失区间', unknown: '完整性待确认', partial_corruption: '部分损坏' };
const format = (value: number | null | undefined, digits = 2) => value == null || !Number.isFinite(value) ? '—' : value.toLocaleString('zh-CN', { maximumFractionDigits: digits });
const duration = (ms: number) => `${Math.floor(ms/3_600_000).toString().padStart(2,'0')}:${Math.floor(ms/60_000)%60 < 10 ? '0' : ''}${Math.floor(ms/60_000)%60}:${Math.floor(ms/1000)%60 < 10 ? '0' : ''}${Math.floor(ms/1000)%60}`;
function Notice({ children, tone = 'info' }: { children: ReactNode; tone?: 'info'|'warning'|'danger' }) { return <div className={`notice ${tone}`} role={tone === 'danger' ? 'alert' : 'status'}>{children}</div>; }
function SectionTitle({ tag, title, children }: { tag: string; title: string; children?: ReactNode }) { return <div className="section-title"><div><span className="eyebrow">{tag}</span><h2>{title}</h2></div>{children}</div>; }

export function App({ core = bridge }: { core?: CoreBridge }) {
  const state = useSyncExternalStore(core.subscribe, core.getState);
  const s = state.snapshot;
  const operationPreparing = !!s?.start_operation&&["accepted","preparing","cancelling"].includes(s.start_operation.status);
  const running = active(s)||operationPreparing;
  const [page, setPage] = useState<'prepare'|'history'|'compare'|'diagnostics'>('prepare');
  const [error, setError] = useState<string | null>(null);
  const [busy, setBusy] = useState<string | null>(null);
  const [devices, setDevices] = useState<Device[]>([]);
  const [serial, setSerial] = useState('');
  const [apps, setApps] = useState<AppInfo[]>([]);
  const [packageName, setPackageName] = useState('');
  const [foregroundApps,setForegroundApps]=useState<string[]>([]);
  const [appSearch, setAppSearch] = useState('');
  const [recentTargets,setRecentTargets]=useState<{serial:string;package:string}[]>(()=>preference('recent-targets',[]));
  const [freeSpace,setFreeSpace]=useState<string>();
  useEffect(()=>{if(!state.connected||running||page!=='prepare')return;let alive=true;void core.command<{available_bytes:string}>('get_storage_status').then(r=>{if(alive&&r?.available_bytes)setFreeSpace(`${(Number(r.available_bytes)/1024**3).toFixed(1)} GiB`);}).catch(()=>{if(alive)setFreeSpace(undefined);});return()=>{alive=false;};},[core,state.connected,running,page,s?.save_directory]);
  const [selected, setSelected] = useState<string[]>(framePreset);
  const [strictStart,setStrictStart]=useState(false);
  const [attachmentOptions,setAttachmentOptions]=useState<AttachmentOptions>(attachmentsOff);
  const [includeShots,setIncludeShots]=useState(true),[includeLogs,setIncludeLogs]=useState('full');
  const [exportSelection,setExportSelection]=useState<ExportSelection>({enabled:false,selectedOnly:false});
  const [testName, setTestName] = useState('');
  const [targetFps, setTargetFps] = useState('');
  const [expectation, setExpectation] = useState('unknown');
  const [changeConditions,setChangeConditions]=useState(false);
  const [nextConditions,setNextConditions]=useState<Conditions>({target_fps:null,update_expectation:'unknown'});
  const [recheckingTarget,setRecheckingTarget]=useState(false);
  const [includeSystem,setIncludeSystem]=useState(false);
  const [processChoice,setProcessChoice]=useState<{serial:string;pkg:string;pid:string}>();
  const [processCandidates,setProcessCandidates]=useState<ProcessCandidate[]>([]);
  const [samplePeriod,setSamplePeriod]=useState(1000);
  const selectedPid=processChoice?.serial===serial&&processChoice.pkg===packageName?processChoice.pid:undefined;
  const [pendingStart, setPendingStart] = useState<string | null>(null);
  const pendingStartRef = useRef<string | null>(null);
  const startTiming = useRef<UIStartTiming|null>(null);
  if(!startTiming.current)startTiming.current=new UIStartTiming();
  const logStartTiming=useCallback((timing:StartTiming)=>{
    // Diagnostics are best effort and must not delay or fail a capture.
    void core.recordStartTiming(timing).catch(()=>{});
  },[core]);
  useEffect(()=>{const timing=startTiming.current!.observe(s);if(timing)logStartTiming(timing);},[s,logStartTiming]);
  const selectionGeneration = useRef(0);
  const [records, setRecords] = useState<RecordInfo[]>([]);
  const [historyFilter, setHistoryFilter] = useState('');
  const [historyIntegrity,setHistoryIntegrity]=useState(''),[historyFrom,setHistoryFrom]=useState(''),[historyTo,setHistoryTo]=useState(''),[historyTag,setHistoryTag]=useState('');
  const [historyOffset,setHistoryOffset]=useState(0),[historyTotal,setHistoryTotal]=useState(0);
  const [compareSearch,setCompareSearch]=useState(''),[compareOffset,setCompareOffset]=useState(0);
  const [compareRecords,setCompareRecords]=useState<RecordInfo[]>([]),[compareTotal,setCompareTotal]=useState(0);
  const [retryPreparation,setRetryPreparation]=useState(0);
  const deviceStatus=devices.find(d=>d.serial===serial)?.state;
  const preparationRef=useRef({running,pendingStart});preparationRef.current={running,pendingStart};
  const previousSerial=useRef('');
  const recordGeneration=useRef(0);
  const [detail, setDetail] = useState<RecordDetail | null>(null);
  const [recordPage, setRecordPage] = useState(0);
  const [pageOffsets,setPageOffsets]=useState([0]);
  const [appliedRange, setAppliedRange] = useState<{from_ms:number;to_ms:number}|undefined>();

  const [compareA, setCompareA] = useState('');
  const [compareFrom,setCompareFrom]=useState('0');
  const [compareTo,setCompareTo]=useState('');
  const [compareStatistic,setCompareStatistic]=useState('auto');
  const [comparisonExport,setComparisonExport]=useState(false);
  const [comparison, setComparison] = useState<Comparison[] | null>(null);
  const [jobs, setJobs] = useState<ExportJob[]>([]);
  const [auxJobs,setAuxJobs]=useState<AuxJob[]>([]);
  const [showExport, setShowExport] = useState(false);
  const [savedMessage, setSavedMessage] = useState('');
  const [exitMode,setExitMode] = useState('wait');
  const act = useCallback(async (name: string, action: () => Promise<void>) => {
    setError(null); setBusy(name);
    try { await action(); } catch (e) { setError(errorText(e)); }
    finally { setBusy(current => current === name ? null : current); }
  }, []);
  useEffect(() => { void core.start(); }, [core]);

  useEffect(() => {
    if (!state.connected || running) return;
    let live = true;
    let pending = false;
    const update = async () => {
      if (pending) return;
      pending = true;
      try {
        const result = await core.command<{devices: Device[]}>('list_devices');
        if (live) { setDevices(result.devices); setSerial(current => current || (result.devices.length === 1 ? result.devices[0].serial : '')); }
      } catch { /* Host status owns connection errors; polling never fakes device success. */ }
      finally { pending = false; }
    };
    void update(); const timer = setInterval(() => void update(), 3000);
    return () => { live = false; clearInterval(timer); };
  }, [core, state.connected, running]);

  useEffect(() => {
    if (!serial || !state.connected) return;
    let live=true,pending=false,complete=false;
    if(previousSerial.current!==serial){previousSerial.current=serial;setApps([]);setPackageName('');}
    const update=async()=>{
      if(!live||pending||complete||preparationRef.current.running||preparationRef.current.pendingStart)return;
      pending=true;
      try{
        const result=await core.command<{apps:AppInfo[];foreground_package:string;foreground_packages?:string[]}>('list_apps',{serial,...(includeSystem?{include_system:true}:{})});
        if(live){setForegroundApps(result.foreground_packages??[result.foreground_package]);setApps(result.apps);setPackageName(current=>result.apps.some(a=>a.package===current)?current:result.apps.some(a=>a.package===result.foreground_package)?result.foreground_package:'');complete=true;setError(null);}
      }catch(e){if(live)setError(errorText(e));}finally{pending=false;}
    };
    void update();const timer=setInterval(()=>void update(),3000);
    return()=>{live=false;clearInterval(timer);};
  },[serial,deviceStatus,core,state.connected,retryPreparation,includeSystem]);

  useEffect(() => {
    if (!serial || !packageName || !state.connected) return;
    const generation=++selectionGeneration.current;
    setProcessCandidates([]);
    let live=true,pending=false,complete=false;
    const update=async()=>{
      if(!live||pending||complete||preparationRef.current.running||preparationRef.current.pendingStart)return;
      pending=true;setRecheckingTarget(true);
      try{
        await core.command('select_target',{serial,package:packageName,...(selectedPid?{pid:selectedPid}:{})});
        if(live&&selectionGeneration.current===generation&&!preparationRef.current.running){complete=true;if(live)setError(null);}
      }catch(e){if(live&&generation===selectionGeneration.current){setError(errorText(e));const failure=e as {code?:string;candidates?:ProcessCandidate[]};if(failure?.code==='ambiguous_process'&&failure.candidates){setProcessCandidates(failure.candidates);complete=true;}}}finally{pending=false;if(live)setRecheckingTarget(false);}
    };
    void update();const timer=setInterval(()=>void update(),3000);
    return()=>{live=false;setRecheckingTarget(false);clearInterval(timer);};
  },[processChoice,selectedPid,serial,packageName,deviceStatus,core,state.connected,retryPreparation]);

  const refreshHistory = useCallback(async () => {
    const result = await core.command<{records:RecordInfo[];total:number}>('list_history', {offset:historyOffset,limit:100,query:historyFilter,...(historyIntegrity||historyFrom||historyTo||historyTag?{filters:{integrity:historyIntegrity,date_from:historyFrom,date_to:historyTo,tag:historyTag}}:{})});
    setRecords(result.records);setHistoryTotal(result.total);
  }, [core,historyOffset,historyFilter,historyIntegrity,historyFrom,historyTo,historyTag]);
  useEffect(() => { if ((page === 'history'||page==='compare') && state.connected) void act('history', refreshHistory); }, [page,state.connected,act,refreshHistory]);
  useEffect(()=>{
    if((page!=='history'&&page!=='compare')||!state.connected||!detail)return;
    let live=true;
    void core.command<{records:RecordInfo[];total:number}>('list_history',{offset:compareOffset,limit:100,query:compareSearch}).then(r=>{if(live){setCompareRecords(r.records);setCompareTotal(r.total);}}).catch(e=>{if(live)setError(errorText(e));});
    return()=>{live=false;};
  },[page,state.connected,detail?.record.id,core,compareOffset,compareSearch]);
  useEffect(() => {
    if (s?.export_jobs) setJobs(old=>{const next=s.export_jobs.map(j=>({...old.find(v=>v.id===j.id),...j}));return JSON.stringify(old)===JSON.stringify(next)?old:next;});
  }, [s?.export_jobs]);
  useEffect(()=>{
    const recovered:AuxJob[]=[...(s?.archive_jobs??[]).map(j=>({...j,type:'archive' as const})),...(s?.maintenance_jobs??[]).map(j=>({...j,type:'maintenance' as const}))];
    if(recovered.length)setAuxJobs(old=>{const ids=new Set(recovered.map(j=>j.id));const next=[...old.filter(j=>!ids.has(j.id)),...recovered.map(j=>({...old.find(v=>v.id===j.id),...j}))];return JSON.stringify(old)===JSON.stringify(next)?old:next;});
  },[s?.archive_jobs,s?.maintenance_jobs]);
  useEffect(() => {
    if (!state.connected || !jobs.some(j => !['succeeded','failed','cancelled'].includes(j.status)||(j.status==='succeeded'&&!j.html_path))) return;
    let alive = true; let pending = false;
    const timer = setInterval(async () => {
      if (pending) return;
      pending = true;
      try { const updates = await Promise.all(jobs.map(j => ['succeeded','failed','cancelled'].includes(j.status)&&!(j.status==='succeeded'&&!j.html_path) ? Promise.resolve(j) : core.command<ExportJob>('get_export',{job_id:j.id}))); if (alive) setJobs(updates); }
      catch (e) { if (alive) setError(errorText(e)); }
      finally { pending = false; }
    }, 1000);
    return () => { alive=false; clearInterval(timer); };
  }, [jobs,core,state.connected]);

  useEffect(()=>{const op=s?.start_operation;if(op&&['failed','timed_out'].includes(op.status))setError(op.reason??'启动失败');},[s?.start_operation?.start_operation_id,s?.start_operation?.status]);
  const capMap = useMemo(() => new Map((s?.capabilities ?? []).map(c => [c.id,c])), [s?.capabilities]);
  const unavailable = selected.filter(id => capMap.get(id)?.state==='unsupported');
  const selectedDevice = devices.find(d => d.serial === serial);
  const startReason = !state.connected ? '采集服务尚未连接' : !serial || !packageName ? '请选择设备和应用' : (busy||recheckingTarget||processCandidates.length) ? '请等待目标核实或选择应用实例' : !selected.length ? '至少选择一项采集指标' : targetFps.trim() && !(Number(targetFps)>0 && Number(targetFps)<=480) ? '目标帧率应大于 0 且不超过 480' : (strictStart || selected.length===1) && selected.includes('slow_frames') && (!targetFps.trim() || expectation==='on_demand') ? '工具慢帧需要目标帧率，且画面更新预期不能为按需更新' : !s?.allowed_actions.start?.enabled ? s?.allowed_actions.start?.reason || '准备条件尚未满足' : '';
  const start = async () => {
    if (startReason || pendingStartRef.current) return;
    const operation = crypto.randomUUID();
    for(const timing of startTiming.current!.begin(operation,s!.core_instance_id))logStartTiming(timing);
    ++recordGeneration.current;++summaryGeneration.current;
    setNewTest(false);setDetail(null);setRangeSummary(null);setAppliedRange(undefined);
    pendingStartRef.current = operation; setPendingStart(operation);
    setError(null);
    try {
      await core.command('start', {name:testName.trim() || `性能测试 ${new Date().toLocaleString('zh-CN')}`,selected_metrics:selected,sample_period_ms:samplePeriod,startup_mode:strictStart?'strict':'available',target_fps:targetFps ? Number(targetFps) : null,update_expectation:expectation,statistics_thresholds:{fps_low:fpsLow,rules:thresholdRules},attachments:attachmentOptions}, {startOperationId:operation});
      setRecentTargets(old=>{const next=[{serial,package:packageName},...old.filter(t=>t.serial!==serial||t.package!==packageName)].slice(0,8);savePreference('recent-targets',next);return next;});
    }
    catch(e) { const timing=startTiming.current!.requestError(operation);if(timing)logStartTiming(timing);setError(errorText(e)); }
    finally { if (pendingStartRef.current === operation) { pendingStartRef.current=null; setPendingStart(null); } }
  };
  const stop = () => act('stop', async () => { await core.command('stop',{}, {sessionId:s?.session?.id}); });
  const cancel = () => act('cancel', async () => {
    const operation = pendingStartRef.current ?? s?.start_operation?.start_operation_id ?? s?.session?.start_operation_id;
    if (operation) await core.command('cancel_start',{}, {startOperationId:operation});
  });
  const markerPending=useRef(false),lastMarkClick=useRef(0);
  const mark = async () => {
    if(markerPending.current||performance.now()-lastMarkClick.current<350||s?.lifecycle!=='recording'||!state.connected)return;
    markerPending.current=true;lastMarkClick.current=performance.now();
    try{await act('marker',async()=>{await core.command('mark_scene',changeConditions?{conditions:nextConditions}:{},{sessionId:s.session?.id});setChangeConditions(false);});}
    finally{markerPending.current=false;}
  };
  const openRecord = async (id: string, offset = 0, range?: {from_ms:number;to_ms:number}) => {
    const request=++recordGeneration.current;++summaryGeneration.current;setSummaryPending(false);
    if(summaryQuery.current){void core.command('cancel_query',{query_id:summaryQuery.current.id}).catch(()=>{});summaryQuery.current=null;}
    const result = await core.command<RecordDetail>('read_record',{record_id:id,offset,limit:200,...(range ? {interval:range} : {})});
    if(request!==recordGeneration.current)return;
    setDetail(result);setRecordPage(offset);setPageOffsets(old=>offset===0?[0]:old.includes(offset)?old.slice(0,old.indexOf(offset)+1):[...old,offset]);setAppliedRange(range);setComparison(null);setComparisonExport(false);setShowExport(false);setRangeSummary(result.summary);setSummaryFor(range);setSummaryRecord(id);
  };
  const registerJob=async(id:string,type:AuxJob['type'])=>{
    const job=await core.command<Omit<AuxJob,'type'>>(type==='archive'?'get_archive':'get_maintenance',{job_id:id});
    setAuxJobs(old=>[...old.filter(j=>j.id!==id),{...job,type}]);
  };
  const comparisonPayload=()=>({record_a:compareA,record_b:detail?.record.id,...(compareTo?{interval_a:{from_ms:Number(compareFrom)*1000,to_ms:Number(compareTo)*1000}}:{}),...(appliedRange?{interval_b:appliedRange}:{}),options:{...(compareStatistic==='auto'?{}:{statistic:compareStatistic}),thresholds:{fps:{kind:'relative',direction:['fps_stddev','fps_variance','fps_interquartile_range','fps_below_threshold_ratio','fps_drop_per_hour'].includes(compareStatistic)?'lower_is_better':'higher_is_better',max_regression:regression}}}});
  const beginExport = () => act('export', async () => {
    if (!detail) return;
    let payload:Record<string,unknown>=comparisonExport?{...comparisonPayload(),include_screenshots:includeShots,include_device_logs:includeLogs}:{record_id:detail.record.id,include_screenshots:includeShots,include_device_logs:includeLogs,...(appliedRange?{interval:appliedRange}:{})};
    if(exportSelection.enabled){if(!exportSelection.b||(comparisonExport&&!exportSelection.a))throw new Error('请等待两侧 Label 读取完成并选择初始范围');delete payload.interval;delete payload.interval_a;delete payload.interval_b;payload={...payload,selected_only:exportSelection.selectedOnly,...(comparisonExport?{selection_a:exportSelection.a,selection_b:exportSelection.b}:{selection:exportSelection.b})};}
    const response = await core.command<{job_id:string}>(comparisonExport?'export_comparison':'export_report',payload);
    const job = await core.command<ExportJob>('get_export',{job_id:response.job_id});
    setJobs(old=>[...old.filter(j=>j.id !== job.id),job]);
    setShowJobs(true);
    setSavedMessage('正在生成报告，完成后可打开报告或所在文件夹。');
  });
  const diagnostics = error || state.error;
  const locked = running || !!pendingStart;
  const selectedLive = operationPreparing?s?.start_operation?.requested_metrics??selected:pendingStart?selected:s?.session?.selected_metrics??[];
  const liveMetrics = projectMetrics(Object.fromEntries(Object.entries(s?.metrics??{}).filter(([id])=>selectedLive.includes(id))));
  const liveLabels = componentLabels(liveMetrics,names);
  const historyIds = detail ? summaryIds(detail.summary) : [];
  const historyLabels = detail ? componentLabels(detail.summary.metrics,names) : names;
  const liveSeries = Object.keys(liveMetrics).filter(id=>liveMetrics[id].numeric!==false&&typeof liveMetrics[id].value!=='string');
  const historySeries = historyIds.filter(id=>!historyIds.some(child=>detail?.summary.metrics[child]?.parent_metric_id===id)&&detail?.summary.metrics[id]?.numeric!==false);

  const canStop = state.connected && !!s?.allowed_actions.stop?.enabled;
  const lifecycleText = operationPreparing?'采集准备中':s ? lifecycleNames[s.lifecycle] : '正在连接采集服务';


  const [sidebarWidth,setSidebarWidth]=useState(()=>preference('sidebar-width',window.innerWidth>=1600?300:240));
  const [collapsed,setCollapsed]=useState(()=>preference('sidebar-collapsed',window.innerWidth<560));
  const [showJobs,setShowJobs]=useState(false);
  const [newTest,setNewTest]=useState(false),[rangeSummary,setRangeSummary]=useState<Summary|null>(null),[summaryPending,setSummaryPending]=useState(false);
  const [fpsLow,setFpsLow]=useState(()=>preference('fps-low',55)),[regression,setRegression]=useState(()=>preference('fps-regression',5));
  const [thresholdRules,setThresholdRules]=useState<ThresholdRule[]>(()=>preference('absolute-thresholds',[]));
  const [templateName,setTemplateName]=useState(''),[templates,setTemplates]=useState<Record<string,string[]>>(()=>preference('capture-templates',{}));
  const [summaryFor,setSummaryFor]=useState<TimeRange>();const [summaryRecord,setSummaryRecord]=useState('');const summaryQuery=useRef<{id:string;manual:boolean}|null>(null);
  const summaryGeneration=useRef(0);const endedLoaded=useRef('');
  const showingLive=page==='prepare'&&locked;
  const showingResult=!!detail&&(page==='history'||page==='compare'||(page==='prepare'&&!newTest&&s?.lifecycle==='ended'));
  const preparing=showingLive&&(operationPreparing||s?.lifecycle==='starting'||!!pendingStart);
  const currentElapsedMs=operationPreparing||pendingStart?0:s?.session?.elapsed_ms??0;
  const statusSession=!pendingStart&&!newTest&&(!s?.start_operation||s.start_operation.start_operation_id===s.session?.start_operation_id)?s?.session:undefined;
  const recordId=showingLive?(preparing?undefined:s?.session?.id):showingResult?detail?.record.id:undefined;
  const [editingLabel,setEditingLabel]=useState<{label:SceneLabel;recordId:string;revision:string}|null>(null);
  const canEditLabel=state.connected&&showingLive&&s?.lifecycle==='recording';
  useEffect(()=>setEditingLabel(null),[recordId,canEditLabel]);
  const recordDuration=showingLive?s?.session?.elapsed_ms??0:showingResult&&detail?Math.max(0,relativeMilliseconds(detail.record.end_host_ns,detail.record.actual_start_host_ns??'0')??0):0;
  const selectRange=async(range?:TimeRange)=>{
    if(!recordId)return;const current=++summaryGeneration.current;setAppliedRange(range);setComparison(null);setSummaryPending(true);
    if(summaryQuery.current)void core.command('cancel_query',{query_id:summaryQuery.current.id}).catch(()=>{});const queryId=crypto.randomUUID();summaryQuery.current={id:queryId,manual:true};
    try{const result=await core.command<{summary:Summary;query_id:string;actual_interval?:TimeRange}>('query_range_summary',{record_id:recordId,...(range?{interval:range}:{}),query_id:queryId});if(current===summaryGeneration.current){const actual=range?(result.actual_interval??range):undefined;setAppliedRange(actual);setRangeSummary(result.summary);setSummaryFor(actual);setSummaryRecord(recordId);setFetchedStable(!!actual&&actual.to_ms<=currentElapsedMs-3000);}}
    catch(e){if(current===summaryGeneration.current)setError(errorText(e));}finally{if(summaryQuery.current?.id===queryId)summaryQuery.current=null;if(current===summaryGeneration.current)setSummaryPending(false);}
  };
  const stableSelection=!!appliedRange&&appliedRange.to_ms<=currentElapsedMs-3000;
  const [fetchedStable,setFetchedStable]=useState(false);
  const settledSummary=fetchedStable&&stableSelection&&summaryRecord===recordId&&summaryFor?.from_ms===appliedRange?.from_ms&&summaryFor?.to_ms===appliedRange?.to_ms;
  useEffect(()=>{
    if(!showingLive||!recordId||settledSummary)return;let alive=true,inFlight=false;let queryId:string|undefined;
    const refresh=async()=>{
      // Live polling keeps the displayed result stable and yields to manual queries.
      if(inFlight||summaryQuery.current?.manual)return;inFlight=true;const current=++summaryGeneration.current;queryId=crypto.randomUUID();summaryQuery.current={id:queryId,manual:false};
      try{const result=await core.command<{summary:Summary}>('query_range_summary',{record_id:recordId,...(appliedRange?{interval:appliedRange}:{}),query_id:queryId});if(alive&&current===summaryGeneration.current){setRangeSummary(result.summary);setSummaryFor(appliedRange);setSummaryRecord(recordId);setFetchedStable(stableSelection);}}
      catch(e){if(alive&&current===summaryGeneration.current)setError(errorText(e));}
      finally{inFlight=false;if(summaryQuery.current?.id===queryId)summaryQuery.current=null;}
    };
    const first=setTimeout(()=>void refresh(),250);const timer=setInterval(()=>void refresh(),2000);
    return()=>{alive=false;clearTimeout(first);clearInterval(timer);if(queryId){void core.command('cancel_query',{query_id:queryId}).catch(()=>{});if(summaryQuery.current?.id===queryId)summaryQuery.current=null;}};
  },[core,recordId,showingLive,settledSummary,stableSelection,appliedRange?.from_ms,appliedRange?.to_ms]);
  useEffect(()=>{if(!operationPreparing&&!pendingStart&&s?.lifecycle==='ended'&&s.persistence==='committed'&&s.session&&!newTest&&endedLoaded.current!==s.session.id){endedLoaded.current=s.session.id;void act('saved-result',()=>openRecord(s.session!.id));}},[s?.lifecycle,s?.persistence,s?.session?.id,newTest,operationPreparing,pendingStart]);
  const analysisSummary=rangeSummary??(showingResult?detail?.summary??null:null);
  const refreshDetail=async()=>{if(detail){await refreshHistory();await openRecord(detail.record.id,recordPage,appliedRange);}};
  const workingMetrics=showingLive?Array.from(new Set([...selectedLive.filter(id=>!['battery','cpu_frequency','system_network'].includes(id)),...liveSeries])):showingResult?historySeries:selected;
  const workingLabels=showingLive?liveLabels:showingResult?historyLabels:names;

  return <div className={`app-shell workstation inspector-open ${collapsed?'sidebar-collapsed':''}`} style={{'--sidebar-width':`${sidebarWidth}px`} as CSSProperties}>
{state.closeRequested&&<div className="modal-backdrop"><section className="exit-dialog" role="dialog" aria-modal="true" aria-labelledby="exit-title" onKeyDown={e=>{if(e.key==='Escape')core.continueWorking();if(e.key==='Tab'){const items=Array.from(e.currentTarget.querySelectorAll<HTMLElement>('button,input'));const first=items[0],last=items[items.length-1];if(e.shiftKey&&document.activeElement===first){e.preventDefault();last?.focus();}else if(!e.shiftKey&&document.activeElement===last){e.preventDefault();first?.focus();}}}}><h2 id="exit-title">退出 PerfCat</h2><p>{running?'测试仍在进行。结束并确认本地保存后，程序才会退出。':'退出前处理尚未结束的导出任务。'}</p>{[...jobs,...auxJobs].some(j=>!['succeeded','failed','cancelled'].includes(j.status))&&<fieldset><legend>导出任务</legend><label><input type="radio" name="exitMode" checked={exitMode==='wait'} onChange={()=>setExitMode('wait')}/>等待后台任务完成</label><label><input type="radio" name="exitMode" checked={exitMode==='cancel'} onChange={()=>setExitMode('cancel')}/>取消导出，等待维护后退出</label></fieldset>}<div className="actions"><button autoFocus onClick={()=>core.continueWorking()}>继续使用</button><button className="primary" disabled={busy==='exit'} onClick={()=>void act('exit',async()=>{if(exitMode==='cancel'){for(const job of jobs.filter(j=>!['succeeded','failed','cancelled'].includes(j.status)))await core.command('cancel_export',{job_id:job.id});for(const job of auxJobs.filter(j=>j.type==='archive'&&!['succeeded','failed','cancelled'].includes(j.status)))await core.command('cancel_archive',{job_id:job.id});}await core.requestExit();})}>{running?'结束并保存后退出':exitMode==='cancel'?'取消导出并退出':'完成后退出'}</button></div></section></div>}

    <header className="workstation-topbar"><a className="workstation-brand" href="#main">P<span>PerfCat</span></a><nav aria-label="主导航"><button className={page==='prepare'?'selected':''} onClick={()=>setPage('prepare')}>当前测试</button><button className={page==='history'?'selected':''} onClick={()=>setPage('history')}>本地测试记录</button><button className={page==='compare'?'selected':''} onClick={()=>setPage('compare')}>对比分析</button></nav><span className="global-session">{running?`${lifecycleText} · ${duration(currentElapsedMs)}`:'所有数据保存本地'}</span>{running&&page!=='prepare'&&<button onClick={()=>setPage('prepare')}>返回当前测试</button>}<button onClick={()=>setPage('diagnostics')}>设置与诊断</button></header>
    <aside className="target-sidebar" aria-label={page==='prepare'?'设备与采集设置':'本地记录'}><div className="sidebar-heading"><b>{page==='prepare'?'设备与应用':'本地记录'}</b><button onClick={()=>{setCollapsed(v=>!v);savePreference('sidebar-collapsed',!collapsed);}}>{collapsed?'展开':'收起侧栏'}</button></div><div className="sidebar-content">
    {page==='prepare'?<fieldset disabled={locked} className="target-fields">{locked?<section className="panel frozen-target"><h3>本次采集目标</h3><b>{s?.target?.model??'设备信息待确认'}</b><p title={s?.target?.package??undefined}>{s?.target?.package??packageName}</p><p>Android {s?.target?.android_version??'未知'} · v{s?.target?.version_name??'未知'}</p><span className="badge available">{preparing?'正在准备所选指标':'正在采集所选指标'}</span></section>:<><section className="panel target-panel"><h3>设备与应用</h3><label>设备（USB / Wi-Fi）<select value={serial} onChange={e=>{++selectionGeneration.current;setProcessChoice(undefined);setProcessCandidates([]);setSerial(e.target.value);setPackageName('');setApps([]);setDetail(null);}} disabled={!state.connected||!!busy}><option value="">{devices.length?'选择一台设备':'尚未发现设备'}</option>{devices.map(d=>d.transports&&d.transports.length>1?<optgroup key={d.serial} label={d.model||"Android 设备"}>{d.transports.map(d=><option key={d.serial} value={d.serial}>{d.model || 'Android 设备'} · {d.serial.includes(':')||d.serial.includes('._tcp')?'Wi-Fi':'USB'} · {d.serial.slice(-8)}{d.state==='device'?'':` · ${d.state==='unauthorized'?'请在手机授权':'离线'}`}</option>)}</optgroup>:<option key={d.serial} value={d.serial}>{d.model || 'Android 设备'} · {d.serial.includes(':')||d.serial.includes('._tcp')?'Wi-Fi':'USB'} · {d.serial.slice(-8)}{d.state==='device'?'':` · ${d.state==='unauthorized'?'请在手机授权':'离线'}`}</option>)}</select></label>
              {!devices.length&&<div className="device-empty"><div className="phone-outline" aria-hidden="true"/><b>连接手机并开启 USB 调试</b><p>使用数据线连接，在手机弹窗中允许 USB 调试。连接后会自动检查。</p></div>}
              {selectedDevice?.state==='unauthorized'&&<Notice tone="warning">请在手机上允许 USB 调试，随后自动复查。</Notice>}
              <details className="recent-targets"><summary>最近使用的目标</summary>{recentTargets.filter(t=>t.serial===serial).map(t=><button key={t.package} disabled={!!busy||!apps.some(a=>a.package===t.package)} onClick={()=>setPackageName(t.package)}>{t.package}</button>)}{!recentTargets.some(t=>t.serial===serial)&&<p className="subtle">完成一次测试后保留本机最近目标。</p>}</details><label className="inline-choice"><input type="checkbox" checked={includeSystem} onChange={e=>setIncludeSystem(e.target.checked)}/>包含系统应用</label><label>查找应用<input value={appSearch} onChange={e=>setAppSearch(e.target.value)} placeholder="应用名称或包名" disabled={!apps.length}/></label><label>被测应用<select value={packageName} onChange={e=>{++selectionGeneration.current;setProcessChoice(undefined);setPackageName(e.target.value);}} disabled={!apps.length||!!busy}><option value="">选择正在运行的应用</option>{apps.filter(a=>a.package===packageName||`${a.name} ${a.package}`.toLowerCase().includes(appSearch.toLowerCase())).map(a=><option key={a.package} value={a.package}>{a.name && a.name!==a.package?`${a.name} · `:''}{a.package}{foregroundApps.includes(a.package)?' · 前台':''}</option>)}</select></label>
              {processCandidates.length>0&&<label>选择应用实例<select value="" onChange={e=>setProcessChoice({serial,pkg:packageName,pid:e.target.value})}><option value="">选择进程</option>{processCandidates.map(p=><option key={p.pid} value={p.pid}>PID {p.pid} · UID {p.uid} · 用户 {p.user_id}</option>)}</select></label>}
              {recheckingTarget&&<p role="status">正在核实目标进程…</p>}
              {serial&&<BatteryApiControl key={serial} core={core} serial={serial} disabled={!state.connected||!!busy}/>}
              <WirelessConnection core={core} serial={serial} disabled={!state.connected||!!busy} onConnected={value=>{setSerial(value);setPackageName('');setApps([]);setDetail(null);void core.command<{devices:Device[]}>('list_devices').then(r=>setDevices(r.devices)).catch(e=>setError(errorText(e)));}}/>
              {s?.target&&<div className="target-facts"><span>当前目标</span><b>{s.target.package}</b><small>Android {s.target.android_version || '未知'} · v{s.target.version_name || '未知'} · {s.target.abi || 'ABI 待确认'}</small></div>}
              <WindowSelection target={s?.frame_target} disabled={!!busy||!state.connected} onSelect={layer=>void act('window',async()=>{await core.command('select_window',{layer_name:layer});})}/>
              {busy==='apps'||busy==='probe'?<p className="loading" role="status">正在检查设备、应用与可用指标…</p>:serial&&<button onClick={()=>void act('probe',async()=>{if(!s?.target){setRetryPreparation(n=>n+1);return;}await core.command('probe');})} disabled={!state.connected}>重新检查能力</button>}
            </section></>}<section className="panel capture-panel"><div className="panel-heading"><h3>本次采集指标</h3><span className="subtle">已选择 {(locked?selectedLive:selected).length} 项</span></div><div className="presets"><button onClick={()=>setSelected(framePreset)} aria-pressed={selected.join()===framePreset.join()}>帧与资源测试</button><button onClick={()=>setSelected(resourcePreset)} aria-pressed={selected.join()===resourcePreset.join()}>仅资源测试</button></div>
              <div className="capability-list">{Array.from(new Set([...framePreset,'app_cpu_normalized','app_pss',...(s?.capabilities??[]).map(c=>c.id)])).filter(id=>!locked||selectedLive.includes(id)).map(id=>{const c=capMap.get(id);const inactive=locked&&!!statusSession&&s?.metrics[id]?.health==='not_applicable';const detailText=inactive?s?.metrics[id]?.reason:c?c.available?capabilityTiming(id,c.period_ms===1000?(locked?s?.session?.sample_period_ms??1000:samplePeriod):c.period_ms,c.unit):c.reason:'';return <label key={id} className={`capability ${c?.available?'':'unavailable'}`}><input type="checkbox" checked={(locked?selectedLive:selected).includes(id)} onChange={e=>setSelected(old=>e.target.checked?[...old,id]:old.filter(x=>x!==id))}/><div><b>{c?.name||names[id]||id}</b>{detailText&&<small>{detailText}</small>}</div><span className={`badge ${!inactive&&c?.available?'available':''}`}>{inactive?'未启用':c?.state==='checking'?'检查中':c?.available?'可用':c?.state==='unsupported'?'不可用':c?.state==='transient_error'?'检查失败':'待检查'}</span></label>;})}</div>
              {!locked&&serial&&s?.capabilities.some(c=>!c.available&&(c.id.startsWith('battery_')||c.reason?.includes('辅助 APK')))&&<a href="#battery-api-control">检查 / 安装辅助 APK</a>}
              {!locked&&!!s?.capabilities.length&&!!unavailable.length&&<Notice tone="warning"><div><b>所选指标中有 {unavailable.length} 项当前不可用</b><p>{strictStart?'严格模式要求全部所选指标可用。':`其余 ${selected.length-unavailable.length} 项会在开始时检查，缺失原因会保留到记录和报告。`}</p></div><button onClick={()=>setSelected(old=>old.filter(id=>!unavailable.includes(id)))}>移除不可用项</button></Notice>}
            </section><section className="panel"><h3>测试信息</h3><div className="details-form"><label>资源采样周期<select value={samplePeriod} onChange={e=>setSamplePeriod(Number(e.target.value))}>{[500,1000,2000].map(ms=><option key={ms} value={ms}>{ms} ms</option>)}</select></label><label>测试名称<input value={testName} onChange={e=>setTestName(e.target.value)} placeholder="留空时自动生成" maxLength={200}/></label><label>目标帧率<input type="number" min="1" max="480" step="1" value={targetFps} onChange={e=>setTargetFps(e.target.value)} placeholder="未知"/></label><label>画面更新预期<select value={expectation} onChange={e=>setExpectation(e.target.value)}><option value="unknown">未知</option><option value="continuous">持续更新</option><option value="on_demand">按需更新 / 静止画面</option></select></label></div></section>
    <label className="inline-choice"><input type="checkbox" checked={strictStart} onChange={e=>setStrictStart(e.target.checked)}/>严格模式：全部所选指标可用并就绪后开始</label>
    <ThresholdSettings rules={thresholdRules} onChange={rules=>{setThresholdRules(rules);savePreference('absolute-thresholds',rules);}}/><AttachmentSettings freeSpace={freeSpace} value={locked&&statusSession?.attachment_config?statusSession.attachment_config as AttachmentOptions:attachmentOptions} onChange={setAttachmentOptions}/><details className="local-templates"><summary>本地采集模板</summary><label>模板名称<input value={templateName} onChange={e=>setTemplateName(e.target.value)} maxLength={80}/></label><button disabled={!templateName.trim()} onClick={()=>{const next={...templates,[templateName.trim()]:selected};setTemplates(next);savePreference('capture-templates',next);}}>保存当前选择</button>{Object.entries(templates).map(([name,ids])=><button key={name} onClick={()=>setSelected(ids)}>{name}</button>)}</details><details className="threshold-settings"><summary>统计阈值模板</summary><label>FPS 低值门限<input type="number" min={1} max={480} value={fpsLow} onChange={e=>{const v=Number(e.target.value);setFpsLow(v);savePreference('fps-low',v);}}/></label><p>固定完整 1 秒桶，低于门限的有效时间占比。</p></details>
    </fieldset>:<><div className="history-toolbar"><input aria-label="搜索测试记录" placeholder="名称、设备、应用、版本或标签" value={historyFilter} onChange={e=>{setHistoryFilter(e.target.value);setHistoryOffset(0);}}/><span className="subtle">记录与报告保留在本地</span></div>
          <details className="history-filters"><summary>日期、标签与完整性</summary><label>创建日期起<input type="date" value={historyFrom} onChange={e=>{setHistoryFrom(e.target.value);setHistoryOffset(0);}}/></label><label>创建日期止<input type="date" value={historyTo} onChange={e=>{setHistoryTo(e.target.value);setHistoryOffset(0);}}/></label><label>标签筛选<input value={historyTag} onChange={e=>{setHistoryTag(e.target.value);setHistoryOffset(0);}}/></label><label>完整性<select value={historyIntegrity} onChange={e=>{setHistoryIntegrity(e.target.value);setHistoryOffset(0);}}><option value="">全部</option><option value="complete">完整</option><option value="with_gaps">含缺口</option><option value="partial_corruption">部分损坏</option></select></label><p className="subtle">旧记录未记录创建日期时保留未知，不推算日期。</p></details><ImportRecord core={core} disabled={running||!state.connected} register={registerJob}/>
          {records.filter(r=>r.persistence==='failed').map(r=><RecoverRecord key={r.id} core={core} record={r} onJob={id=>registerJob(id,'maintenance')} onPreserved={refreshHistory}/>)}
          {!records.length?<section className="panel empty-state"><h3>还没有已保存的测试记录</h3><p>连接设备完成一次测试，保存后即可在这里回放。</p><button onClick={()=>setPage('prepare')}>开始一次测试</button></section>:<div className="record-list">{records.map(r=><button key={r.id} disabled={r.lifecycle!==undefined&&r.lifecycle!=='ended'} title={r.lifecycle==='ended'?r.name:'当前测试尚未保存，请返回当前测试'} className={`record-row ${detail?.record.id===r.id?'chosen':''}`} onClick={()=>void act('record',()=>openRecord(r.id))}><div><b>{r.name}</b><span>{r.target?.model} · {r.target?.package} · v{r.target?.version_name || '未知'}</span></div><div><span className="badge">{integrityNames[r.integrity]||'待确认'}</span><small>{r.selected_metrics?.length || 0} 项指标 · {r.sample_count ?? '—'} 条采样</small></div><span aria-hidden="true">→</span></button>)}</div>}
          {historyTotal>0&&<div className="pagination"><button disabled={!historyOffset||!!busy} onClick={()=>setHistoryOffset(n=>Math.max(0,n-100))}>上一页记录</button><span>第 {Math.floor(historyOffset/100)+1} 页 · 共 {historyTotal} 条</span><button disabled={historyOffset+records.length>=historyTotal||!!busy} onClick={()=>setHistoryOffset(n=>n+100)}>下一页记录</button></div>}
</>}
    </div><div className="sidebar-path" title={s?.save_directory}>{s?.save_directory||'开始测试前请选择本地保存目录'}</div></aside>
    {!collapsed&&<div className="sidebar-resizer" role="separator" aria-label="目标侧栏宽度" aria-orientation="vertical" aria-valuenow={sidebarWidth} aria-valuemin={200} aria-valuemax={440} tabIndex={0} onPointerDown={e=>e.currentTarget.setPointerCapture(e.pointerId)} onPointerMove={e=>{if(e.currentTarget.hasPointerCapture(e.pointerId))setSidebarWidth(Math.max(200,Math.min(440,e.clientX)));}} onPointerUp={()=>savePreference('sidebar-width',sidebarWidth)} onKeyDown={e=>{if(e.key==='ArrowLeft'||e.key==='ArrowRight'){const width=Math.max(200,Math.min(440,sidebarWidth+(e.key==='ArrowRight'?10:-10)));setSidebarWidth(width);savePreference('sidebar-width',width);e.preventDefault();}}}/>}
    {editingLabel&&canEditLabel&&editingLabel.recordId===recordId&&<LabelEditor label={editingLabel.label} onClose={()=>setEditingLabel(null)} onSave={async(name,color)=>{
      if(!canEditLabel||!recordId)throw new Error('采集已结束，报告为只读。');
      await core.command('edit_scene',{record_id:recordId,marker_id:editingLabel.label.id,expected_metadata_revision:editingLabel.revision,name,color},{sessionId:recordId});
    }}/>}
    <main id="main" className="workbench">
      <div className="session-toolbar"><div className="session-heading"><h2>{operationPreparing||pendingStart?'采集准备中':showingLive?statusSession?.name:showingResult?detail?.record.name:page==='compare'?'A / B 对比分析':page==='history'?'本地测试记录':page==='diagnostics'?'设置与诊断':'开始一次测试'}</h2><span title={s?.target?.package??undefined}>{showingLive?`${s?.target?.model??''} · ${s?.target?.package??''} · ${lifecycleText}`:showingResult?`${stopText(detail?.record.stop_reason)} · ${integrityNames[detail?.record.integrity??'']??'待确认'}`:startReason||'选择设备、应用与采集项后开始'}</span></div><time>{duration(operationPreparing||pendingStart||showingLive?currentElapsedMs:recordDuration)}</time>{page==='prepare'&&<button className="label-mark-button" title={(statusSession?.label_count??0)>=1000?'已达到1000个 Label 上限':statusSession?.current_label?`结束 ${statusSession.current_label.name} 并开始下一个 Label`:'从当前时刻开始 Label1'} disabled={!canEditLabel||!!busy||(statusSession?.label_count??0)>=1000} onClick={()=>void mark()}><svg viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.7" aria-hidden="true"><path d="M5 21V3h13l-3 4 3 4H5"/></svg>{busy==='marker'?'正在标点…':'标点'}</button>}{locked&&page==='prepare'?operationPreparing||s?.lifecycle==='starting'||pendingStart?<button className="danger-button" onClick={e=>{if(e.detail<2)void cancel();}} disabled={!state.connected||busy==='cancel'}>取消开始</button>:<button className="danger-button" onClick={()=>void stop()} disabled={!canStop||busy==='stop'}>{s?.lifecycle==='saving'?'正在保存…':s?.lifecycle==='stopping'?'正在结束…':'结束并保存'}</button>:showingResult?<><button onClick={()=>{setNewTest(true);setPage('prepare');setDetail(null);setRangeSummary(null);setAppliedRange(undefined);}}>开始新测试</button><button className="primary" onClick={()=>{setComparisonExport(page==='compare');setExportSelection({enabled:false,selectedOnly:false});setShowExport(v=>!v);}}>导出结果</button><FloatingPanel label="统计与记录详情" trigger="更多" className="record-menu">{detail&&<><details><summary>统计明细与数据质量</summary><FrameTail event={detail.record.right_censored_frame_event}/><div className="table-wrap"><table><thead><tr><th>指标</th><th>均值 / 有效区间累计 / Jank 每10分钟率</th><th>最小</th><th>最大</th><th>P95 / P99</th><th>帧事件次数 / 占比</th><th>覆盖率</th><th>有效样本</th></tr></thead><tbody>{historyIds.map(id=>{const m=(analysisSummary??detail.summary).metrics[id];return <tr key={id}><td>{historyLabels[id]||id}</td><td>{m?.numeric===false?(displayMetricValue(id,m.last)??'—'):format(isToolJank(id)?m?.event_rate_per_10min:m?.observed_total??m?.mean)} {isToolJank(id)?'次/10min':m?.unit}</td><td>{format(m?.min)}</td><td>{format(m?.max)}</td><td>{format(m?.p95_ms)} / {format(m?.p99_ms)}{m?.small_sample&&<small>小样本，仅供观察</small>}</td><td>{format(isToolJank(id)?m?.event_count:id==='system_jank'?m?.jank_count:id==='long_frames'?m?.long_count:m?.slow_count,0)} / {format(isToolJank(id)?m?.event_ratio:id==='system_jank'?m?.jank_ratio:id==='long_frames'?m?.long_ratio:m?.slow_ratio)}{(isToolJank(id)?m?.event_ratio:id==='system_jank'?m?.jank_ratio:id==='long_frames'?m?.long_ratio:m?.slow_ratio)!=null?"%":""}</td><td>{format(m?.coverage)}{m?.coverage!=null?"%":""}{isToolJank(id)&&<small>算法可判定覆盖 {format(m?.evaluation_coverage)}%</small>}{id==='system_jank'&&<small>分类覆盖 {format(m?.classification_coverage)}%</small>}</td><td>{m?.count ?? 0}{isToolJank(id)&&<details><summary>可判定 / 有效帧间隔：{m?.eligible_interval_count ?? 0} / {m?.valid_interval_count ?? 0}</summary><p>可判定时长 {format(Number(m?.evaluated_time_ns??0)/1e9)} 秒</p></details>}</td></tr>;})}</tbody></table></div>
            {detail.record.selected_metrics.filter(id=>(analysisSummary??detail.summary).metrics[id]?.details?.length).map(id=><details className="group-summary" key={id}><summary>{names[id]||id} · 最后一次有效分项观测</summary><p className="subtle">以下不是全程均值；没有跨 CPU 核心或网络接口求和。</p><dl className="metric-details">{(analysisSummary??detail.summary).metrics[id].details!.map((v,i)=><div key={i}><dt>{v.label}</dt><dd>{typeof v.value==='number'?format(v.value):v.value??'—'} {v.unit}</dd></div>)}</dl></details>)}
            {!!detail.markers.length&&<details><summary>已保存 Label（{detail.markers.length}）</summary><ul className="marker-list">{detail.markers.map((m,i)=><li key={m.id??i}>{m.name}{m.note?` · ${m.note}`:''}{(m.kind??'scene')==='scene'&&<button className="text-button" disabled={!!busy||!m.interval} onClick={()=>void act('scene-range',async()=>{const range=m.interval;if(!range||range.to_ms<=range.from_ms)throw new Error('此标记尚无可分析区间');await selectRange(range);})}>查看该段统计</button>}</li>)}</ul></details>}
</details><details><summary>记录信息与维护</summary><RecordActions key={detail.record.id} core={core} record={detail.record} markers={detail.markers} disabled={running||!state.connected} register={registerJob} refresh={refreshDetail}/><button onClick={()=>setPage('compare')}>与基线比较</button></details><details><summary>原始采样表（分页）</summary><p>{detail.samples.length} / {detail.total_samples} 条</p><pre>{JSON.stringify(detail.samples,null,2)}</pre><div className="pagination"><button disabled={!recordPage||!!busy} onClick={()=>void act('raw',()=>openRecord(detail.record.id,pageOffsets[Math.max(0,pageOffsets.length-2)],appliedRange))}>上一页原始行</button><button disabled={(detail.next_offset??recordPage+detail.samples.length)>=detail.total_samples||!!busy} onClick={()=>void act('raw',()=>openRecord(detail.record.id,detail.next_offset??recordPage+200,appliedRange))}>下一页原始行</button></div></details></>}</FloatingPanel></>:page==='prepare'?<button className="primary" onClick={()=>void start()} disabled={!!startReason}>{!strictStart&&unavailable.length&&unavailable.length<selected.length?'开始测试（采集可用项）':'开始测试'}</button>:null}</div>
      <div className="workspace-notices">{diagnostics&&<Notice tone="danger"><span>{diagnostics}</span><button className="text-button" onClick={()=>{setError(null);core.clearError();}}>关闭提示</button></Notice>}{!state.connected&&<Notice tone="warning">{state.host.reason||'正在连接采集服务，恢复后自动确认状态。'}<button onClick={()=>void core.start()}>重试连接</button></Notice>}{statusSession&&s?.lifecycle==='ended'&&s.persistence!=='committed'&&page==='prepare'&&<Notice tone="warning">测试已结束，保存状态需要确认。请到本地记录校验并恢复。</Notice>}{statusSession?.unobservable_remaining_ms!=null&&showingLive&&<Notice tone="warning">当前没有可测指标，等待恢复；剩余 {Math.ceil(statusSession.unobservable_remaining_ms/1000)} 秒。</Notice>}</div>
      {page==='diagnostics'?<div className="diagnostics-scroll"><>
          <SectionTitle tag="运行环境" title="设置与诊断"/>
          <SaveDirectory core={core} disabled={running||!state.connected} current={s?.save_directory}/>
          <section className="panel"><h3>连接与保存状态</h3><dl className="facts"><dt>服务连接</dt><dd>{state.connected?'已连接':'未连接'}</dd><dt>当前设备</dt><dd>{s?.target?.model||'未选择'}</dd><dt>当前应用</dt><dd>{s?.target?.package||'未选择'}</dd><dt>本地保存</dt><dd>{s?.persistence==='committed'?'已确认提交':s?.persistence==='failed'?'保存失败，请保留恢复记录':'尚无确认结果'}</dd><dt>数据位置</dt><dd>{statusSession?.data_path||'开始测试后显示'}</dd><dt>设备任务清理</dt><dd>{s?.cleanup==='confirmed'?'已确认':s?.cleanup==='not_required'?'无需清理':'待确认'}</dd></dl></section>
          <section className="panel"><h3>能力详情</h3>{s?.capabilities.length?<div className="table-wrap"><table><thead><tr><th>指标</th><th>来源</th><th>状态与说明</th></tr></thead><tbody>{s.capabilities.map(c=><tr key={c.id}><td>{c.name}</td><td>{c.source||'未确定'}</td><td>{c.available?'可用':c.reason}</td></tr>)}</tbody></table></div>:<p>连接手机并选择应用后显示能力检查结果。</p>}</section>
          <details className="panel"><summary>技术诊断</summary><p>版本 0.1.0 · 需求基线 1.2 · 协议 1</p><pre>{JSON.stringify({host:state.host,core_instance_id:s?.core_instance_id,control_revision:s?.control_revision,event_sequence:s?.event_sequence,diagnostics:s?.diagnostics},null,2)}</pre></details>
        </>
</div>:<>
      {showingLive&&!preparing&&<div className="scene-strip"><SceneConditions enabled={changeConditions} value={nextConditions} onApply={(enabled,conditions)=>{setChangeConditions(enabled);setNextConditions(conditions);}}/>{statusSession?.current_label&&<span className="subtle">当前 Label：{statusSession.current_label.name}</span>}</div>}
      {page==='compare'&&detail&&<div className="comparison-workspace"><div className="ab-strip"><span>A：{compareRecords.find(r=>r.id===compareA)?.name??'请选择基准'}</span><b>→ B：{detail.record.name}</b><span>差值 B − A · {rangeText(appliedRange)}</span></div><details className="compare-controls" open><summary>比较配置与门限</summary><h4>与另一版本比较</h4><label>FPS 最大相对回退（%）<input type="number" min={0} value={regression} onChange={e=>{const v=Number(e.target.value);setRegression(v);savePreference('fps-regression',v);setComparison(null);}}/></label><label>搜索全部基准记录<input value={compareSearch} onChange={e=>{setCompareSearch(e.target.value);setCompareOffset(0);}}/></label><div className="pagination"><button disabled={!compareOffset} onClick={()=>setCompareOffset(n=>Math.max(0,n-100))}>上一页基准</button><span>共 {compareTotal} 条</span><button disabled={compareOffset+compareRecords.length>=compareTotal} onClick={()=>setCompareOffset(n=>n+100)}>下一页基准</button></div><label>基准记录 A<select value={compareA} onChange={e=>{setCompareA(e.target.value);setComparison(null);}}><option value="">选择基准记录</option>{compareRecords.map(r=><option key={r.id} value={r.id}>{r.name}</option>)}</select></label><div className="details-form"><label>A 起点（秒）<input type="number" min={0} value={compareFrom} onChange={e=>{setCompareFrom(e.target.value);setComparison(null);}}/></label><label>A 终点（秒，留空全程）<input type="number" value={compareTo} onChange={e=>{setCompareTo(e.target.value);setComparison(null);}}/></label><label>比较统计量<select value={compareStatistic} onChange={e=>{setCompareStatistic(e.target.value);setComparison(null);}}><option value="auto">按指标默认统计</option><option value="mean">均值</option><option value="one_percent_low_fps">1% Low FPS</option><option value="fps_median">FPS 中位数</option><option value="fps_med_range">MedRange FPS</option><option value="fps_stddev">FPS 标准差</option><option value="fps_variance">FPS 方差</option><option value="fps_below_threshold_ratio">低于 FPS 门限时间占比</option><option value="fps_drop_per_hour">FPS Drop 每小时</option><option value="stddev_ms">帧间隔标准差</option><option value="variance_ms2">帧间隔方差</option><option value="delta_event_rate_per_hour">Delta 每小时</option><option value="stutter_time_ratio">卡顿时间占比（有效区间）</option><option value="small_jank_count">SmallJank 次数</option><option value="max">峰值</option><option value="p95_ms">P95</option><option value="p99_ms">P99</option><option value="slow_ratio">慢帧占比</option><option value="long_ratio">长帧占比</option><option value="jank_ratio">系统 Jank 占比</option><option value="event_ratio">工具 Jank 占比</option><option value="event_rate_per_10min">工具 Jank 每 10 分钟率</option><option value="total">总量</option><option value="per_10min">每 10 分钟率</option></select></label></div><p>当前记录作为 B，采用上方已应用区间{appliedRange?` ${appliedRange.from_ms/1000}–${appliedRange.to_ms/1000} 秒`:'（全程）'}。A 与 B 各自保留所选时长，不截短对齐；差值方向 B − A。</p><div className="actions"><button disabled={!compareA||!!busy} onClick={()=>void act('compare',async()=>{const result=await core.command<{metrics:Comparison[]}>('compare_records',comparisonPayload());setComparison(result.metrics);})}>比较这两条记录</button><button disabled={!compareA||!!busy} onClick={()=>void act('swap',async()=>{const previous=detail.record.id;const next=compareA;const aRange=compareTo?{from_ms:Number(compareFrom)*1000,to_ms:Number(compareTo)*1000}:undefined;setCompareA(previous);setCompareFrom(String((appliedRange?.from_ms??0)/1000));setCompareTo(appliedRange?String(appliedRange.to_ms/1000):'');await openRecord(next,0,aRange);})}>交换 A / B</button>{comparison&&<button onClick={()=>{setComparisonExport(true);setShowExport(true);}}>导出比较报告</button>}</div></details>
            {comparison&&<div className="table-wrap"><table><thead><tr><th>共同指标</th><th>A</th><th>B</th><th>B − A</th><th>相对差</th><th>比较条件</th></tr></thead><tbody>{comparison.map(c=><tr key={c.metric_id}><td>{names[c.metric_id]||c.name}</td><td>{format(c.a)} {c.unit}</td><td>{format(c.b)} {c.unit}</td><td>{format(c.delta)} {c.delta===null?'':c.unit}</td><td>{format(c.relative_delta)} {c.relative_delta==null?'':'%'}</td><td><b>{c.level==='comparable'?'可比较':c.level==='observation'?'仅供观察':'不可比较'}</b><small>{c.reason}</small><small>{c.threshold_result?.status==='passed'?'回退门限通过':c.threshold_result?.status==='failed'?'超过回退门限':'回退门限无法判定'}</small></td></tr>)}</tbody></table></div>}
</div>}
      {showExport&&showingResult&&detail&&<div className="export-overlay">{showExport&&<div className="export-panel"><h4>{comparisonExport?"A/B 比较报告 + 双方原始 Excel":"HTML 报告 + 原始 Excel"}</h4><p>自动保存到程序目录下的 reports，每次导出创建独立文件夹。</p><ReportSelection core={core} detail={detail} comparison={comparisonExport} recordA={compareA} value={exportSelection} onChange={setExportSelection}/><label className="inline-choice"><input type="checkbox" checked={includeShots} onChange={e=>setIncludeShots(e.target.checked)}/>携带截图（按各自报告范围）</label><label>携带设备日志<select value={includeLogs} onChange={e=>setIncludeLogs(e.target.value)}><option value="none">不携带</option><option value="selection">当前选区片段（最多200条，注明截断）</option><option value="full">完整设备日志</option></select></label><div className="actions"><button onClick={()=>void beginExport()} disabled={!!busy}>导出 HTML 与 Excel</button><button className="text-button" onClick={()=>setShowExport(false)}>收起</button></div>{savedMessage&&<p role="status">{savedMessage}</p>}</div>}
</div>}
      <CaptureAvailability items={showingResult?detail?.record.unavailable_metrics:showingLive?statusSession?.unavailable_metrics:undefined}/>
      {showingLive&&statusSession&&s&&<CaptureProgress snapshot={s} labels={names}/>}
      {preparing?<StartupLoading progress={operationPreparing?s?.start_operation??undefined:pendingStart?undefined:statusSession?.startup} selected={operationPreparing?s?.start_operation?.requested_metrics??selected:pendingStart?selected:statusSession?.selected_metrics??selected} labels={names}/>:(<MetricWorkspace metadataRevision={showingLive?statusSession?.metadata_revision:detail?.record.metadata_revision} currentLabel={showingLive?statusSession?.current_label:undefined} savedLabels={showingResult?detail?.markers:undefined} onEditLabel={canEditLabel?label=>setEditingLabel({label,recordId:recordId!,revision:statusSession!.metadata_revision}):undefined} origin={showingLive?statusSession?.actual_start_host_ns??'0':detail?.record.actual_start_host_ns??'0'} fpsThreshold={showingLive?fpsLow:detail?.record.statistics_thresholds?.fps_low??55} status={showingLive?<LiveFrameCounts ids={selectedLive.filter(isToolJank)} snapshot={s!} summary={!appliedRange&&summaryRecord===recordId?rangeSummary:undefined}/>:undefined} core={core} recordId={recordId} durationMs={recordDuration} metrics={workingMetrics} labels={workingLabels} live={showingLive} selection={appliedRange} onSelection={range=>void selectRange(range)} onError={setError} compare={page==='compare'&&compareA?{recordId:compareA,...(compareTo?{range:{from_ms:Number(compareFrom)*1000,to_ms:Number(compareTo)*1000}}:{})}:undefined}/>)}
      <EvidenceDock core={core} record={showingResult?detail?.record:undefined} liveSession={showingLive?statusSession:undefined} range={appliedRange} origin={showingLive?statusSession?.actual_start_host_ns??'0':detail?.record.actual_start_host_ns??'0'} onRange={range=>void selectRange(range)} onError={setError}/>
</>}
    </main>
    <RangeInspector live={showingLive} onCancel={()=>{++summaryGeneration.current;setSummaryPending(false);if(summaryQuery.current){void core.command('cancel_query',{query_id:summaryQuery.current.id}).catch(()=>{});summaryQuery.current=null;}}} stale={!!rangeSummary&&(summaryRecord!==recordId||rangeText(summaryFor)!==rangeText(appliedRange))} resultRange={summaryFor} summary={analysisSummary} pending={summaryPending} range={appliedRange} labels={workingLabels}/>
    {showJobs&&<div className="job-drawer"><div className="panel-heading"><h3>后台任务</h3><button onClick={()=>setShowJobs(false)}>关闭任务</button></div>{jobs.length>0&&<section className="panel export-jobs" aria-label="导出任务"><h3>导出任务</h3>{jobs.map(j=><div className="export-job" key={j.id}><div><b>{jobNames[j.status]||'正在处理'}</b><span>{j.error||j.display_dir||j.published_dir||j.output_dir}</span></div><progress max={100} value={j.progress} aria-label="导出进度"/>{j.status==='succeeded'&&<div className="actions">{(['html','excel','directory'] as const).map(kind=><button key={kind} onClick={()=>void act('open-export',()=>core.openExport(j.id,kind))}>{kind==='html'?'打开 HTML':kind==='excel'?'打开 Excel':'定位文件夹'}</button>)}</div>}{j.status==='failed'&&<><span>原始记录已保留</span><button onClick={()=>void act('retry-export',async()=>{const updated=await core.command<ExportJob>('retry_export',{job_id:j.id});setJobs(old=>old.map(x=>x.id===j.id?updated:x));})}>重试导出</button></>}{!['succeeded','cancelled'].includes(j.status)&&<button onClick={()=>void act('cancel-export',async()=>{const updated=await core.command<ExportJob>('cancel_export',{job_id:j.id});setJobs(old=>old.map(x=>x.id===j.id?updated:x));})}>{j.status==='failed'?'放弃此导出':'取消导出'}</button>}</div>)}</section>}
        <AuxJobs core={core} jobs={auxJobs} setJobs={setAuxJobs} onImported={id=>{setPage('history');void act('imported',async()=>{await refreshHistory();await openRecord(id);});}}/>
</div>}
    <footer className="workstation-status"><button onClick={()=>{setCollapsed(v=>!v);savePreference('sidebar-collapsed',!collapsed);}}>{collapsed?'展开侧栏':'收起侧栏'}</button><span>{!state.connected?'采集服务未连接':operationPreparing||pendingStart?'采集准备中':statusSession&&s?.persistence==='committed'?'本地保存已确认':statusSession&&s?.persistence==='failed'?'本地保存失败，原始记录已保留':running?'本地采集进行中':'采集服务已连接'}</span><span className="status-path" title={statusSession?.data_path}>{statusSession?.data_path??s?.save_directory}</span>{running&&page!=='prepare'&&<button onClick={()=>void stop()} disabled={!canStop}>结束并保存</button>}<button onClick={()=>setShowJobs(v=>!v)}>后台任务 · {jobs.length+auxJobs.length}</button></footer>
  </div>;
}
