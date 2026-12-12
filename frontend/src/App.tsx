import { useComparisonSummary } from './hooks/useComparisonSummary';
import { useStartOperation } from './hooks/useStartOperation';
import { useBackgroundJobs } from './hooks/useBackgroundJobs';
import { useCaptureDraft } from './hooks/useCaptureDraft';
import { useCallback, useEffect, useMemo, useRef, useState, useSyncExternalStore } from 'react';
import type { CSSProperties } from 'react';
import { bridge, errorText } from './bridge';
import type { CoreBridge } from './bridge';
import { active } from './protocol';
import type { ExportJob } from './protocol';
import { useRecordView } from './hooks/useRecordViews';
import { useLiveAnalysis } from './hooks/useRangeAnalysis';
import { useSavedResult } from './hooks/useSavedResult';
import { MetricWorkspace, outsideComparisonRange } from './MetricWorkspace';
import { StartupLoading } from './StartupLoading';
import { CaptureProgress } from './CaptureProgress';
import { LiveFrameCounts } from './LiveFrameCounts';
import { CaptureAvailability } from './CaptureAvailability';
import { RangeInspector } from './RangeInspector';
import { EvidenceDock } from './EvidenceDock';
import { FloatingPanel } from './FloatingPanel';
import { LabelEditor } from './LabelTrack';
import type { SceneLabel } from './labels';
import { displayedMetrics, preference, savePreference, rangeText } from './workspace-model';
import type { TimeRange } from './workspace-model';
import { ImportRecordForm } from './HistoryActions';
import type { AuxJob } from './HistoryActions';
import { SceneConditions } from './SceneActions';
import { ReportSelection, exportScope } from './ReportSelection';
import { useReportOptions } from './hooks/useReportOptions';
import { projectMetrics, summaryIds, componentLabels } from './metric-components';
import {
  capabilityTiming,
  formatDuration,
  isToolJank,
  lifecycleNames,
  names,
} from './constants';
import type { PageId } from './constants';
import { NoticeBanner } from './components/NoticeBanner';
import { ConfirmDialog } from './components/ConfirmDialog';
import { ResultToolbarActions, ResultToolbarHeading } from './components/ResultToolbar';
import { TopBar } from './layout/TopBar';
import { StatusBar } from './layout/StatusBar';
import { JobDrawer } from './layout/JobDrawer';
import { useDeviceTarget } from './hooks/useDeviceTarget';
import { useHistoryRecords } from './hooks/useHistoryRecords';
import { recordDurationMs, useCompareSlots } from './hooks/useCompareSlots';
import { PrepareSidebar } from './pages/PrepareWorkspace';
import { HistorySidebar } from './pages/HistoryWorkspace';
import { CompareWorkspace } from './pages/CompareWorkspace';
import { DiagnosticsPage } from './pages/DiagnosticsPage';

export { capabilityTiming };

