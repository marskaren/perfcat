import { useCallback, useEffect, useMemo, useRef, useState, useSyncExternalStore } from 'react';
import type { CSSProperties } from 'react';
import { bridge, errorText } from './bridge';
import type { CoreBridge } from './bridge';
import { UIStartTiming } from './start-timing';
import type { StartTiming } from './start-timing';
import { active } from './protocol';
import type { Comparison, ExportJob, RecordDetail, Summary } from './protocol';
import { MetricWorkspace } from './MetricWorkspace';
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
import type { ThresholdRule } from './ThresholdSettings';
import { attachmentsOff } from './AttachmentSettings';
import type { AttachmentOptions } from './AttachmentSettings';
import { ImportRecordForm } from './HistoryActions';
import type { AuxJob } from './HistoryActions';
import { SceneConditions } from './SceneActions';
import type { Conditions } from './SceneActions';
import { ReportSelection } from './ReportSelection';
import type { ExportSelection } from './ReportSelection';
import { projectMetrics, summaryIds, componentLabels } from './metric-components';
import {
  capabilityTiming,
  formatDuration,
  framePreset,
  isToolJank,
  lifecycleNames,
  names,
} from './constants';
import type { PageId } from './constants';
import { NoticeBanner } from './components/NoticeBanner';
import { ConfirmDialog } from './components/ConfirmDialog';
import { PrepareEmptyGuide } from './components/EmptyGuide';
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

interface LoadedRecordView {
  detail: RecordDetail;
  recordPage: number;
  pageOffsets: number[];
  appliedRange?: TimeRange;
  rangeSummary: Summary | null;
  summaryFor?: TimeRange;
}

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
  const [exportPollError, setExportPollError] = useState<string | null>(null);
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

  const [selected, setSelectedState] = useState<string[]>(() => {
    const saved = preference<string[] | null>('selected-metrics', null);
    if (!Array.isArray(saved)) return framePreset;
    const valid = saved.filter(id => typeof id === 'string' && Object.hasOwn(names, id));
    return valid.length > 0 ? valid : framePreset;
  });
  const setSelected: typeof setSelectedState = useCallback(next => {
    setSelectedState(old => {
      const value = typeof next === 'function' ? next(old) : next;
      savePreference('selected-metrics', value);
      return value;
    });
  }, []);
  const [strictStart, setStrictStartState] = useState<boolean>(() =>
    preference<boolean>('strict-start', false),
  );
  const setStrictStart: typeof setStrictStartState = useCallback(next => {
    setStrictStartState(old => {
      const value = typeof next === 'function' ? next(old) : next;
      savePreference('strict-start', value);
      return value;
    });
  }, []);
  const [attachmentOptions, setAttachmentOptionsState] = useState<AttachmentOptions>(() => {
    const saved = preference<AttachmentOptions | null>('attachment-options', null);
    if (
      saved &&
      ['off', 'manual', 'periodic'].includes(saved.screenshots) &&
      ['off', 'target', 'device'].includes(saved.logs)
    ) {
      return {
        screenshots: saved.screenshots,
        logs: saved.logs,
        screenshot_period_seconds: [2, 5, 10].includes(saved.screenshot_period_seconds)
          ? saved.screenshot_period_seconds
          : 5,
      };
    }
    return attachmentsOff;
  });
  const setAttachmentOptions: typeof setAttachmentOptionsState = useCallback(next => {
    setAttachmentOptionsState(old => {
      const value = typeof next === 'function' ? next(old) : next;
      savePreference('attachment-options', value);
      return value;
    });
  }, []);

  const [includeShots, setIncludeShots] = useState(true);
  const [includeLogs, setIncludeLogs] = useState('full');
  const [exportSelection, setExportSelection] = useState<ExportSelection>({
    enabled: false,
    selectedOnly: false,
  });
  const [testName, setTestName] = useState('');
  const [targetFps, setTargetFps] = useState('');
  const [expectation, setExpectation] = useState('unknown');
  const [changeConditions, setChangeConditions] = useState(false);
  const [nextConditions, setNextConditions] = useState<Conditions>({
    target_fps: null,
    update_expectation: 'unknown',
  });
  const [samplePeriod, setSamplePeriodState] = useState<number>(() => {
    const saved = preference<number>('sample-period-ms', 1000);
    return [500, 1000, 2000].includes(saved) ? saved : 1000;
  });
  const setSamplePeriod: typeof setSamplePeriodState = useCallback(next => {
    setSamplePeriodState(old => {
      const value = typeof next === 'function' ? next(old) : next;
      savePreference('sample-period-ms', value);
      return value;
    });
  }, []);

  const [pendingStart, setPendingStart] = useState<string | null>(null);
  const pendingStartRef = useRef<string | null>(null);

  const startTiming = useRef<UIStartTiming | null>(null);
  if (!startTiming.current) startTiming.current = new UIStartTiming();
  const logStartTiming = useCallback(
    (timing: StartTiming) => {
      void core.recordStartTiming(timing).catch(() => {});
    },
    [core],
  );
  useEffect(() => {
    for (const timing of startTiming.current!.observeAll(s)) logStartTiming(timing);
  }, [s, logStartTiming]);

  // Separate selection states: historySelection vs endedResult vs compareSlots
  const recordGeneration = useRef({ history: 0, ended: 0 });
  const [historyView, setHistoryView] = useState<LoadedRecordView | null>(null);
  const [endedView, setEndedView] = useState<LoadedRecordView | null>(null);
  const [liveRange, setLiveRange] = useState<TimeRange | undefined>();
  const [liveRangeSummary, setLiveRangeSummary] = useState<Summary | null>(null);
  const [liveSummaryFor, setLiveSummaryFor] = useState<TimeRange | undefined>();
  const [liveSummaryRecord, setLiveSummaryRecord] = useState('');
  const [compareViewTab, setCompareViewTab] = useState<'table' | 'chart'>('chart');
  const [compareBSummary, setCompareBSummary] = useState<Summary | null>(null);
  const [compareBSummaryFor, setCompareBSummaryFor] = useState<TimeRange | undefined>();

  const [jobs, setJobs] = useState<ExportJob[]>([]);
  const [auxJobs, setAuxJobs] = useState<AuxJob[]>([]);
  const [showExport, setShowExport] = useState(false);
  const [savedMessage, setSavedMessage] = useState('');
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
    if (s?.export_jobs)
      setJobs(old => {
        const next = s.export_jobs.map(j => ({ ...old.find(v => v.id === j.id), ...j }));
        return JSON.stringify(old) === JSON.stringify(next) ? old : next;
      });
  }, [s?.export_jobs]);

  useEffect(() => {
    const recovered: AuxJob[] = [
      ...(s?.archive_jobs ?? []).map(j => ({ ...j, type: 'archive' as const })),
      ...(s?.maintenance_jobs ?? []).map(j => ({ ...j, type: 'maintenance' as const })),
    ];
    if (recovered.length)
      setAuxJobs(old => {
        const ids = new Set(recovered.map(j => j.id));
        const next = [
          ...old.filter(j => !ids.has(j.id)),
          ...recovered.map(j => ({ ...old.find(v => v.id === j.id), ...j })),
        ];
        return JSON.stringify(old) === JSON.stringify(next) ? old : next;
      });
  }, [s?.archive_jobs, s?.maintenance_jobs]);

  useEffect(() => {
    if (
      !state.connected ||
      !jobs.some(
        j =>
          !['succeeded', 'failed', 'cancelled'].includes(j.status) ||
          (j.status === 'succeeded' && !j.html_path),
      )
    )
      return;
    let alive = true;
    let pending = false;
    const timer = setInterval(async () => {
      if (pending) return;
      pending = true;
      try {
        const updates = await Promise.all(
          jobs.map(j =>
            ['succeeded', 'failed', 'cancelled'].includes(j.status) &&
            !(j.status === 'succeeded' && !j.html_path)
              ? Promise.resolve(j)
              : core.command<ExportJob>('get_export', { job_id: j.id }),
          ),
        );
        if (alive) {
          setJobs(updates);
          setExportPollError(null);
        }
      } catch (e) {
        if (alive) setExportPollError(errorText(e));
      } finally {
        pending = false;
      }
    }, 1000);
    return () => {
      alive = false;
      clearInterval(timer);
    };
  }, [jobs, core, state.connected]);

  const notifiedMaintenance = useRef<Set<string>>(new Set());
  const maintenanceCallbackRef = useRef<((job: AuxJob) => void) | null>(null);

  useEffect(() => {
    const isTerm = (st: string) => ['succeeded', 'failed', 'cancelled'].includes(st);
    for (const j of auxJobs) {
      if (j.type === 'maintenance' && j.status === 'succeeded' && !notifiedMaintenance.current.has(j.id)) {
        notifiedMaintenance.current.add(j.id);
        maintenanceCallbackRef.current?.(j);
      }
    }
    if (!state.connected || !auxJobs.some(j => !isTerm(j.status) || !j.details_loaded)) return;
    let alive = true;
    let pending = false;
    const timer = setInterval(async () => {
      if (pending) return;
      pending = true;
      try {
        const next = await Promise.all(
          auxJobs.map(async j =>
            isTerm(j.status) && j.details_loaded
              ? j
              : {
                  ...(await core.command<Omit<AuxJob, 'type'>>(
                    j.type === 'archive' ? 'get_archive' : 'get_maintenance',
                    { job_id: j.id },
                  )),
                  type: j.type,
                  details_loaded: isTerm(j.status),
                },
          ),
        );
        if (alive) setAuxJobs(next);
      } catch (e) {
        if (alive) setExportPollError(errorText(e));
      } finally {
        pending = false;
      }
    }, 1000);
    return () => {
      alive = false;
      clearInterval(timer);
    };
  }, [auxJobs, core, state.connected]);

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
          : !selected.length
            ? '至少选择一项采集指标'
            : unavailable.length === selected.length
              ? '当前所选指标均已确认不支持，请调整指标或重新检查'
              : targetFps.trim() && !(Number(targetFps) > 0 && Number(targetFps) <= 480)
                ? '目标帧率应大于 0 且不超过 480'
                : (strictStart || selected.length === 1) &&
                    selected.includes('slow_frames') &&
                    (!targetFps.trim() || expectation === 'on_demand')
                  ? '工具慢帧需要目标帧率，且画面更新预期不能为按需更新'
                  : !s?.allowed_actions.start?.enabled
                    ? s?.allowed_actions.start?.reason || '准备条件尚未满足'
                    : '';
  const startButtonLabel =
    !strictStart && unavailable.length && unavailable.length < selected.length
      ? '开始测试（采集可用项）'
      : '开始测试';
  const readySummaryText = useMemo(() => {
    if (startReason) return startReason;
    const transport =
      deviceTarget.serial.includes(':') || deviceTarget.serial.includes('._tcp') ? 'Wi-Fi' : 'USB';
    const deviceModel =
      s?.target?.model || deviceTarget.selectedDevice?.model || deviceTarget.serial;
    const versionText = s?.target?.version_name ? ` v${s.target.version_name}` : '';
    return `已就绪：${deviceModel} (${transport}) · ${deviceTarget.packageName}${versionText} · 已选 ${selected.length} 项指标`;
  }, [
    startReason,
    deviceTarget.serial,
    deviceTarget.selectedDevice?.model,
    deviceTarget.packageName,
    s?.target?.model,
    s?.target?.version_name,
    selected.length,
  ]);

  const [sidebarWidth, setSidebarWidth] = useState(() =>
    preference('sidebar-width', window.innerWidth >= 1600 ? 300 : 240),
  );
  const [collapsed, setCollapsed] = useState(() =>
    preference('sidebar-collapsed', window.innerWidth < 560),
  );
  const [showJobs, setShowJobs] = useState(false);
  const [newTest, setNewTest] = useState(false);
  const [summaryPending, setSummaryPending] = useState(false);
  const [fpsLow, setFpsLow] = useState(() => preference('fps-low', 55));
  const [shortcutsEnabled, setShortcutsEnabledState] = useState(() =>
    preference('capture-shortcuts-enabled', true),
  );
  const setShortcutsEnabled = useCallback((enabled: boolean) => {
    setShortcutsEnabledState(enabled);
    savePreference('capture-shortcuts-enabled', enabled);
  }, []);
  const [visibleChartMetrics, setVisibleChartMetrics] = useState<string[]>([]);
  const exportTriggerRef = useRef<HTMLElement | null>(null);
  const [regression, setRegression] = useState(() => preference('fps-regression', 5));
  const [thresholdRules, setThresholdRules] = useState<ThresholdRule[]>(() =>
    preference('absolute-thresholds', []),
  );
  const [templateName, setTemplateName] = useState('');
  const [templates, setTemplates] = useState<Record<string, string[]>>(() =>
    preference('capture-templates', {}),
  );
  const summaryQuery = useRef<{ id: string; manual: boolean } | null>(null);
  const summaryGeneration = useRef(0);
  const endedLoaded = useRef('');

  const openRecordInto = useCallback(
    async (
      target: 'history' | 'ended',
      id: string,
      offset = 0,
      range?: { from_ms: number; to_ms: number },
    ) => {
      const request = ++recordGeneration.current[target];
      ++summaryGeneration.current;
      setSummaryPending(false);
      if (summaryQuery.current) {
        void core.command('cancel_query', { query_id: summaryQuery.current.id }).catch(() => {});
        summaryQuery.current = null;
      }
      const result = await core.command<RecordDetail>('read_record', {
        record_id: id,
        offset,
        limit: 200,
        ...(range ? { interval: range } : {}),
      });
      if (request !== recordGeneration.current[target]) return;
      const update = (old: LoadedRecordView | null): LoadedRecordView => {
        const prevOffsets = old && old.detail.record.id === id ? old.pageOffsets : [0];
        const nextOffsets =
          offset === 0
            ? [0]
            : prevOffsets.includes(offset)
              ? prevOffsets.slice(0, prevOffsets.indexOf(offset) + 1)
              : [...prevOffsets, offset];
        return {
          detail: result,
          recordPage: offset,
          pageOffsets: nextOffsets,
          appliedRange: range,
          rangeSummary: result.summary,
          summaryFor: range,
        };
      };
      if (target === 'history') setHistoryView(update);
      else setEndedView(update);
      setShowExport(false);
    },
    [core],
  );

  // U09: Auto-select 1st ended record when entering history with no selection
  const autoSelectingId = useRef<string | null>(null);
  useEffect(() => {
    if (page !== 'history' || !state.connected || !historyState.historyLoadedOnce) return;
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
          await openRecordInto('history', first.id);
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
    historyState.records,
    historyView,
    act,
    openRecordInto,
  ]);

  // Query range summary for Compare B slot when its range changes
  useEffect(() => {
    const bSlot = compareState.slots.b;
    if (!bSlot?.detail) {
      setCompareBSummary(null);
      setCompareBSummaryFor(undefined);
      return;
    }
    if (!bSlot.range) {
      setCompareBSummary(bSlot.detail.summary);
      setCompareBSummaryFor(undefined);
      return;
    }
    let alive = true;
    const queryId = crypto.randomUUID();
    void core
      .command<{ summary: Summary }>('query_range_summary', {
        record_id: bSlot.recordId,
        interval: bSlot.range,
        query_id: queryId,
      })
      .then(r => {
        if (alive) {
          setCompareBSummary(r.summary);
          setCompareBSummaryFor(bSlot.range);
        }
      })
      .catch(e => {
        if (alive) setScopeError('compare', errorText(e));
      });
    return () => {
      alive = false;
      void core.command('cancel_query', { query_id: queryId }).catch(() => {});
    };
  }, [
    core,
    compareState.slots.b?.recordId,
    compareState.slots.b?.detail,
    compareState.slots.b?.range?.from_ms,
    compareState.slots.b?.range?.to_ms,
    setScopeError,
  ]);

  const start = async () => {
    if (startReason || pendingStartRef.current) return;
    const operation = crypto.randomUUID();
    for (const timing of startTiming.current!.begin(operation, s!.core_instance_id))
      logStartTiming(timing);
    ++recordGeneration.current.ended;
    ++summaryGeneration.current;
    setNewTest(false);
    setEndedView(null);
    setLiveRange(undefined);
    setLiveRangeSummary(null);
    setLiveSummaryFor(undefined);
    pendingStartRef.current = operation;
    setPendingStart(operation);
    setScopeError('prepare', null);
    try {
      await core.command(
        'start',
        {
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

  const registerJob = async (id: string, type: AuxJob['type']) => {
    const job = await core.command<Omit<AuxJob, 'type'>>(
      type === 'archive' ? 'get_archive' : 'get_maintenance',
      { job_id: id },
    );
    setAuxJobs(old => [...old.filter(j => j.id !== id), { ...job, type }]);
  };

  const handleMaintenanceSucceeded = useCallback(
    (job: AuxJob) => {
      void historyState.refreshHistory();
      if (job.record_id) {
        if (historyView?.detail.record.id === job.record_id) {
          setHistoryView(null);
        }
        if (endedView?.detail.record.id === job.record_id) {
          setEndedView(null);
        }
        compareState.handleDeletedRecord(job.record_id);
      }
    },
    [historyState.refreshHistory, historyView?.detail.record.id, endedView?.detail.record.id, compareState.handleDeletedRecord],
  );
  maintenanceCallbackRef.current = handleMaintenanceSucceeded;

  const hostError = state.error;
  const pageError = pageErrors[page];
  const locked = running || !!pendingStart;
  const showingLive = page === 'prepare' && locked;
  const activeView =
    page === 'history'
      ? historyView
      : page === 'prepare' && !newTest && s?.lifecycle === 'ended'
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
  const statusSession =
    !pendingStart &&
    !newTest &&
    (!s?.start_operation || s.start_operation.start_operation_id === s.session?.start_operation_id)
      ? s?.session ?? undefined
      : undefined;

  const activeAppliedRange = showingLive
    ? liveRange
    : page === 'compare'
      ? compareState.slots.b?.range
      : activeView?.appliedRange;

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

  const recordDuration = showingLive
    ? s?.session?.elapsed_ms ?? 0
    : activeDetail
      ? recordDurationMs(activeDetail.record)
      : 0;

  const beginExport = () =>
    act('export', async () => {
      const exportDetail = compareState.comparisonExport ? compareBDetail : activeDetail;
      if (!exportDetail) return;
      let payload: Record<string, unknown> = compareState.comparisonExport
        ? {
            ...compareState.buildComparisonPayload(regression),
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
      const response = await core.command<{ job_id: string }>(
        compareState.comparisonExport ? 'export_comparison' : 'export_report',
        payload,
      );
      const job = await core.command<ExportJob>('get_export', { job_id: response.job_id });
      setJobs(old => [...old.filter(j => j.id !== job.id), job]);
      setShowExport(false);
      setShowJobs(true);
      setSavedMessage('正在生成报告，完成后可打开报告或所在文件夹。');
    });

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

  const lifecycleText = operationPreparing
    ? '采集准备中'
    : s
      ? lifecycleNames[s.lifecycle]
      : '正在连接采集服务';

  const selectRange = async (range?: TimeRange) => {
    if (page === 'compare') {
      compareState.setSlotChartRange('b', range);
      return;
    }
    if (!recordId) return;
    const targetScope = showingLive ? 'live' : page === 'history' ? 'history' : 'ended';
    const current = ++summaryGeneration.current;
    if (targetScope === 'live') setLiveRange(range);
    else if (targetScope === 'history')
      setHistoryView(old => (old ? { ...old, appliedRange: range } : old));
    else setEndedView(old => (old ? { ...old, appliedRange: range } : old));
    setSummaryPending(true);
    if (summaryQuery.current)
      void core.command('cancel_query', { query_id: summaryQuery.current.id }).catch(() => {});
    const queryId = crypto.randomUUID();
    summaryQuery.current = { id: queryId, manual: true };
    try {
      const result = await core.command<{ summary: Summary; query_id: string; actual_interval?: TimeRange }>(
        'query_range_summary',
        { record_id: recordId, ...(range ? { interval: range } : {}), query_id: queryId },
      );
      if (current === summaryGeneration.current) {
        const actual = range ? result.actual_interval ?? range : undefined;
        if (targetScope === 'live') {
          setLiveRange(actual);
          setLiveRangeSummary(result.summary);
          setLiveSummaryFor(actual);
          setLiveSummaryRecord(recordId);
          setFetchedStable(!!actual && actual.to_ms <= currentElapsedMs - 3000);
        } else if (targetScope === 'history') {
          setHistoryView(old =>
            old && old.detail.record.id === recordId
              ? { ...old, appliedRange: actual, rangeSummary: result.summary, summaryFor: actual }
              : old,
          );
        } else {
          setEndedView(old =>
            old && old.detail.record.id === recordId
              ? { ...old, appliedRange: actual, rangeSummary: result.summary, summaryFor: actual }
              : old,
          );
        }
      }
    } catch (e) {
      if (current === summaryGeneration.current) setScopeError(pageRef.current, errorText(e));
    } finally {
      if (summaryQuery.current?.id === queryId) summaryQuery.current = null;
      if (current === summaryGeneration.current) setSummaryPending(false);
    }
  };

  const stableSelection = !!liveRange && liveRange.to_ms <= currentElapsedMs - 3000;
  const [fetchedStable, setFetchedStable] = useState(false);
  const settledSummary =
    fetchedStable &&
    stableSelection &&
    liveSummaryRecord === recordId &&
    liveSummaryFor?.from_ms === liveRange?.from_ms &&
    liveSummaryFor?.to_ms === liveRange?.to_ms;

  useEffect(() => {
    if (!showingLive || !recordId || settledSummary) return;
    let alive = true;
    let inFlight = false;
    let queryId: string | undefined;
    const refresh = async () => {
      if (inFlight || summaryQuery.current?.manual) return;
      inFlight = true;
      const current = ++summaryGeneration.current;
      queryId = crypto.randomUUID();
      summaryQuery.current = { id: queryId, manual: false };
      try {
        const result = await core.command<{ summary: Summary }>('query_range_summary', {
          record_id: recordId,
          ...(liveRange ? { interval: liveRange } : {}),
          query_id: queryId,
        });
        if (alive && current === summaryGeneration.current) {
          setLiveRangeSummary(result.summary);
          setLiveSummaryFor(liveRange);
          setLiveSummaryRecord(recordId);
          setFetchedStable(stableSelection);
        }
      } catch (e) {
        if (alive && current === summaryGeneration.current) setScopeError('prepare', errorText(e));
      } finally {
        inFlight = false;
        if (summaryQuery.current?.id === queryId) summaryQuery.current = null;
      }
    };
    const first = setTimeout(() => void refresh(), 250);
    const timer = setInterval(() => void refresh(), 2000);
    return () => {
      alive = false;
      clearTimeout(first);
      clearInterval(timer);
      if (queryId) {
        void core.command('cancel_query', { query_id: queryId }).catch(() => {});
        if (summaryQuery.current?.id === queryId) summaryQuery.current = null;
      }
    };
  }, [
    core,
    recordId,
    showingLive,
    settledSummary,
    stableSelection,
    liveRange?.from_ms,
    liveRange?.to_ms,
    setScopeError,
  ]);

  useEffect(() => {
    if (
      !operationPreparing &&
      !pendingStart &&
      s?.lifecycle === 'ended' &&
      s.persistence === 'committed' &&
      s.session &&
      !newTest &&
      endedLoaded.current !== s.session.id
    ) {
      endedLoaded.current = s.session.id;
      void act('saved-result', () => openRecordInto('ended', s.session!.id), 'prepare');
    }
  }, [s?.lifecycle, s?.persistence, s?.session?.id, newTest, operationPreparing, pendingStart, act, openRecordInto]);

  const analysisSummary = showingLive
    ? liveRangeSummary
    : page === 'compare'
      ? compareBSummary
      : activeView?.rangeSummary ?? activeView?.detail.summary ?? null;
  const activeSummaryFor = showingLive
    ? liveSummaryFor
    : page === 'compare'
      ? compareBSummaryFor
      : activeView?.summaryFor;
  const inspectorStale = showingLive
    ? !!liveRangeSummary &&
      (liveSummaryRecord !== recordId || rangeText(liveSummaryFor) !== rangeText(liveRange))
    : !!activeView?.rangeSummary &&
      rangeText(activeView.summaryFor) !== rangeText(activeView.appliedRange);

  const refreshActiveDetail = async () => {
    if (page === 'history' && historyView) {
      await historyState.refreshHistory();
      await openRecordInto('history', historyView.detail.record.id, historyView.recordPage, historyView.appliedRange);
    } else if (page === 'prepare' && endedView) {
      await historyState.refreshHistory();
      await openRecordInto('ended', endedView.detail.record.id, endedView.recordPage, endedView.appliedRange);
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

  const hasSidebar = page === 'prepare' || page === 'history';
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
    page !== 'diagnostics' &&
    (inspectorPrefs[page] !== undefined ? inspectorPrefs[page]! : hasInspectorData);
  const setPageInspectorOpen = (next: boolean) => {
    if (page === 'diagnostics') return;
    setInspectorPrefs(old => ({ ...old, [page]: next }));
    savePreference(`inspector-open:${page}`, next);
  };

  const showPrepareGuide = page === 'prepare' && !showingLive && !showingResult && !preparing;
  const showHistoryEmptyMain =
    page === 'history' &&
    !historyView &&
    !historyState.records.length &&
    !historyState.hasActiveFilters &&
    (!historyState.historyLoading || historyState.historyLoadedOnce);
  const showCompareEmptyMain = page === 'compare' && !compareHasBoth;

  const shellClasses = [
    'app-shell',
    'workstation',
    `shell-${page}`,
    inspectorOpen ? 'inspector-open' : '',
    hasSidebar && collapsed ? 'sidebar-collapsed' : '',
    !hasSidebar ? 'no-sidebar' : '',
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
    : operationPreparing || pendingStart
      ? '采集准备中'
      : statusSession && s?.persistence === 'committed'
        ? '本地保存已确认'
        : statusSession && s?.persistence === 'failed'
          ? '本地保存失败，原始记录已保留'
          : running
            ? '本地采集进行中'
            : '采集服务已连接';

  const exportTargetDetail = compareState.comparisonExport ? compareBDetail : activeDetail;

  return (
    <div className={shellClasses} style={{ '--sidebar-width': `${sidebarWidth}px` } as CSSProperties}>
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
              {running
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
                {running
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
        running={running}
        lifecycleText={lifecycleText}
        currentElapsedMs={currentElapsedMs}
      />

      {hasSidebar && (
        <aside
          className="target-sidebar"
          aria-label={page === 'prepare' ? '设备与采集设置' : '本地记录'}
        >
          <div className="sidebar-heading">
            <b>{page === 'prepare' ? '设备与应用' : '本地记录'}</b>
            <div className="sidebar-heading-actions">
              {page === 'history' && !collapsed && (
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
              )}
              <button
                onClick={() => {
                  setCollapsed(v => !v);
                  savePreference('sidebar-collapsed', !collapsed);
                }}
              >
                {collapsed ? '展开' : '收起侧栏'}
              </button>
            </div>
          </div>
          <div className="sidebar-content">
            {page === 'prepare' ? (
              <PrepareSidebar
                core={core}
                snapshot={s}
                connected={state.connected}
                locked={locked}
                preparing={preparing}
                statusSession={statusSession}
                prepareBusy={prepareBusy}
                devices={deviceTarget.devices}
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
                onClearDetail={() => setEndedView(null)}
                onPrepareError={msg => setScopeError('prepare', msg)}
                onSelectWindow={layer =>
                  void act(
                    'window',
                    async () => {
                      await core.command('select_window', { layer_name: layer });
                    },
                    'prepare',
                  )
                }
                onProbe={() =>
                  void act(
                    'probe',
                    async () => {
                      if (!s?.target) {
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
              />
            ) : (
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
                hasActiveFilters={historyState.hasActiveFilters}
                onClearFilters={historyState.clearFilters}
                onLoadMore={() => void historyState.loadMoreHistory()}
                registerJob={registerJob}
                refreshHistory={historyState.refreshHistory}
                onSelectRecord={id => void act('record', () => openRecordInto('history', id), 'history')}
                onReturnToLive={() => setPage('prepare')}
                onCompareTwo={(a, b) => {
                  void compareState.selectSlot('a', a);
                  void compareState.selectSlot('b', b);
                  setPage('compare');
                }}
              />
            )}
          </div>
        </aside>
      )}

      {hasSidebar && !collapsed && (
        <div
          className="sidebar-resizer"
          role="separator"
          aria-label="目标侧栏宽度"
          aria-orientation="vertical"
          aria-valuenow={sidebarWidth}
          aria-valuemin={200}
          aria-valuemax={440}
          tabIndex={0}
          onPointerDown={e => e.currentTarget.setPointerCapture(e.pointerId)}
          onPointerMove={e => {
            if (e.currentTarget.hasPointerCapture(e.pointerId))
              setSidebarWidth(Math.max(200, Math.min(440, e.clientX)));
          }}
          onPointerUp={() => savePreference('sidebar-width', sidebarWidth)}
          onKeyDown={e => {
            if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') {
              const width = Math.max(
                200,
                Math.min(440, sidebarWidth + (e.key === 'ArrowRight' ? 10 : -10)),
              );
              setSidebarWidth(width);
              savePreference('sidebar-width', width);
              e.preventDefault();
            }
          }}
        />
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
                    ? operationPreparing || pendingStart
                      ? '采集准备中'
                      : showingLive
                        ? statusSession?.name
                        : '开始一次测试'
                    : page === 'compare'
                      ? 'A / B 对比分析'
                      : '本地测试记录'}
                </h2>
                <span title={page === 'prepare' ? s?.target?.package ?? undefined : undefined}>
                  {page === 'prepare'
                    ? showingLive
                      ? `${s?.target?.model ?? ''} · ${s?.target?.package ?? ''} · ${lifecycleText}`
                      : readySummaryText
                    : page === 'compare'
                      ? compareHasBoth
                        ? `A：${compareState.slots.a?.info?.name ?? compareState.slots.a?.recordId} → B：${compareState.slots.b?.info?.name ?? compareState.slots.b?.recordId} · 差值 B − A`
                        : '分别选择基线记录 A 与待评估记录 B 进行指标对比'
                      : '选择左侧记录查看回放与报告'}
                </span>
              </div>
            )}

            {page === 'prepare' && (showingLive || !activeView) && (
              <time>
                {formatDuration(
                  operationPreparing || pendingStart || showingLive ? currentElapsedMs : recordDuration,
                )}
              </time>
            )}

            {page === 'prepare' && (showingLive || !activeView) && (
              <div className="capture-action-group">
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
                    title={startReason || undefined}
                    onClick={() => void start()}
                    disabled={!!startReason}
                  >
                    {startButtonLabel}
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
                  setPage('prepare');
                  setEndedView(null);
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
                      openRecordInto(
                        page === 'history' ? 'history' : 'ended',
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
          {pageError && pageError !== hostError && (
            <NoticeBanner tone="danger">
              <span>{pageError}</span>
              <div className="notice-actions">
                {page === 'prepare' && !running && (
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
                core={core}
                connected={state.connected}
                slots={compareState.slots}
                autoOpenSlot={compareState.autoOpenSlot}
                onAutoOpened={() => compareState.setAutoOpenSlot(null)}
                onPickSlot={(side, rec) => void compareState.selectSlot(side, rec)}
                onClearSlot={compareState.clearSlot}
                onSwap={compareState.swapSlots}
                onOpenInHistory={id => {
                  setPage('history');
                  void act('record', () => openRecordInto('history', id), 'history');
                }}
                onRangeMode={compareState.setSlotRangeMode}
                onSelectLabel={compareState.setSlotLabel}
                onCustomBounds={compareState.setSlotCustomBounds}
                compareStatistic={compareState.compareStatistic}
                setCompareStatistic={compareState.setCompareStatistic}
                regression={regression}
                setRegression={setRegression}
                comparison={compareState.comparison}
                setComparison={compareState.setComparison}
                compareBusy={compareBusy}
                onRunCompare={() =>
                  void act(
                    'compare',
                    async () => {
                      const result = await core.command<{ metrics: Comparison[] }>(
                        'compare_records',
                        compareState.buildComparisonPayload(regression),
                      );
                      compareState.setComparison(result.metrics);
                      setCompareViewTab('table');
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
                  <p>自动保存到程序目录下的 reports，每次导出创建独立文件夹。</p>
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
                    携带截图（按各自报告范围）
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
                    <button onClick={() => void beginExport()} disabled={!!globalBusy}>
                      导出 HTML 与 Excel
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
            {showingLive && statusSession && s && <CaptureProgress snapshot={s} labels={names} />}

            {preparing ? (
              <StartupLoading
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
              <PrepareEmptyGuide
                connected={state.connected}
                deviceOnline={deviceTarget.deviceOnline}
                selectedDevice={deviceTarget.selectedDevice}
                hasUnauthorizedDevice={deviceTarget.hasUnauthorizedDevice}
                hasOfflineDevice={deviceTarget.hasOfflineDevice}
                serial={deviceTarget.serial}
                packageName={deviceTarget.packageName}
                target={s?.target ?? null}
                recheckingTarget={deviceTarget.recheckingTarget}
                selectedCount={selected.length}
                startReason={startReason}
                onStart={() => void start()}
                onFocusStep={step => {
                  if (collapsed) {
                    setCollapsed(false);
                    savePreference('sidebar-collapsed', false);
                  }
                  requestAnimationFrame(() => {
                    const id =
                      step === 'device'
                        ? 'prepare-device-section'
                        : step === 'app'
                          ? 'prepare-app-section'
                          : 'prepare-metrics-section';
                    const section = document.getElementById(id);
                    section?.scrollIntoView({ behavior: 'smooth', block: 'nearest' });
                    section?.querySelector<HTMLElement>('select,input,button')?.focus();
                  });
                }}
              />
            ) : showHistoryEmptyMain ? (
              <section className="prepare-empty-guide" aria-label="历史记录空态">
                <div className="guide-card history-empty-card">
                  <h3>还没有已保存的测试记录</h3>
                  <p className="subtle">完成一次性能测试或导入 .aprof 数据包后，即可在此回放曲线并导出报告。</p>
                  <div className="actions">
                    <button type="button" className="primary" onClick={() => setPage('prepare')}>
                      开始新测试
                    </button>
                    <button
                      type="button"
                      disabled={running || !state.connected}
                      onClick={() => {
                        if (collapsed) {
                          setCollapsed(false);
                          savePreference('sidebar-collapsed', false);
                        }
                        setImportOpen(true);
                      }}
                    >
                      导入记录
                    </button>
                  </div>
                </div>
              </section>
            ) : showCompareEmptyMain ? (
              <section className="prepare-empty-guide compare-empty-guide" aria-label="对比分析引导">
                <div className="guide-card">
                  <h3>选择两条记录开始对比</h3>
                  <p className="subtle">
                    在上方分别选择「基线记录 A」和「待评估记录 B」，即可比较指标均值、分位数、卡顿率并叠加曲线。
                  </p>
                </div>
              </section>
            ) : page === 'compare' && compareViewTab === 'table' ? null : (
              <MetricWorkspace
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
                      summary={!liveRange && liveSummaryRecord === recordId ? liveRangeSummary : undefined}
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
                onSelection={range => void selectRange(range)}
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
          onCancel={() => {
            ++summaryGeneration.current;
            setSummaryPending(false);
            if (summaryQuery.current) {
              void core.command('cancel_query', { query_id: summaryQuery.current.id }).catch(() => {});
              summaryQuery.current = null;
            }
          }}
          stale={inspectorStale}
          resultRange={activeSummaryFor}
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
              setPage('history');
              void act(
                'imported',
                async () => {
                  await historyState.refreshHistory();
                  await openRecordInto('history', id);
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