export function App({ core = bridge }: { core?: CoreBridge }) {
  const state = useSyncExternalStore(core.subscribe, core.getState);
  const s = state.snapshot;
  const operationPreparing =
    !!s?.start_operation && ['accepted', 'preparing', 'cancelling'].includes(s.start_operation.status);
  const running = active(s) || operationPreparing;
  const [page, setPage] = useState<PageId>('prepare');
  const pageRef = useRef(page);
  pageRef.current = page;
  const mainHeadingRef = useRef<HTMLHeadingElement>(null);
  const didMountPageRef = useRef(false);
  useEffect(() => {
    if (!didMountPageRef.current) {
      didMountPageRef.current = true;
      return;
    }
    mainHeadingRef.current?.focus();
  }, [page]);

  const [pageErrors, setPageErrors] = useState<Record<PageId, string | null>>({
    prepare: null,
    history: null,
    compare: null,
    diagnostics: null,
  });
  const setScopeError = useCallback((scope: PageId, message: string | null) => {
    setPageErrors(old => (old[scope] === message ? old : { ...old, [scope]: message }));
  }, []);
  const setActivePageError = useCallback(
    (message: string) => {
      setScopeError(pageRef.current, message);
    },
    [setScopeError],
  );
  const { jobs, setJobs, auxJobs, setAuxJobs, registerJob, maintenanceCallbackRef, exportPollError } = useBackgroundJobs(core);
  const [busyByScope, setBusyByScope] = useState<Record<PageId | 'global', string | null>>({
    prepare: null,
    history: null,
    compare: null,
    diagnostics: null,
    global: null,
  });
  const prepareBusy = busyByScope.prepare;
  const historyBusy = busyByScope.history;
  const compareBusy = busyByScope.compare;
  const globalBusy = busyByScope.global;

  const [confirmStopOpen, setConfirmStopOpen] = useState(false);
  const isConnecting =
    !state.connected && ['connecting', 'starting', 'recovering'].includes(state.host.phase);
  const [connectTimedOut, setConnectTimedOut] = useState(false);
  useEffect(() => {
    if (!isConnecting) {
      setConnectTimedOut(false);
      return;
    }
    const timer = setTimeout(() => setConnectTimedOut(true), 10_000);
    return () => clearTimeout(timer);
  }, [isConnecting]);

  const [freeSpace, setFreeSpace] = useState<string>();
  useEffect(() => {
    if (!state.connected || running || page !== 'prepare') return;
    let alive = true;
    void core
      .command<{ available_bytes: string }>('get_storage_status')
      .then(r => {
        if (alive && r?.available_bytes)
          setFreeSpace(`${(Number(r.available_bytes) / 1024 ** 3).toFixed(1)} GiB`);
      })
      .catch(() => {
        if (alive) setFreeSpace(undefined);
      });
    return () => {
      alive = false;
    };
  }, [core, state.connected, running, page, s?.save_directory]);

  const { selected, setSelected, strictStart, setStrictStart, attachmentOptions, setAttachmentOptions, testName, setTestName, targetFps, setTargetFps, expectation, setExpectation, changeConditions, setChangeConditions, nextConditions, setNextConditions, samplePeriod, setSamplePeriod, fpsLow, setFpsLow, shortcutsEnabled, setShortcutsEnabled, thresholdRules, setThresholdRules, templateName, setTemplateName, templates, setTemplates } = useCaptureDraft();
  const { submitOnce, exportPending, includeShots, setIncludeShots, includeLogs, setIncludeLogs, exportSelection, setExportSelection, showExport, setShowExport, savedMessage, setSavedMessage, exportTriggerRef } = useReportOptions();
  const { pendingStart, setPendingStart, pendingStartRef, startTiming, logStartTiming } = useStartOperation(core);
  const history = useRecordView(core, message => setScopeError('history', message));
  const saved = useRecordView(core, message => setScopeError('prepare', message));
  const { open: openHistory, clear: clearHistory } = history;
  const { open: openEnded, clear: clearEnded, view: endedView } = saved;
  const [compareViewTab, setCompareViewTab] = useState<'table' | 'chart'>('chart');

  const [exitMode, setExitMode] = useState('wait');
  const [importOpen, setImportOpen] = useState(false);

  const act = useCallback(
    async (name: string, action: () => Promise<void>, scope?: PageId | 'global') => {
      const target = scope ?? pageRef.current;
      if (target !== 'global') setScopeError(target, null);
      setBusyByScope(old => ({ ...old, [target]: name }));
      try {
        await action();
      } catch (e) {
        const msg = errorText(e);
        if (target === 'global') setScopeError(pageRef.current, msg);
        else setScopeError(target, msg);
      } finally {
        setBusyByScope(old => (old[target] === name ? { ...old, [target]: null } : old));
      }
    },
    [setScopeError],
  );

  useEffect(() => {
    void core.start();
  }, [core]);

  const deviceTarget = useDeviceTarget({
    core,
    connected: state.connected,
    running,
    pendingStart,
    pageRef,
    setScopeError,
  });

  const historyState = useHistoryRecords({
    core,
    page,
    connected: state.connected,
    setScopeError,
  });

  const compareState = useCompareSlots({
    core,
    setScopeError,
  });

  useEffect(() => {
    const op = s?.start_operation;
    if (op && ['failed', 'timed_out'].includes(op.status))
      setScopeError('prepare', op.reason ?? '启动失败');
  }, [s?.start_operation?.start_operation_id, s?.start_operation?.status, setScopeError]);

  const capMap = useMemo(() => new Map((s?.capabilities ?? []).map(c => [c.id, c])), [s?.capabilities]);
  const unavailable = selected.filter(id => capMap.get(id)?.state === 'unsupported');
  const startReason = !state.connected
    ? '采集服务尚未连接'
    : !deviceTarget.serial || !deviceTarget.packageName
      ? '请选择设备和应用'
      : !deviceTarget.deviceOnline
        ? '所选设备当前离线或未授权'
        : prepareBusy || deviceTarget.recheckingTarget || deviceTarget.processCandidates.length
          ? '请等待目标核实或选择应用实例'
          : !deviceTarget.confirmed ? '请等待当前目标核实成功' : !selected.length
            ? '至少选择一项采集指标'
            : unavailable.length === selected.length
              ? '所选项均不支持，请改选或重新检查'
              : targetFps.trim() && !(Number(targetFps) > 0 && Number(targetFps) <= 480)
                ? '目标帧率应大于 0 且不超过 480'
                : (strictStart || selected.length === 1) &&
                    selected.includes('slow_frames') &&
                    (!targetFps.trim() || expectation === 'on_demand')
                  ? '工具慢帧需要目标帧率，且画面更新预期不能为按需更新'
                  : !s?.allowed_actions.start?.enabled
                    ? s?.allowed_actions.start?.reason || '准备条件尚未满足'
                    : '';
  const failedChecks = selected.filter(id => capMap.get(id)?.state === 'transient_error').length;
  const startHint = (() => {
    if (startReason) return '';
    const exceptions = [
      unavailable.length ? `${unavailable.length} 项不支持` : '',
      failedChecks ? `${failedChecks} 项待复查` : '',
    ].filter(Boolean).join('，');
    if (strictStart) return [exceptions, '开始时复查，全部就绪后计时'].filter(Boolean).join(' · ');
    if (unavailable.length) return `${exceptions} · 先采可用项，保留缺失原因`;
    return failedChecks ? `${failedChecks} 项检查失败，开始时复查` : '';
  })();
  const readySummaryText = useMemo(() => {
    if (startReason) return startReason;
    const transport =
      deviceTarget.serial.includes(':') || deviceTarget.serial.includes('._tcp') ? 'Wi-Fi' : 'USB';
    const deviceModel =
      s?.target?.model || deviceTarget.selectedDevice?.model || deviceTarget.serial;
    const versionText = s?.target?.version_name ? ` v${s.target.version_name}` : '';
    return `${deviceModel} (${transport}) · ${deviceTarget.packageName}${versionText}`;
  }, [
    startReason,
    deviceTarget.serial,
    deviceTarget.selectedDevice?.model,
    deviceTarget.packageName,
    s?.target?.model,
    s?.target?.version_name,
  ]);

  const [expandedReplay, setExpandedReplay] = useState(false);
  const [listHeight, setListHeight] = useState(() => preference('history-height', 240));
  const [targetWidth, setTargetWidth] = useState(() => preference('target-width', 370));
  const [compact, setCompact] = useState(() => window.innerWidth < 1200 || window.innerHeight < 650);
  useEffect(() => {
    const resize = () => setCompact(window.innerWidth < 1200 || window.innerHeight < 650);
    window.addEventListener('resize', resize);
    return () => window.removeEventListener('resize', resize);
  }, []);
  const [showJobs, setShowJobs] = useState(false);
  const [newTest, setNewTest] = useState(false);
  const [visibleChartMetrics, setVisibleChartMetrics] = useState<string[]>([]);
  const { regression, setRegression }=compareState;
  const savedId = !operationPreparing && !pendingStart && !newTest &&
    s?.lifecycle === 'ended' && s.persistence === 'committed' ? s.session?.id : undefined;
  const savedResult = useSavedResult(savedId, endedView?.detail.record.id, state.connected, openEnded);
  const awaitingResult = page === 'prepare' && savedResult.waiting;

  const filteredOut = historyState.hasActiveFilters && !historyState.filterChanging &&
    !historyState.historyLoading && !historyState.historyError && !!history.view &&
    !historyState.records.some(r => r.id === history.view?.detail.record.id);
  const historyView = filteredOut || historyState.historyError ? null : history.view;
  useEffect(() => {
    if (filteredOut) clearHistory();
  }, [filteredOut, clearHistory]);

  // U09: Auto-select 1st ended record when entering history with no selection
  const autoSelectingId = useRef<string | null>(null);
  useEffect(() => {
    if (page !== 'history' || !state.connected || !historyState.historyLoadedOnce ||
        historyState.historyLoading || historyState.historyError || historyState.filterChanging) return;
    const endedRecords = historyState.records.filter(
      r => r.persistence !== 'failed' && (r.lifecycle === undefined || r.lifecycle === 'ended'),
    );
    if (!endedRecords.length) return;
    if (historyView) return;
    const first = endedRecords[0];
    if (autoSelectingId.current === first.id) return;
    autoSelectingId.current = first.id;
    void act(
      'record',
      async () => {
        try {
          await openHistory(first.id);
        } finally {
          autoSelectingId.current = null;
        }
      },
      'history',
    );
  }, [
    page,
    state.connected,
    historyState.historyLoadedOnce,
    historyState.historyLoading,
    historyState.historyError,
    historyState.filterChanging,
    historyState.records,
    historyView,
    act,
    openHistory,
  ]);


  const comparisonSummary = useComparisonSummary(core, page === 'compare' ? compareState.slots.b : undefined);
  const start = async () => {
    if (startReason || !deviceTarget.expectedTarget || pendingStartRef.current) return;
    const operation = crypto.randomUUID();
    for (const timing of startTiming.current!.begin(operation, s!.core_instance_id))
      logStartTiming(timing);
    clearEnded();
    live.reset();
    liveViewport.current={follow:true};endedViewport.current={follow:true};
    setNewTest(false);
    pendingStartRef.current = operation;
    setPendingStart(operation);
    setScopeError('prepare', null);
    try {
      await core.command(
        'start',
        {
          expected_target: deviceTarget.expectedTarget,
          name: testName.trim() || `性能测试 ${new Date().toLocaleString('zh-CN')}`,
          selected_metrics: selected,
          sample_period_ms: samplePeriod,
          startup_mode: strictStart ? 'strict' : 'available',
          target_fps: targetFps ? Number(targetFps) : null,
          update_expectation: expectation,
          statistics_thresholds: { fps_low: fpsLow, rules: thresholdRules },
          attachments: attachmentOptions,
        },
        { startOperationId: operation },
      );
      deviceTarget.recordRecentTarget(deviceTarget.serial, deviceTarget.packageName);
    } catch (e) {
      const timing = startTiming.current!.requestError(operation);
      if (timing) logStartTiming(timing);
      setScopeError('prepare', errorText(e));
      if((e as {code?:string}).code==='target_changed')deviceTarget.setRetryPreparation(n=>n+1);
    } finally {
      if (pendingStartRef.current === operation) {
        pendingStartRef.current = null;
        setPendingStart(null);
      }
    }
  };

  const stop = () =>
    act(
      'stop',
      async () => {
        await core.command('stop', {}, { sessionId: s?.session?.id });
      },
      'prepare',
    );
  const cancel = () =>
    act(
      'cancel',
      async () => {
        const operation =
          pendingStartRef.current ??
          s?.start_operation?.start_operation_id ??
          s?.session?.start_operation_id;
        if (operation) await core.command('cancel_start', {}, { startOperationId: operation });
      },
      'prepare',
    );

  const markerPending = useRef(false);
  const lastMarkClick = useRef(0);
  const mark = async () => {
    if (
      markerPending.current ||
      performance.now() - lastMarkClick.current < 350 ||
      s?.lifecycle !== 'recording' ||
      !state.connected
    )
      return;
    markerPending.current = true;
    lastMarkClick.current = performance.now();
    try {
      await act(
        'marker',
        async () => {
          await core.command(
            'mark_scene',
            changeConditions ? { conditions: nextConditions } : {},
            { sessionId: s.session?.id },
          );
          setChangeConditions(false);
        },
        'prepare',
      );
    } finally {
      markerPending.current = false;
    }
  };

  const handleMaintenanceSucceeded = useCallback(
    (job: AuxJob) => {
      void historyState.refreshHistory();
      if (job.record_id) {
        if (historyView?.detail.record.id === job.record_id) {
          clearHistory();
        }
        if (endedView?.detail.record.id === job.record_id) {
          clearEnded();
          setNewTest(true);
        }
        compareState.handleDeletedRecord(job.record_id);
      }
    },
    [historyState.refreshHistory, historyView?.detail.record.id, endedView?.detail.record.id, clearHistory, clearEnded, compareState.handleDeletedRecord],
  );
  maintenanceCallbackRef.current = handleMaintenanceSucceeded;

  const hostError = state.error;
  const pageError = pageErrors[page];
  const locked = running || !!pendingStart;
  const showingLive = page === 'prepare' && locked;
  const activeView =
    page === 'history'
      ? historyView
      : page === 'prepare' && !newTest && !awaitingResult && s?.lifecycle === 'ended'
        ? endedView
        : null;
  const compareBDetail = compareState.slots.b?.detail ?? null;
  const compareHasBoth =
    !!compareState.slots.a?.recordId && !!compareState.slots.b?.recordId;
  const activeDetail =
    page === 'compare' ? compareBDetail : activeView?.detail ?? null;
  const showingResult =
    page === 'compare'
      ? compareHasBoth && !!compareBDetail
      : !!activeView;
  const preparing =
    showingLive && (operationPreparing || s?.lifecycle === 'starting' || !!pendingStart);
  const currentElapsedMs = operationPreparing || pendingStart ? 0 : s?.session?.elapsed_ms ?? 0;
  const starting = operationPreparing || s?.lifecycle === 'starting' || !!pendingStart;
  const statusSession =
    !pendingStart &&
    !newTest &&
    (!s?.start_operation || s.start_operation.start_operation_id === s.session?.start_operation_id)
      ? s?.session ?? undefined
      : undefined;

  const live = useLiveAnalysis(
    core, running && !operationPreparing ? s?.session?.id : undefined,
    showingLive && !preparing, currentElapsedMs, message => setScopeError('prepare', message),
  );
  const analysis = showingLive ? live : page === 'history' ? history.analysis : saved.analysis;
  const comparing = page === 'compare';
  const activeAppliedRange = comparing ? compareState.slots.b?.range : analysis.range;
  const analysisSummary = comparing ? comparisonSummary.summary : analysis.summary;
  const summaryPending = comparing ? comparisonSummary.pending : analysis.pending;

  const recordId = showingLive
    ? preparing
      ? undefined
      : s?.session?.id
    : activeDetail?.record.id;

  const [editingLabel, setEditingLabel] = useState<{
    label: SceneLabel;
    recordId: string;
    revision: string;
  } | null>(null);
  const canEditLabel = state.connected && showingLive && s?.lifecycle === 'recording';
  useEffect(() => setEditingLabel(null), [recordId, canEditLabel]);

  const liveViewport=useRef<{view?:TimeRange;follow:boolean}>({follow:true});
  const replayViewport=useRef<{view?:TimeRange;follow:boolean}>({follow:true});
  const endedViewport=useRef<{view?:TimeRange;follow:boolean}>({follow:true});
  const compareViewport=useRef<{view?:TimeRange;follow:boolean}>({follow:true});
  const recordDuration = showingLive
    ? s?.session?.elapsed_ms ?? 0
    : activeDetail
      ? recordDurationMs(activeDetail.record)
      : 0;

  const exportKey = page==='compare'?compareState.key:JSON.stringify([page,recordId,activeAppliedRange]);
  useEffect(()=>{setShowExport(false);setExportSelection({enabled:false,selectedOnly:false});},[exportKey]);
  const exportDisabled = exportPending || !!globalBusy || summaryPending || !state.connected ||
    (compareState.comparisonExport && !compareState.ready);
  const beginExport = () => {
    if (exportDisabled) return;
    return submitOnce(() => act('export', async () => {
      const exportDetail = compareState.comparisonExport ? compareBDetail : activeDetail;
      if (!exportDetail) return;
      let payload: Record<string, unknown> = compareState.comparisonExport
        ? {
            ...compareState.payload,
            include_screenshots: includeShots,
            include_device_logs: includeLogs,
          }
        : {
            record_id: exportDetail.record.id,
            include_screenshots: includeShots,
            include_device_logs: includeLogs,
            ...(activeAppliedRange ? { interval: activeAppliedRange } : {}),
          };
      if (exportSelection.enabled) {
        if (!exportSelection.b || (compareState.comparisonExport && !exportSelection.a))
          throw new Error('请等待两侧 Label 读取完成并选择初始范围');
        delete payload.interval;
        delete payload.interval_a;
        delete payload.interval_b;
        payload = {
          ...payload,
          selected_only: exportSelection.selectedOnly,
          ...(compareState.comparisonExport
            ? { selection_a: exportSelection.a, selection_b: exportSelection.b }
            : { selection: exportSelection.b }),
        };
      }
      const response = await core.command<{ job_id: string; job?: ExportJob }>(
        compareState.comparisonExport ? 'export_comparison' : 'export_report',
        payload,
      );
      const job = response.job ?? await core.command<ExportJob>('get_export', { job_id: response.job_id });
      setJobs(old => [...old.filter(j => j.id !== job.id), job]);
      setShowExport(false);
      setShowJobs(true);
      setSavedMessage('正在生成报告，完成后可打开报告或所在文件夹。');
    }));
  };

  const selectedLive = operationPreparing
    ? s?.start_operation?.requested_metrics ?? selected
    : pendingStart
      ? selected
      : s?.session?.selected_metrics ?? [];
  const liveMetrics = projectMetrics(
    Object.fromEntries(Object.entries(s?.metrics ?? {}).filter(([id]) => selectedLive.includes(id))),
  );
  const liveLabels = componentLabels(liveMetrics, names);
  const historyIds = activeDetail ? summaryIds(activeDetail.summary) : [];
  const historyLabels = activeDetail ? componentLabels(activeDetail.summary.metrics, names) : names;
  const liveSeries = Object.keys(liveMetrics).filter(
    id => liveMetrics[id].numeric !== false && typeof liveMetrics[id].value !== 'string',
  );
  const historySeries = historyIds.filter(
    id =>
      !historyIds.some(child => activeDetail?.summary.metrics[child]?.parent_metric_id === id) &&
      activeDetail?.summary.metrics[id]?.numeric !== false,
  );

  const canStop = state.connected && !!s?.allowed_actions.stop?.enabled;
  const requestStop = () => {
    if (!canStop || prepareBusy === 'stop') return;
    if (s?.lifecycle === 'recording') setConfirmStopOpen(true);
    else void stop();
  };
  useEffect(() => {
    if (s?.lifecycle !== 'recording') setConfirmStopOpen(false);
  }, [s?.lifecycle]);

  useEffect(() => {
    if (!shortcutsEnabled || s?.lifecycle !== 'recording' || !state.connected) return;
    const onKeyDown = (e: KeyboardEvent) => {
      if (e.ctrlKey || e.metaKey || e.altKey || e.isComposing) return;
      const target = e.target as HTMLElement | null;
      const activeEl = document.activeElement as HTMLElement | null;
      const isEditable = (el: HTMLElement | null) =>
        !!el &&
        (el.tagName === 'INPUT' ||
          el.tagName === 'TEXTAREA' ||
          el.tagName === 'SELECT' ||
          el.isContentEditable);
      if (isEditable(target) || isEditable(activeEl)) return;
      const hasOpenDialog =
        !!document.querySelector('dialog[open]') ||
        Array.from(document.querySelectorAll('[role="dialog"]')).some(el => {
          if (el.hasAttribute('popover')) {
            try {
              if (typeof (el as HTMLElement).showPopover === 'function') {
                return el.matches(':popover-open');
              }
            } catch {
              /* fallback below */
            }
            return (el as HTMLElement).style.display !== 'none';
          }
          return true;
        });
      if (confirmStopOpen || showExport || showJobs || importOpen || editingLabel || hasOpenDialog) {
        return;
      }
      const key = e.key.toLowerCase();
      if (!e.shiftKey && key === 'm') {
        if ((statusSession?.label_count ?? 0) < 1000 && prepareBusy !== 'marker') {
          e.preventDefault();
          void mark();
        }
      } else if (e.shiftKey && key === 's') {
        const shotsMode = statusSession?.attachment_config?.screenshots;
        if (statusSession?.id && shotsMode && shotsMode !== 'off') {
          e.preventDefault();
          void core
            .command('capture_screenshot', {}, { sessionId: statusSession.id })
            .catch(err => setScopeError(pageRef.current, errorText(err)));
        }
      }
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, [
    shortcutsEnabled,
    s?.lifecycle,
    state.connected,
    confirmStopOpen,
    showExport,
    showJobs,
    importOpen,
    editingLabel,
    statusSession?.id,
    statusSession?.label_count,
    statusSession?.attachment_config?.screenshots,
    prepareBusy,
  ]);

  const lifecycleText = starting
    ? '采集准备中'
    : s
      ? lifecycleNames[s.lifecycle]
      : '正在连接采集服务';

  const selectRange = async (range?: TimeRange) => {
    if (comparing) compareState.setSlotChartRange('b', range);
    else if (showingLive) await live.select(range);
    else await analysis.query(range);
  };

  const refreshActiveDetail = async () => {
    if (page === 'history' && historyView) {
      await historyState.refreshHistory();
      await openHistory(historyView.detail.record.id, historyView.recordPage, historyView.appliedRange);
    } else if (page === 'prepare' && endedView) {
      await historyState.refreshHistory();
      await openEnded(endedView.detail.record.id, endedView.recordPage, endedView.appliedRange);
    }
  };

  const workingMetrics = showingLive
    ? Array.from(
        new Set([
          ...selectedLive.filter(id => !['battery', 'cpu_frequency', 'system_network'].includes(id)),
          ...liveSeries,
        ]),
      )
    : activeDetail
      ? historySeries
      : selected;
  const workingLabels = showingLive ? liveLabels : activeDetail ? historyLabels : names;

  const [inspectorPrefs, setInspectorPrefs] = useState<
    Partial<Record<'prepare' | 'history' | 'compare', boolean>>
  >(() => {
    const readPref = (p: 'prepare' | 'history' | 'compare') => {
      const v = preference<boolean | null>(`inspector-open:${p}`, null);
      return typeof v === 'boolean' ? v : undefined;
    };
    return {
      prepare: readPref('prepare'),
      history: readPref('history'),
      compare: readPref('compare'),
    };
  });
  const hasInspectorData = showingLive || showingResult;
  const inspectorOpen =
    hasInspectorData && !preparing && page !== 'diagnostics' &&
    (inspectorPrefs[page] ?? (!compact && (page !== 'compare' || compareViewTab === 'chart')));
  const setPageInspectorOpen = (next: boolean) => {
    if (page === 'diagnostics') return;
    setInspectorPrefs(old => ({ ...old, [page]: next }));
    savePreference(`inspector-open:${page}`, next);
  };

  const showPrepareGuide = page === 'prepare' && !showingLive && !showingResult && !awaitingResult;
  const showHistoryEmptyMain = page === 'history' && !historyView && !historyState.records.length &&
    historyState.historyLoadedOnce && !historyState.historyLoading && !historyState.historyError &&
    !historyState.hasActiveFilters && !historyState.filterChanging;
  const showCompareEmptyMain = page === 'compare' && (!compareHasBoth || !compareState.slots.a?.detail || !compareBDetail);
  const showList = page === 'history' && !(expandedReplay && historyView);
  useEffect(() => {
    if (!historyView || page !== 'history') setExpandedReplay(false);
  }, [historyView?.detail.record.id, page]);

  // Consume an explicit two-record request once, after both reads have settled.
  const pendingPair = useRef<null | {
    a: string; b: string; generation: number; instance?: string; parameters: string;
  }>(null);
  const pairParameters = JSON.stringify([compareState.compareStatistic, regression]);
  useEffect(() => {
    const intent = pendingPair.current;
    if (!intent) return;
    const { a, b } = compareState.slots;
    if (page !== 'compare' || s?.core_instance_id !== intent.instance || !state.connected ||
        intent.parameters !== pairParameters || intent.generation !== compareState.generation() ||
        !a || !b || a.recordId !== intent.a || b.recordId !== intent.b ||
        a.rangeSource !== 'whole' || b.rangeSource !== 'whole') {
      pendingPair.current = null;
      return;
    }
    if (a.loading || b.loading) return;
    pendingPair.current = null;
    if (!compareState.ready || compareBusy) return;
    void act('compare', async () => {
      if (await compareState.run() && pageRef.current === 'compare') setCompareViewTab('table');
    }, 'compare');
  }, [page, state.connected, s?.core_instance_id, compareState, compareBusy, act, pairParameters]);

  const rangeWarning = page === 'compare' && pageError === outsideComparisonRange ? pageError : null;
  const shellClasses = [
    'app-shell',
    'workstation',
    `shell-${page}`,
    inspectorOpen ? 'inspector-open' : '',
    'no-sidebar',
    showPrepareGuide ? 'setup-mode' : '',
    showList ? 'list-visible' : '',
  ]
    .filter(Boolean)
    .join(' ');
  const activeOrFailedJobs = [...jobs, ...auxJobs].filter(
    j => !['succeeded', 'cancelled'].includes(j.status),
  ).length;
  const statusDotTone: 'online' | 'recording' | 'connecting' | 'offline' = !state.connected
    ? isConnecting && !connectTimedOut
      ? 'connecting'
      : 'offline'
    : running || pendingStart
      ? 'recording'
      : 'online';
  const statusBarText = !state.connected
    ? isConnecting && !connectTimedOut
      ? '正在启动采集服务…'
      : '采集服务未连接'
    : statusSession && s?.persistence === 'committed'
      ? '本地保存已确认'
      : statusSession && s?.persistence === 'failed'
        ? '本地保存失败，原始记录已保留'
        : !starting && statusSession && s?.persistence === 'writing'
          ? '本地写入中'
          : '采集服务已连接';

  const exportTargetDetail = compareState.comparisonExport ? compareBDetail : activeDetail;

  return (
    <div className={shellClasses} style={{ '--list-height': listHeight + 'px', '--target-width': targetWidth + 'px' } as CSSProperties}>
      {state.closeRequested && (
        <div className="modal-backdrop">
          <section
            className="exit-dialog"
            role="dialog"
            aria-modal="true"
            aria-labelledby="exit-title"
            onKeyDown={e => {
              if (e.key === 'Escape') core.continueWorking();
              if (e.key === 'Tab') {
                const items = Array.from(e.currentTarget.querySelectorAll<HTMLElement>('button,input'));
                const first = items[0];
                const last = items[items.length - 1];
                if (e.shiftKey && document.activeElement === first) {
                  e.preventDefault();
                  last?.focus();
                } else if (!e.shiftKey && document.activeElement === last) {
                  e.preventDefault();
                  first?.focus();
                }
              }
            }}
          >
            <h2 id="exit-title">退出 PerfCat</h2>
            <p>
              {starting ? '启动仍在准备中，退出将取消本次启动。' : running
                ? '测试仍在进行。结束并确认本地保存后，程序才会退出。'
                : '退出前处理尚未结束的导出任务。'}
            </p>
            {[...jobs, ...auxJobs].some(j => !['succeeded', 'failed', 'cancelled'].includes(j.status)) && (
              <fieldset>
                <legend>导出任务</legend>
                <label>
                  <input
                    type="radio"
                    name="exitMode"
                    checked={exitMode === 'wait'}
                    onChange={() => setExitMode('wait')}
                  />
                  等待后台任务完成
                </label>
                <label>
                  <input
                    type="radio"
                    name="exitMode"
                    checked={exitMode === 'cancel'}
                    onChange={() => setExitMode('cancel')}
                  />
                  取消导出，等待维护后退出
                </label>
              </fieldset>
            )}
            <div className="actions">
              <button autoFocus onClick={() => core.continueWorking()}>
                继续使用
              </button>
              <button
                className="primary"
                disabled={globalBusy === 'exit'}
                onClick={() =>
                  void act(
                    'exit',
                    async () => {
                      if (exitMode === 'cancel') {
                        for (const job of jobs.filter(
                          j => !['succeeded', 'failed', 'cancelled'].includes(j.status),
                        ))
                          await core.command('cancel_export', { job_id: job.id });
                        for (const job of auxJobs.filter(
                          j =>
                            j.type === 'archive' &&
                            !['succeeded', 'failed', 'cancelled'].includes(j.status),
                        ))
                          await core.command('cancel_archive', { job_id: job.id });
                      }
                      await core.requestExit();
                    },
                    'global',
                  )
                }
              >
                {starting ? '取消启动后退出' : running
                  ? '结束并保存后退出'
                  : exitMode === 'cancel'
                    ? '取消导出并退出'
                    : '完成后退出'}
              </button>
            </div>
          </section>
        </div>
      )}

      <ConfirmDialog
        open={confirmStopOpen}
        title="结束并保存当前测试？"
        cancelLabel="继续采集"
        confirmLabel="结束并保存"
        confirmDisabled={!canStop || prepareBusy === 'stop'}
        onCancel={() => setConfirmStopOpen(false)}
        onConfirm={() => {
          setConfirmStopOpen(false);
          void stop();
        }}
      >
        <p>
          测试名称：{statusSession?.name || '当前测试'} · 已采集 {formatDuration(currentElapsedMs)}
        </p>
        <p className="subtle">结束后将停止采集并提交本地记录，无法继续追加数据。</p>
      </ConfirmDialog>

      <TopBar
        page={page}
        onNavigate={setPage}
        running={running || starting}
        lifecycleText={lifecycleText}
        currentElapsedMs={currentElapsedMs}
      />

      {page === 'history' && (
        <aside className="record-browser" aria-label="本地记录" hidden={!showList}>
          <div className="library-heading">
            <h2>测试记录</h2>
                <FloatingPanel
                  label="导入记录"
                  trigger="+ 导入"
                  className="import-popover"
                  open={importOpen}
                  onOpenChange={setImportOpen}
                  disabled={running || !state.connected}
                >
                  <ImportRecordForm
                    core={core}
                    disabled={running || !state.connected}
                    register={registerJob}
                    onSubmitted={() => {
                      setImportOpen(false);
                      setShowJobs(true);
                    }}
                  />
                </FloatingPanel>
          </div>
              <HistorySidebar
                core={core}
                records={historyState.records}
                selectedRecordId={historyView?.detail.record.id}
                historyFilter={historyState.historyFilter}
                setHistoryFilter={historyState.setHistoryFilter}
                historyFrom={historyState.historyFrom}
                setHistoryFrom={historyState.setHistoryFrom}
                historyTo={historyState.historyTo}
                setHistoryTo={historyState.setHistoryTo}
                historyTag={historyState.historyTag}
                setHistoryTag={historyState.setHistoryTag}
                historyIntegrity={historyState.historyIntegrity}
                setHistoryIntegrity={historyState.setHistoryIntegrity}
                setComposing={historyState.setComposing}
                historyTotal={historyState.historyTotal}
                historyLoading={historyState.historyLoading}
                historyLoadedOnce={historyState.historyLoadedOnce}
                historyError={historyState.historyError}
                hasActiveFilters={historyState.hasActiveFilters}
                onClearFilters={historyState.clearFilters}
                onLoadMore={() => void historyState.loadMoreHistory()}
                registerJob={registerJob}
                refreshHistory={historyState.refreshHistory}
                onSelectRecord={id => void act('record', () => openHistory(id), 'history')}
                onReturnToLive={() => setPage('prepare')}
                onCompareTwo={(a, b) => {
                  void compareState.selectSlot('a', a);
                  void compareState.selectSlot('b', b);
                compareState.setAutoOpenSlot(null);
                setCompareViewTab('table');
                pendingPair.current = {
                  a: a.id, b: b.id, instance: s?.core_instance_id, generation: compareState.generation(),
                  parameters: pairParameters,
                };
                  setPage('compare');
                }}
              />
          <input type="range" aria-label="调整记录列表高度" min={160} max={420}
            className="list-height" value={listHeight}
            onChange={e => {
              setListHeight(Number(e.target.value));
              savePreference('history-height', Number(e.target.value));
            }} />
        </aside>
      )}

      {editingLabel && canEditLabel && editingLabel.recordId === recordId && (
        <LabelEditor
          label={editingLabel.label}
          onClose={() => setEditingLabel(null)}
          onSave={async (name, color) => {
            if (!canEditLabel || !recordId) throw new Error('采集已结束，报告为只读。');
            await core.command(
              'edit_scene',
              {
                record_id: recordId,
                marker_id: editingLabel.label.id,
                expected_metadata_revision: editingLabel.revision,
                name,
                color,
              },
              { sessionId: recordId },
            );
          }}
        />
      )}

      <main id="main" className="workbench">
        {page !== 'diagnostics' && (
          <div className="session-toolbar">
            {(page === 'history' || (page === 'prepare' && !showingLive)) && activeView ? (
              <ResultToolbarHeading
                core={core}
                detail={activeView.detail}
                headingRef={mainHeadingRef}
                disabled={running || !state.connected}
                refreshDetail={refreshActiveDetail}
              />
            ) : (
              <div className="session-heading">
                <h2 ref={mainHeadingRef} tabIndex={-1}>
                  {page === 'prepare'
                    ? showingLive
                      ? statusSession?.name || testName.trim() || '当前测试'
                      : awaitingResult ? '测试已保存' : '测试准备'
                    : page === 'compare'
                      ? 'A / B 对比分析'
                      : '本地测试记录'}
                </h2>
                <span id={showPrepareGuide ? 'prepare-target' : undefined} title={page === 'prepare' ? s?.target?.package ?? undefined : undefined}>
                  {page === 'prepare'
                    ? showingLive
                      ? [s?.target?.model, s?.target?.package].filter(Boolean).join(' · ')
                      : awaitingResult ? s?.session?.name : readySummaryText
                    : page === 'compare'
                      ? compareHasBoth
                        ? `A：${compareState.slots.a?.info?.name ?? compareState.slots.a?.recordId} → B：${compareState.slots.b?.info?.name ?? compareState.slots.b?.recordId} · 差值 B − A`
                        : '差值 B − A'
                      : '本地记录'}
                </span>
              </div>
            )}

            {page === 'history' && activeView && (
              <button type="button" aria-expanded={expandedReplay} onClick={() => setExpandedReplay(!expandedReplay)}>
                {expandedReplay ? '返回列表' : '放大回放'}
              </button>
            )}
            {page === 'prepare' && (showingLive || showingResult) && (
              <FloatingPanel label="采集配置" trigger="采集配置" className="frozen-config">
                <h3>{showingLive ? '本次采集目标' : '已保存的采集配置'}</h3>
                <p>{showingLive ? s?.target?.package : activeDetail?.record.target?.package}</p>
                <ul>{(showingLive ? selectedLive : activeDetail?.record.selected_metrics ?? []).map(id =>
                  <li key={id}>{names[id] ?? id}{showingLive && s?.metrics[id]?.reason ? ' · ' + s.metrics[id].reason : ''}</li>)}</ul>
              </FloatingPanel>
            )}
            {showPrepareGuide && startHint && (
              <span className="limit-note" id="start-hint" role="status">{startHint}</span>
            )}

            {page === 'prepare' && !awaitingResult && (showingLive || !activeView) && (
              <div className="capture-action-group">
              {showingLive && !preparing && (
                <button
                  className="label-mark-button"
                  title={
                    (statusSession?.label_count ?? 0) >= 1000
                      ? '已达到1000个 Label 上限'
                      : `${
                          statusSession?.current_label
                            ? `结束 ${statusSession.current_label.name} 并开始下一个 Label`
                            : '从当前时刻开始 Label1'
                        }${canEditLabel && shortcutsEnabled ? '（快捷键 M）' : ''}`
                  }
                  disabled={
                    !canEditLabel || !!prepareBusy || (statusSession?.label_count ?? 0) >= 1000
                  }
                  onClick={() => void mark()}
                >
                  <svg viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.7" aria-hidden="true">
                    <path d="M5 21V3h13l-3 4 3 4H5" />
                  </svg>
                  {prepareBusy === 'marker' ? '正在标点…' : '标点'}
                </button>
              )}
                {locked && <span className="toolbar-divider" aria-hidden="true" />}
                {locked ? (
                  operationPreparing || s?.lifecycle === 'starting' || pendingStart ? (
                    <button
                      className="danger-button"
                      onClick={e => {
                        if (e.detail < 2) void cancel();
                      }}
                      disabled={!state.connected || prepareBusy === 'cancel'}
                    >
                      取消开始
                    </button>
                  ) : (
                    <button
                      className="danger-button"
                      onClick={requestStop}
                      disabled={!canStop || prepareBusy === 'stop'}
                    >
                      {s?.lifecycle === 'saving'
                        ? '正在保存…'
                        : s?.lifecycle === 'stopping'
                          ? '正在结束…'
                          : '结束并保存'}
                    </button>
                  )
                ) : (
                  <button
                    className="primary"
                    aria-describedby={startReason ? 'prepare-target' : startHint ? 'start-hint' : undefined}
                    onClick={() => void start()}
                    disabled={!!startReason}
                  >
                    开始测试
                  </button>
                )}
              </div>
            )}

            {(page === 'history' || (page === 'prepare' && !showingLive)) && activeView && (
              <ResultToolbarActions
                core={core}
                detail={activeView.detail}
                analysisSummary={analysisSummary}
                historyIds={historyIds}
                historyLabels={historyLabels}
                historyBusy={historyBusy}
                running={running}
                connected={state.connected}
                isPrepareEnded={page === 'prepare'}
                recordPage={activeView.recordPage}
                pageOffsets={activeView.pageOffsets}
                onStartNewTest={() => {
                  setNewTest(true);
                  deviceTarget.setRetryPreparation(n => n + 1);
                  setPage('prepare');
                  clearEnded();
                }}
                onExport={() => {
                  exportTriggerRef.current =
                    document.activeElement instanceof HTMLElement ? document.activeElement : null;
                  if (compareState.comparisonExport) {
                    compareState.setComparisonExport(false);
                    setExportSelection({ enabled: false, selectedOnly: false });
                  }
                  setShowExport(v => !v);
                }}
                onSelectRange={range =>
                  act(
                    'scene-range',
                    async () => {
                      if (!range || range.to_ms <= range.from_ms)
                        throw new Error('此标记尚无可分析区间');
                      await selectRange(range);
                    },
                    page,
                  )
                }
                onOpenRecordPage={offset =>
                  act(
                    'raw',
                    () =>
                      (page === 'history' ? openHistory : openEnded)(
                        activeView.detail.record.id,
                        offset,
                        activeView.appliedRange,
                      ),
                    page,
                  )
                }
                onAddToCompare={() => {
                  compareState.setSlotFromDetail('b', activeView.detail, activeView.appliedRange);
                  if (!compareState.slots.a) compareState.setAutoOpenSlot('a');
                  setPage('compare');
                }}
                registerJob={registerJob}
                refreshDetail={refreshActiveDetail}
              />
            )}

            {showingLive && s?.lifecycle === 'recording' && !inspectorOpen && (
              <div className="live-readouts" aria-label="实时指标读数">
                {(visibleChartMetrics.length
                  ? visibleChartMetrics
                  : displayedMetrics(liveSeries, preference('chart-order', null))
                )
                  .slice(0, 3)
                  .map(id => {
                    const m = s.metrics?.[id];
                    const healthyValue =
                      m &&
                      m.health === 'valid' &&
                      typeof m.value === 'number' &&
                      Number.isFinite(m.value)
                        ? `${Number(m.value.toFixed(1))}${m.unit ? ` ${m.unit}` : ''}`
                        : '—';
                    return (
                      <span
                        key={id}
                        className="live-readout-pill"
                        title={`${liveLabels[id] ?? names[id] ?? id}：${healthyValue}`}
                      >
                        <small>{liveLabels[id] ?? names[id] ?? id}</small>
                        <b>{healthyValue}</b>
                      </span>
                    );
                  })}
              </div>
            )}

            {hasInspectorData && !preparing && (
            <button
              type="button"
              className={`inspector-toggle ${inspectorOpen ? 'active' : ''}`}
              aria-expanded={inspectorOpen}
              aria-controls="range-inspector-panel"
              onClick={() => setPageInspectorOpen(!inspectorOpen)}
            >
              {!inspectorOpen && hasInspectorData
                ? `区间统计 · ${rangeText(activeAppliedRange)}`
                : '区间统计'}
            </button>
            )}
          </div>
        )}

        <div className="workspace-notices">
          {hostError && (
            <NoticeBanner tone="danger">
              <span>{hostError}</span>
              <button className="text-button" onClick={() => core.clearError()}>
                关闭提示
              </button>
            </NoticeBanner>
          )}
          {pageError && pageError !== hostError && !rangeWarning && (
            <NoticeBanner tone="danger">
              <span>{pageError}</span>
              <div className="notice-actions">
                {page === 'prepare' && !running && !awaitingResult && (
                  <button
                    type="button"
                    onClick={() => {
                      deviceTarget.dismissedPrepareError.current = null;
                      setScopeError('prepare', null);
                      deviceTarget.setRetryPreparation(n => n + 1);
                    }}
                  >
                    重试
                  </button>
                )}
                <button
                  className="text-button"
                  onClick={() => {
                    if (page === 'prepare') deviceTarget.dismissedPrepareError.current = pageError;
                    setScopeError(page, null);
                  }}
                >
                  关闭提示
                </button>
              </div>
            </NoticeBanner>
          )}
          {comparing && comparisonSummary.error && (
            <NoticeBanner tone="danger">
              <span>B 侧统计读取失败 · {comparisonSummary.error}</span>
              <button onClick={comparisonSummary.retry}>重新计算统计</button>
            </NoticeBanner>
          )}
          {page === 'compare' && compareState.slotNotice && (
            <NoticeBanner tone="warning">
              <span>{compareState.slotNotice}</span>
              <button className="text-button" onClick={() => compareState.setSlotNotice(null)}>
                关闭提示
              </button>
            </NoticeBanner>
          )}
          {!state.connected && (!isConnecting || connectTimedOut) && (
            <NoticeBanner tone="warning">
              <span>{state.host.reason || '正在连接采集服务，恢复后自动确认状态。'}</span>
              <button onClick={() => void core.start()}>重试连接</button>
            </NoticeBanner>
          )}
          {statusSession && s?.lifecycle === 'ended' && s.persistence !== 'committed' && page === 'prepare' && (
            <NoticeBanner tone="warning">
              <span>测试已结束，保存状态需要确认。请到本地记录校验并恢复。</span>
            </NoticeBanner>
          )}
          {statusSession?.unobservable_remaining_ms != null && showingLive && (
            <NoticeBanner tone="warning">
              <span>
                暂时没有可采集的数据（可能原因：设备断开、应用退到后台或屏幕关闭）。恢复后自动继续；剩余{' '}
                {Math.ceil(statusSession.unobservable_remaining_ms / 1000)} 秒后将自动结束并保存
              </span>
              <button
                type="button"
                className="danger-button"
                onClick={requestStop}
                disabled={!canStop || prepareBusy === 'stop'}
              >
                立即结束并保存
              </button>
            </NoticeBanner>
          )}
        </div>

        {page === 'diagnostics' ? (
          <DiagnosticsPage
            core={core}
            running={running}
            connected={state.connected}
            host={state.host}
            snapshot={s}
            statusSession={statusSession}
            deviceOnline={deviceTarget.deviceOnline}
            selectedDevice={deviceTarget.selectedDevice}
            lastDevicesCheck={deviceTarget.lastDevicesCheck}
            onRefreshDevices={deviceTarget.refreshDevicesNow}
            headingRef={mainHeadingRef}
          />
        ) : (
          <>
            {showingLive && !preparing && (
              <div className="scene-strip">
                <SceneConditions
                  enabled={changeConditions}
                  value={nextConditions}
                  onApply={(enabled, conditions) => {
                    setChangeConditions(enabled);
                    setNextConditions(conditions);
                  }}
                />
                {statusSession?.current_label && (
                  <span className="subtle">当前 Label：{statusSession.current_label.name}</span>
                )}
              </div>
            )}

            {page === 'compare' && (
              <CompareWorkspace
                rangeWarning={rangeWarning}
                dismissRangeWarning={() => setScopeError('compare', null)}
                core={core}
                connected={state.connected}
                slots={compareState.slots}
                autoOpenSlot={compareState.autoOpenSlot}
                onAutoOpened={() => compareState.setAutoOpenSlot(null)}
                onPickSlot={(side, rec) => void compareState.selectSlot(side, rec)}
                onClearSlot={compareState.clearSlot}
                onSwap={compareState.swapSlots}
                onOpenInHistory={id => {
                  if (historyState.hasActiveFilters) historyState.clearFilters();
                  setPage('history');
                  void act('record', () => openHistory(id), 'history');
                }}
                onRangeMode={compareState.setSlotRangeMode}
                onSelectLabel={compareState.setSlotLabel}
                onCustomBounds={compareState.setSlotCustomBounds}
                compareStatistic={compareState.compareStatistic}
                setCompareStatistic={compareState.setCompareStatistic}
                regression={regression}
                setRegression={setRegression}
                comparison={compareState.comparison}
                result={compareState.result} readyToCompare={compareState.ready}
                setComparison={compareState.setComparison}
                compareBusy={compareBusy}
                onRunCompare={() =>
                  void act(
                    'compare',
                    async () => {
                      if (await compareState.run()) setCompareViewTab('table');
                    },
                    'compare',
                  )
                }
                onExportComparison={() => {
                  exportTriggerRef.current =
                    document.activeElement instanceof HTMLElement ? document.activeElement : null;
                  if (!compareState.comparisonExport) {
                    compareState.setComparisonExport(true);
                    setExportSelection({ enabled: false, selectedOnly: false });
                  }
                  setShowExport(true);
                }}
                viewTab={compareViewTab}
                setViewTab={setCompareViewTab}
              />
            )}

            {exportTargetDetail && (
              <FloatingPanel
                label={
                  compareState.comparisonExport
                    ? 'A/B 比较报告 + 双方原始 Excel'
                    : 'HTML 报告 + 原始 Excel'
                }
                closeLabel="收起"
                className="export-overlay"
                anchorRef={exportTriggerRef}
                open={showExport}
                onOpenChange={setShowExport}
              >
                <div className="export-panel">
                  <div className="export-source">
                    {compareState.comparisonExport && compareState.slots.a && (
                      <p>A · {compareState.slots.a.info?.name} · {exportSelection.enabled ? '按 Label 选择' : rangeText(compareState.slots.a.range)}</p>
                    )}
                    <p>{compareState.comparisonExport ? 'B · ' : ''}{exportTargetDetail.record.name} · {exportSelection.enabled ? '按 Label 选择' : rangeText(activeAppliedRange)}</p>
                    <small>每次导出保存到 reports 下的独立文件夹</small>
                  </div>
                  <ReportSelection
                    core={core}
                    detail={exportTargetDetail}
                    comparison={compareState.comparisonExport}
                    recordA={compareState.slots.a?.recordId ?? ''}
                    value={exportSelection}
                    onChange={setExportSelection}
                  />
                  <label className="inline-choice">
                    <input
                      type="checkbox"
                      checked={includeShots}
                      onChange={e => setIncludeShots(e.target.checked)}
                    />
                    携带范围内截图
                  </label>
                  <label>
                    携带设备日志
                    <select value={includeLogs} onChange={e => setIncludeLogs(e.target.value)}>
                      <option value="none">不携带</option>
                      <option value="selection">当前选区片段（最多200条，注明截断）</option>
                      <option value="full">完整设备日志</option>
                    </select>
                  </label>
                  <div className="actions">
                    <small id="export-scope" role="status" className="export-scope">
                      {exportScope(exportSelection.enabled, exportSelection.selectedOnly,
                        !!activeAppliedRange || (compareState.comparisonExport && !!compareState.slots.a?.range),
                        includeShots, includeLogs)}
                    </small>
                    <button aria-describedby="export-scope" onClick={() => void beginExport()} disabled={exportDisabled} aria-busy={exportPending}>
                      {exportPending ? '正在提交导出…' : '导出 HTML 与 Excel'}
                    </button>
                  </div>
                  {savedMessage && <p role="status">{savedMessage}</p>}
                </div>
              </FloatingPanel>
            )}

            <CaptureAvailability
              items={
                showingResult
                  ? activeDetail?.record.unavailable_metrics
                  : showingLive
                    ? statusSession?.unavailable_metrics
                    : undefined
              }
            />
            {showingLive && !preparing && statusSession && s && <CaptureProgress snapshot={s} labels={names} />}

            {awaitingResult ? (
              <section className="prepare-empty-guide" aria-label="读取保存结果">
                <div className="guide-card">
                  <h3>测试已保存</h3>
                  {savedResult.error ? (
                    <>
                      <p role="alert">读取结果失败 · {savedResult.error}</p>
                      <button className="primary" disabled={!state.connected} onClick={savedResult.retry}>
                        重新加载结果
                      </button>
                      <button onClick={() => setNewTest(true)}>开始新测试</button>
                    </>
                  ) : <p role="status">{state.connected ? '正在加载测试结果…' : '等待采集服务连接…'}</p>}
                </div>
              </section>
            ) : preparing ? (
              <StartupLoading
                session={statusSession}
                operation={operationPreparing ? s?.start_operation : undefined}
                progress={
                  operationPreparing
                    ? s?.start_operation ?? undefined
                    : pendingStart
                      ? undefined
                      : statusSession?.startup
                }
                selected={
                  operationPreparing
                    ? s?.start_operation?.requested_metrics ?? selected
                    : pendingStart
                      ? selected
                      : statusSession?.selected_metrics ?? selected
                }
                labels={names}
              />
            ) : showPrepareGuide ? (
              <section className="prepare-layout" aria-label="设备与采集设置">
              <PrepareSidebar
                core={core}
                snapshot={locked||deviceTarget.confirmed||showingResult?s:s?{...s,target:null,capabilities:[],frame_target:undefined}:s}
                connected={state.connected}
                locked={locked}
                preparing={preparing}
                statusSession={statusSession}
                prepareBusy={prepareBusy}
                devices={deviceTarget.devices}
                lastDevicesCheck={deviceTarget.lastDevicesCheck}
                openDiagnostics={() => setPage('diagnostics')}
                setDevices={deviceTarget.setDevices}
                serial={deviceTarget.serial}
                setSerial={deviceTarget.setSerial}
                selectedDevice={deviceTarget.selectedDevice}
                deviceOnline={deviceTarget.deviceOnline}
                hasUnauthorizedDevice={deviceTarget.hasUnauthorizedDevice}
                hasOfflineDevice={deviceTarget.hasOfflineDevice}
                apps={deviceTarget.apps}
                setApps={deviceTarget.setApps}
                packageName={deviceTarget.packageName}
                setPackageName={deviceTarget.setPackageName}
                foregroundApps={deviceTarget.foregroundApps}
                appSearch={deviceTarget.appSearch}
                setAppSearch={deviceTarget.setAppSearch}
                recentTargets={deviceTarget.recentTargets}
                includeSystem={deviceTarget.includeSystem}
                setIncludeSystem={deviceTarget.setIncludeSystem}
                setProcessChoice={deviceTarget.setProcessChoice}
                processCandidates={deviceTarget.processCandidates}
                setProcessCandidates={deviceTarget.setProcessCandidates}
                recheckingTarget={deviceTarget.recheckingTarget}
                selectionGeneration={deviceTarget.selectionGeneration}
                setRetryPreparation={deviceTarget.setRetryPreparation}
                onClearDetail={clearEnded}
                onPrepareError={msg => setScopeError('prepare', msg)}
                onSelectWindow={layer =>
                  void act(
                    'window',
                    async () => {
                      await core.command('select_window', { layer_name: layer });
                      deviceTarget.confirm();
                    },
                    'prepare',
                  )
                }
                onProbe={() =>
                  void act(
                    'probe',
                    async () => {
                      if (!deviceTarget.confirmed || !s?.target) {
                        deviceTarget.setRetryPreparation(n => n + 1);
                        return;
                      }
                      await core.command('probe');
                    },
                    'prepare',
                  )
                }
                selected={selected}
                setSelected={setSelected}
                selectedLive={selectedLive}
                capMap={capMap}
                unavailable={unavailable}
                strictStart={strictStart}
                setStrictStart={setStrictStart}
                samplePeriod={samplePeriod}
                setSamplePeriod={setSamplePeriod}
                testName={testName}
                setTestName={setTestName}
                targetFps={targetFps}
                setTargetFps={setTargetFps}
                expectation={expectation}
                setExpectation={setExpectation}
                thresholdRules={thresholdRules}
                setThresholdRules={setThresholdRules}
                freeSpace={freeSpace}
                attachmentOptions={attachmentOptions}
                setAttachmentOptions={setAttachmentOptions}
                templateName={templateName}
                setTemplateName={setTemplateName}
                templates={templates}
                setTemplates={setTemplates}
                fpsLow={fpsLow}
                setFpsLow={setFpsLow}
                shortcutsEnabled={shortcutsEnabled}
                setShortcutsEnabled={setShortcutsEnabled}
                targetWidth={targetWidth}
                onTargetWidth={width => { setTargetWidth(width); savePreference('target-width', width); }}
              />
              </section>
            ) : showHistoryEmptyMain ? (
              <section className="prepare-empty-guide" aria-label="历史记录空态">
                <div className="guide-card history-empty-card">
                  <h3>还没有已保存的测试记录</h3>
                  <p className="subtle">完成一次性能测试或导入 .aprof 数据包后，即可在此回放曲线并导出报告。</p>
                  <div className="actions">
                    {!locked && <button type="button" className="primary" onClick={() => {clearEnded();setNewTest(true);setPage('prepare');}}>
                      开始新测试
                    </button>}
                    <button
                      type="button"
                      disabled={running || !state.connected}
                      onClick={() => {
                        setImportOpen(true);
                      }}
                    >
                      导入记录
                    </button>
                  </div>
                </div>
              </section>
            ) : page === 'history' && !historyView ? (
              <section className="prepare-empty-guide" aria-label="历史记录状态">
                <div className="guide-card">
                  {historyState.historyError ? (
                    <>
                      <h3>读取历史记录失败</h3>
                      <p role="alert">{historyState.historyError}</p>
                      <button className="primary" disabled={!state.connected}
                        onClick={() => void historyState.refreshHistory()}>重新加载记录</button>
                    </>
                  ) : <p role="status">{!state.connected ? '等待采集服务连接…'
                    : historyState.historyLoading || historyState.filterChanging || historyBusy === 'record'
                      ? '正在加载记录…' : !historyState.records.length && historyState.hasActiveFilters
                        ? '请调整筛选条件后选择记录' : '本地记录'}</p>}
                </div>
              </section>
            ) : showCompareEmptyMain || (page === 'compare' && compareViewTab === 'table') ? null : (
              <MetricWorkspace
                key={showingLive?'live':page}
                viewport={showingLive?liveViewport:page==='history'?replayViewport:page==='compare'?compareViewport:endedViewport}
                metadataRevision={
                  showingLive ? statusSession?.metadata_revision : activeDetail?.record.metadata_revision
                }
                currentLabel={showingLive ? statusSession?.current_label : undefined}
                savedLabels={showingResult ? activeDetail?.markers : undefined}
                onEditLabel={
                  canEditLabel
                    ? label =>
                        setEditingLabel({
                          label,
                          recordId: recordId!,
                          revision: statusSession!.metadata_revision,
                        })
                    : undefined
                }
                origin={
                  showingLive
                    ? statusSession?.actual_start_host_ns ?? '0'
                    : activeDetail?.record.actual_start_host_ns ?? '0'
                }
                fpsThreshold={
                  showingLive ? fpsLow : activeDetail?.record.statistics_thresholds?.fps_low ?? 55
                }
                status={
                  showingLive ? (
                    <LiveFrameCounts
                      ids={selectedLive.filter(isToolJank)}
                      snapshot={s!}
                      summary={!live.range && !live.pending ? live.summary ?? undefined : undefined}
                    />
                  ) : undefined
                }
                core={core}
                recordId={recordId}
                durationMs={recordDuration}
                metrics={workingMetrics}
                labels={workingLabels}
                live={showingLive}
                selection={activeAppliedRange}
                onSelection={range => { if (rangeWarning) setScopeError('compare', null); void selectRange(range); }}
                onVisibleMetricsChange={setVisibleChartMetrics}
                onError={setActivePageError}
                compare={
                  page === 'compare' && compareState.slots.a?.recordId
                    ? {
                        recordId: compareState.slots.a.recordId,
                        ...(compareState.slots.a.range ? { range: compareState.slots.a.range } : {}),
                      }
                    : undefined
                }
              />
            )}

            {page !== 'compare' && (
              <EvidenceDock
                core={core}
                record={showingResult ? activeDetail?.record : undefined}
                liveSession={showingLive ? statusSession : undefined}
                range={activeAppliedRange}
                origin={
                  showingLive
                    ? statusSession?.actual_start_host_ns ?? '0'
                    : activeDetail?.record.actual_start_host_ns ?? '0'
                }
                onRange={range => void selectRange(range)}
                onError={setActivePageError}
              />
            )}
          </>
        )}
      </main>

      {inspectorOpen && (
        <RangeInspector
          title={page === 'compare' ? 'B · 区间统计' : '区间统计'}
          live={showingLive}
          onCollapse={() => setPageInspectorOpen(false)}
          onCancel={comparing ? undefined : analysis.cancel}
          emptyMessage={comparing ? comparisonSummary.error ?? compareState.slots.b?.rangeError ?? '正在读取 B 记录…' : undefined}
          resultRange={comparing ? activeAppliedRange : analysis.summaryFor}
          summary={analysisSummary}
          pending={summaryPending}
          range={activeAppliedRange}
          labels={workingLabels}
        />
      )}

      <StatusBar
        statusDotTone={statusDotTone}
        statusBarText={statusBarText}
        connected={state.connected}
        saveDirectory={s?.save_directory}
        onOpenSaveDirectory={() =>
          void act('open-dir', () => core.openSaveDirectory(), page)
        }
        running={running}
        page={page}
        canStop={canStop}
        stopBusy={prepareBusy === 'stop'}
        onRequestStop={requestStop}
        jobsSlot={
          <JobDrawer
            open={showJobs}
            onOpenChange={setShowJobs}
            activeOrFailedJobs={activeOrFailedJobs}
            core={core}
            jobs={jobs}
            auxJobs={auxJobs}
            setAuxJobs={setAuxJobs}
            exportPollError={exportPollError}
            onOpenExport={(jobId, kind) =>
              void act('open-export', () => core.openExport(jobId, kind), 'global')
            }
            onRetryExport={jobId =>
              void act(
                'retry-export',
                async () => {
                  const updated = await core.command<ExportJob>('retry_export', { job_id: jobId });
                  setJobs(old => old.map(x => (x.id === jobId ? updated : x)));
                },
                'global',
              )
            }
            onCancelExport={jobId =>
              void act(
                'cancel-export',
                async () => {
                  const updated = await core.command<ExportJob>('cancel_export', { job_id: jobId });
                  setJobs(old => old.map(x => (x.id === jobId ? updated : x)));
                },
                'global',
              )
            }
            onImported={id => {
              if (historyState.hasActiveFilters) historyState.clearFilters();
              setPage('history');
              void act(
                'imported',
                async () => {
                  if(page==='history') await historyState.refreshHistory();
                  await openHistory(id);
                },
                'history',
              );
            }}
            onMaintenanceSucceeded={handleMaintenanceSucceeded}
          />
        }
      />
    </div>
  );
}
