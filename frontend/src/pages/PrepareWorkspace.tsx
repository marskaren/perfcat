import { useEffect, useState } from 'react';
import { FloatingPanel } from '../FloatingPanel';
import type { Dispatch, MutableRefObject, SetStateAction } from 'react';
import { errorText } from '../bridge';
import type { CoreBridge } from '../bridge';
import type { AppInfo, Capability, Device, ProcessCandidate, Session, Snapshot } from '../protocol';
import { BatteryApiControl } from '../BatteryApiControl';
import { WirelessConnection } from '../WirelessConnection';
import { WindowSelection } from '../WindowSelection';
import { ThresholdSettings } from '../ThresholdSettings';
import type { ThresholdRule } from '../ThresholdSettings';
import { AttachmentSettings } from '../AttachmentSettings';
import type { AttachmentOptions } from '../AttachmentSettings';
import { NoticeBanner } from '../components/NoticeBanner';
import { StatusBadge } from '../ui/controls';
import { metricUnits, savePreference } from '../workspace-model';
import { capabilityTiming, framePreset, names, resourcePreset } from '../constants';

export interface PrepareSidebarProps {
  targetWidth: number;
  onTargetWidth: (value: number) => void;
  core: CoreBridge;
  snapshot: Snapshot | null;
  connected: boolean;
  locked: boolean;
  preparing: boolean;
  statusSession?: Session;
  prepareBusy: string | null;
  devices: Device[];
  lastDevicesCheck?: {error: string | null} | null;
  openDiagnostics: () => void;
  setDevices: Dispatch<SetStateAction<Device[]>>;
  serial: string;
  setSerial: Dispatch<SetStateAction<string>>;
  selectedDevice?: Device;
  deviceOnline: boolean;
  hasUnauthorizedDevice: boolean;
  hasOfflineDevice: boolean;
  apps: AppInfo[];
  setApps: Dispatch<SetStateAction<AppInfo[]>>;
  packageName: string;
  setPackageName: Dispatch<SetStateAction<string>>;
  foregroundApps: string[];
  appSearch: string;
  setAppSearch: Dispatch<SetStateAction<string>>;
  recentTargets: { serial: string; package: string }[];
  includeSystem: boolean;
  setIncludeSystem: Dispatch<SetStateAction<boolean>>;
  setProcessChoice: Dispatch<SetStateAction<{ serial: string; pkg: string; pid: string } | undefined>>;
  processCandidates: ProcessCandidate[];
  setProcessCandidates: Dispatch<SetStateAction<ProcessCandidate[]>>;
  recheckingTarget: boolean;
  selectionGeneration: MutableRefObject<number>;
  setRetryPreparation: Dispatch<SetStateAction<number>>;
  onClearDetail: () => void;
  onPrepareError: (message: string) => void;
  onSelectWindow: (layer: string) => void;
  onProbe: () => void;
  selected: string[];
  setSelected: Dispatch<SetStateAction<string[]>>;
  selectedLive: string[];
  capMap: Map<string, Capability>;
  unavailable: string[];
  strictStart: boolean;
  setStrictStart: Dispatch<SetStateAction<boolean>>;
  samplePeriod: number;
  setSamplePeriod: Dispatch<SetStateAction<number>>;
  testName: string;
  setTestName: Dispatch<SetStateAction<string>>;
  targetFps: string;
  setTargetFps: Dispatch<SetStateAction<string>>;
  expectation: string;
  setExpectation: Dispatch<SetStateAction<string>>;
  thresholdRules: ThresholdRule[];
  setThresholdRules: Dispatch<SetStateAction<ThresholdRule[]>>;
  freeSpace?: string;
  attachmentOptions: AttachmentOptions;
  setAttachmentOptions: Dispatch<SetStateAction<AttachmentOptions>>;
  templateName: string;
  setTemplateName: Dispatch<SetStateAction<string>>;
  templates: Record<string, string[]>;
  setTemplates: Dispatch<SetStateAction<Record<string, string[]>>>;
  fpsLow: number;
  setFpsLow: Dispatch<SetStateAction<number>>;
  shortcutsEnabled: boolean;
  setShortcutsEnabled: (enabled: boolean) => void;
}

function capabilityBadge(
  c: Capability | undefined,
  inactive: boolean,
  checked: boolean,
  verifying: boolean,
): { tone: string; icon: string; label: string; title?: string } {
  if (inactive) return { tone: 'neutral', icon: '—', label: '未启用' };
  if (c?.state === 'checking') return { tone: 'checking', icon: '●', label: '检查中' };
  if (c?.available) return { tone: 'supported', icon: '✓', label: '可用' };
  if (c?.reason_code === 'battery_helper_missing')
    return { tone: 'helper', icon: '▲', label: '需辅助 APK', title: c.reason };
  if (c?.state === 'unsupported') return { tone: 'unsupported', icon: '✕', label: '不支持', title: c.reason };
  if (c?.state === 'transient_error')
    return { tone: 'error', icon: '!', label: '检查失败', title: c.reason };
  if (verifying) return { tone: 'unknown', icon: '…', label: '核实中' };
  if (checked)
    return {
      tone: 'deferred',
      icon: '○',
      label: '开始时检查',
      title: '点击开始测试会按需检查所选指标',
    };
  return { tone: 'unknown', icon: '○', label: '未检查' };
}

export function PrepareSidebar(p: PrepareSidebarProps) {
  const s = p.snapshot;
  const enumerationFailed = p.connected && !!p.lastDevicesCheck?.error;
  const [adbFailure, setAdbFailure] = useState('');
  // One host check per failure episode, never per polling tick.
  useEffect(() => {
    setAdbFailure('');
    if (!enumerationFailed || typeof p.core.adbStatus !== 'function') return;
    let active = true;
    void p.core.adbStatus().then(info => {
      if (active && !info.ok) setAdbFailure(info.path ? 'ADB 不可用' : '未找到 ADB');
    }).catch(() => { /* Keep the enumeration error if the host is unreachable. */ });
    return () => { active = false; };
  }, [enumerationFailed, p.core]);

  const [recentOpen, setRecentOpen] = useState(false);
  const [wifiOpen, setWifiOpen] = useState(false);
  const [advancedOpen, setAdvancedOpen] = useState(false);

  const openBatteryHelper = () => {
    setAdvancedOpen(true);
    requestAnimationFrame(() => {
      const el = document.getElementById('battery-api-control');
      el?.scrollIntoView({ behavior: 'smooth', block: 'center' });
      const btn = el?.querySelector<HTMLElement>('button');
      btn?.focus();
    });
  };

  const hasCheckedCapabilities = (s?.capabilities ?? []).some(
    c => c.available || (c.state && c.state !== 'unknown'),
  );
  const verifyingTarget =
    p.recheckingTarget || (p.deviceOnline && !!p.packageName && !s?.target);

  const transportLabel =
    p.serial.includes(':') || p.serial.includes('._tcp') ? 'Wi-Fi' : 'USB';

  const filteredApps = p.apps.filter(
    a =>
      a.package === p.packageName ||
      `${a.name} ${a.package}`.toLowerCase().includes(p.appSearch.toLowerCase()),
  );
  const searchHasNoMatch =
    p.appSearch.trim().length > 0 &&
    p.apps.filter(a => `${a.name} ${a.package}`.toLowerCase().includes(p.appSearch.toLowerCase()))
      .length === 0;

  const recentForDevice = p.recentTargets.filter(t => t.serial === p.serial);
  const notRunningRecent =
    p.deviceOnline && p.apps.length > 0
      ? recentForDevice.filter(t => !p.apps.some(a => a.package === t.package))
      : [];

  const eligibleWindows =
    s?.frame_target?.candidates?.filter(c => c.eligible).length ?? 0;
  const windowNeedsManual =
    !!s?.frame_target &&
    s.frame_target.mode === 'automatic' &&
    !s.frame_target.active_layer &&
    eligibleWindows > 1;
  const batteryHelperNeeded = p.selected.some(
    id => p.capMap.get(id)?.reason_code === 'battery_helper_missing',
  );
  const advancedWarning = windowNeedsManual
    ? '需选窗口'
    : batteryHelperNeeded
      ? '需辅助 APK'
      : '';

  return (
    <fieldset disabled={p.locked} className="target-fields">
      {p.locked ? (
        <section className="panel frozen-target">
          <h3>本次采集目标</h3>
          <b>{s?.target?.model ?? '设备信息待确认'}</b>
          <p className="ellipsis-text" title={s?.target?.package ?? undefined}>
            {s?.target?.package ?? p.packageName}
          </p>
          <p>
            Android {s?.target?.android_version ?? '未知'} · v{s?.target?.version_name ?? '未知'}
          </p>
          <span className="badge available">{p.preparing ? '正在准备所选指标' : '正在采集所选指标'}</span>
        </section>
      ) : (
        <div className="target-column">
          <section className="panel device-panel" id="prepare-device-section">
            <div className="panel-heading compact-heading">
              <h3><span className="step">01</span>设备</h3>
              <button
                type="button"
                className="text-button wifi-toggle-btn"
                aria-expanded={wifiOpen}
                onClick={() => setWifiOpen(v => !v)}
              >
                + Wi-Fi 连接
              </button>
            </div>
            {enumerationFailed && (
              <div className="device-empty" role="alert">
                <b>{adbFailure || '设备列表读取失败'}</b>{' '}
                <button type="button" className="text-button" onClick={p.openDiagnostics}>查看连接诊断</button>
              </div>
            )}
            {!p.devices.length && !p.serial ? (
              !enumerationFailed && <div className="device-empty" role="status">
                {!p.connected ? '等待采集服务连接…' : !p.lastDevicesCheck
                  ? '正在检测 USB 设备' : '连接手机并开启 USB 调试'}
              </div>
            ) : (
              <label className="compact-field">
                <span className="sr-only">设备（USB / Wi-Fi）</span>
                <select
                  aria-label="设备（USB / Wi-Fi）"
                  value={p.serial}
                  onChange={e => {
                    ++p.selectionGeneration.current;
                    p.setProcessChoice(undefined);
                    p.setProcessCandidates([]);
                    p.setSerial(e.target.value);
                    p.setPackageName('');
                    p.setApps([]);
                    p.onClearDetail();
                  }}
                  disabled={!p.connected || !!p.prepareBusy}
                >
                  <option value="">选择一台设备</option>
                  {p.serial && !p.selectedDevice && <option value={p.serial}>{p.serial} · 离线</option>}
                  {p.devices.map(d =>
                    d.transports && d.transports.length > 1 ? (
                      <optgroup key={d.serial} label={d.model || 'Android 设备'}>
                        {d.transports.map(t => (
                          <option key={t.serial} value={t.serial}>
                            {t.model || 'Android 设备'} ·{' '}
                            {t.serial.includes(':') || t.serial.includes('._tcp') ? 'Wi-Fi' : 'USB'} ·{' '}
                            {t.serial.slice(-8)}
                            {t.state === 'device'
                              ? ''
                              : ` · ${t.state === 'unauthorized' ? '请在手机授权' : '离线'}`}
                          </option>
                        ))}
                      </optgroup>
                    ) : (
                      <option key={d.serial} value={d.serial}>
                        {d.model || 'Android 设备'} ·{' '}
                        {d.serial.includes(':') || d.serial.includes('._tcp') ? 'Wi-Fi' : 'USB'} ·{' '}
                        {d.serial.slice(-8)}
                        {d.state === 'device'
                          ? ''
                          : ` · ${d.state === 'unauthorized' ? '请在手机授权' : '离线'}`}
                      </option>
                    ),
                  )}
                </select>
              </label>
            )}
            {p.deviceOnline && p.selectedDevice && (
              <div className="device-meta">
                <span className="meta-pill">{transportLabel}</span>
                {s?.target?.android_version && (
                  <span className="meta-pill">Android {s.target.android_version}</span>
                )}
              </div>
            )}
            {(p.selectedDevice?.state === 'unauthorized' || (!p.serial && p.hasUnauthorizedDevice)) && (
              <NoticeBanner tone="warning">请在手机上允许 USB 调试，随后自动复查。</NoticeBanner>
            )}
            {((p.serial && !p.deviceOnline && p.selectedDevice?.state !== 'unauthorized') ||
              (!p.serial && !p.hasUnauthorizedDevice && p.hasOfflineDevice)) && (
              <NoticeBanner tone="warning">设备当前处于离线状态，请检查数据线或重新连接，连接后自动恢复。</NoticeBanner>
            )}
            <WirelessConnection
              core={p.core}
              serial={p.serial}
              disabled={!p.connected || !!p.prepareBusy}
              open={wifiOpen}
              onOpenChange={setWifiOpen}
              hideSummary
              onConnected={value => {
                p.setSerial(value);
                p.setPackageName('');
                p.setApps([]);
                p.onClearDetail();
                setWifiOpen(false);
                void p.core
                  .command<{ devices: Device[] }>('list_devices')
                  .then(r => p.setDevices(r.devices))
                  .catch(e => p.onPrepareError(errorText(e)));
              }}
            />
          </section>

          <section className="panel app-panel" id="prepare-app-section">
            <div className="panel-heading compact-heading">
              <h3><span className="step">02</span>被测应用</h3>
            {recentForDevice.length > 0 && (
              <FloatingPanel label="最近使用的目标" trigger="最近使用" className="recent-targets"
                open={recentOpen} onOpenChange={setRecentOpen}>
                {recentForDevice.map(t => (
                  <button
                    key={t.package}
                    title={t.package}
                    disabled={!p.deviceOnline || !!p.prepareBusy || !p.apps.some(a => a.package === t.package)}
                    onClick={() => { p.setPackageName(t.package); setRecentOpen(false); }}
                  >
                    {t.package}
                  </button>
                ))}
              </FloatingPanel>
            )}
              <label className="inline-choice compact-check">
                <input
                  type="checkbox"
                  checked={p.includeSystem}
                  disabled={!p.deviceOnline || !!p.prepareBusy}
                  onChange={e => p.setIncludeSystem(e.target.checked)}
                />
                包含系统应用
              </label>
            </div>
            <div className="app-search-box">
              <input
                aria-label="查找应用"
                value={p.appSearch}
                onChange={e => p.setAppSearch(e.target.value)}
                placeholder="查找应用名称或包名"
                disabled={!p.deviceOnline || !p.apps.length}
              />
              {p.appSearch && (
                <button
                  type="button"
                  className="search-clear-btn"
                  aria-label="清空应用搜索"
                  onClick={() => p.setAppSearch('')}
                >
                  ×
                </button>
              )}
            </div>
            {searchHasNoMatch && (
              <p className="subtle search-empty-row">
                未找到匹配应用
                <button type="button" className="text-button" onClick={() => p.setAppSearch('')}>
                  清空搜索
                </button>
              </p>
            )}
            <label className="compact-field">
              <span className="sr-only">被测应用</span>
              <select
                aria-label="被测应用"
                value={p.packageName}
                onChange={e => {
                  ++p.selectionGeneration.current;
                  p.setProcessChoice(undefined);
                  p.setPackageName(e.target.value);
                }}
                disabled={!p.deviceOnline || !p.apps.length || !!p.prepareBusy}
              >
                <option value="">选择正在运行的应用</option>
                {!p.deviceOnline && p.packageName && !p.apps.some(a => a.package === p.packageName) && (
                  <option value={p.packageName}>{p.packageName} · 上次使用（离线）</option>
                )}
                {filteredApps.map(a => (
                  <option key={a.package} value={a.package}>
                    {a.name && a.name !== a.package ? `${a.name} · ` : ''}
                    {a.package}
                    {p.deviceOnline
                      ? p.foregroundApps.includes(a.package)
                        ? ' · 前台'
                        : ''
                      : a.package === p.packageName
                        ? ' · 上次使用（离线）'
                        : ''}
                  </option>
                ))}
              </select>
            </label>
            {s?.target && (
              <p className="subtle app-meta ellipsis-text" title={s.target.package}>
                v{s.target.version_name || '未知'} · {s.target.abi || 'ABI 待确认'}
              </p>
            )}
            {notRunningRecent.length > 0 && (
              <p className="subtle app-not-running ellipsis-text" title={notRunningRecent[0].package}>
                「{notRunningRecent[0].package}」未在运行，请在手机上打开后自动刷新
              </p>
            )}
            {p.processCandidates.length > 0 && (
              <label>
                选择应用实例
                <select
                  value=""
                  disabled={!p.deviceOnline}
                  onChange={e => p.setProcessChoice({ serial: p.serial, pkg: p.packageName, pid: e.target.value })}
                >
                  <option value="">选择进程</option>
                  {p.processCandidates.map(c => (
                    <option key={c.pid} value={c.pid}>
                      PID {c.pid} · UID {c.uid} · 用户 {c.user_id}
                    </option>
                  ))}
                </select>
              </label>
            )}
            {p.recheckingTarget && <p role="status">正在核实目标进程…</p>}
          </section>
      <section className="panel">
        <h3><span className="step">03</span>测试信息</h3>
        <div className="details-form">
          <label>
            测试名称
            <input
              value={p.testName}
              onChange={e => p.setTestName(e.target.value)}
              placeholder="留空时自动生成"
              maxLength={200}
            />
          </label>
          <label>
            目标帧率
            <input
              type="number"
              min="1"
              max="480"
              step="1"
              value={p.targetFps}
              onChange={e => p.setTargetFps(e.target.value)}
              placeholder="未知"
            />
          </label>
          <label>
            画面更新预期
            <select value={p.expectation} onChange={e => p.setExpectation(e.target.value)}>
              <option value="unknown">未知</option>
              <option value="continuous">持续更新</option>
              <option value="on_demand">按需更新 / 静止画面</option>
            </select>
          </label>
          <label>
            资源采样周期
            <select value={p.samplePeriod} onChange={e => p.setSamplePeriod(Number(e.target.value))}>
              {[500, 1000, 2000].map(ms => (
                <option key={ms} value={ms}>
                  {ms} ms
                </option>
              ))}
            </select>
          </label>
        </div>
      </section>
          <label className="column-sizing">目标区宽度
            <input type="range" min={290} max={480} value={p.targetWidth} onChange={e => p.onTargetWidth(Number(e.target.value))} />
          </label>
        </div>
      )}

      <section className="panel capture-panel" id="prepare-metrics-section">
        <div className="panel-heading compact-heading">
          <h3><span className="step">04</span>本次采集指标</h3>
          <span className="subtle">已选择 {(p.locked ? p.selectedLive : p.selected).length} 项</span>
        </div>
        <div className="presets">
          <button
            onClick={() => p.setSelected(framePreset)}
            aria-pressed={p.selected.join() === framePreset.join()}
          >
            帧与资源测试
          </button>
          <button
            onClick={() => p.setSelected(resourcePreset)}
            aria-pressed={p.selected.join() === resourcePreset.join()}
          >
            仅资源测试
          </button>
          {!p.locked && !!s?.capabilities.length && p.unavailable.length > 0 && (
            <button type="button" className="text-button" onClick={() => p.setSelected(old => old.filter(id => !p.unavailable.includes(id)))}>
              移除不支持项
            </button>
          )}
          {!p.locked &&
            p.serial &&
            (p.prepareBusy === 'apps' || p.prepareBusy === 'probe' ? (
              <button type="button" disabled className="probe-btn">
                <span className="inline-spinner" aria-hidden="true" />
                检查中…
              </button>
            ) : (
              <button
                type="button"
                className="probe-btn"
                title={!hasCheckedCapabilities ? '无需等待全量检查即可开始' : undefined}
                onClick={p.onProbe}
                disabled={!p.deviceOnline || !!p.prepareBusy}
              >
                {hasCheckedCapabilities ? '重新检查能力' : '预先检查全部能力'}
              </button>
            ))}
        </div>
        <div className="metric-columns" aria-hidden="true"><span>指标名称</span><span>单位</span><span>采集条件 / 原因</span><span>能力</span></div>
        <div className="capability-list">
          {Array.from(
            new Set([
              ...framePreset,
              'app_cpu_normalized',
              'app_pss',
              ...(s?.capabilities ?? []).map(c => c.id),
            ]),
          )
            .filter(id => !p.locked || p.selectedLive.includes(id))
            .map(id => {
              const c = p.capMap.get(id);
              const isChecked = (p.locked ? p.selectedLive : p.selected).includes(id);
              const inactive =
                p.locked && !!p.statusSession && s?.metrics[id]?.health === 'not_applicable';
              const detailText = inactive
                ? s?.metrics[id]?.reason
                : c
                  ? c.available
                    ? capabilityTiming(
                        id,
                        c.period_ms === 1000
                          ? p.locked
                            ? s?.session?.sample_period_ms ?? 1000
                            : p.samplePeriod
                          : c.period_ms,
                        c.unit,
                      )
                    : c.state !== 'unknown'
                      ? c.reason
                      : ''
                  : '';
              const badge = capabilityBadge(c, inactive, isChecked, verifyingTarget);
              return (
                <label key={id} className={`capability ${c?.available ? '' : 'unavailable'}`}>
                  <input
                    type="checkbox"
                    checked={isChecked}
                    onChange={e =>
                      p.setSelected(old =>
                        e.target.checked ? [...old, id] : old.filter(x => x !== id),
                      )
                    }
                  />
                  <div>
                    <b>{c?.name || names[id] || id}</b>
                  </div>
                  <span className="metric-unit">{c?.unit || metricUnits[id] || '—'}</span>
                  <div className="metric-reason">
                    <small title={c?.available ? detailText : undefined}>
                      {c?.available && id === 'fps' ? '逐帧呈现时间戳' : detailText || '—'}
                    </small>
                    {!p.locked && p.serial && c?.reason_code === 'battery_helper_missing' && (
                      <button
                        type="button"
                        className="text-button inline-helper-link"
                        onClick={e => {
                          e.preventDefault();
                          e.stopPropagation();
                          openBatteryHelper();
                        }}
                      >
                        安装辅助 APK
                      </button>
                    )}
                  </div>
                  <StatusBadge tone={badge.tone} icon={badge.icon} title={badge.title}>
                    {badge.label}
                  </StatusBadge>
                </label>
              );
            })}
        </div>
      </section>


      <div className="setup-actions">
          <label className="inline-choice">
            <input
              type="checkbox"
              title="全部所选指标可用并就绪后开始" checked={p.strictStart}
              onChange={e => p.setStrictStart(e.target.checked)}
            />
            严格模式
          </label>
        <FloatingPanel label="统计门限" trigger={'统计门限 · ' + p.fpsLow + ' FPS'} className="threshold-group">
            <label>
              FPS 低值门限
              <input
                type="number"
                min={1}
                max={480}
                value={p.fpsLow}
                onChange={e => {
                  const v = Number(e.target.value);
                  p.setFpsLow(v);
                  savePreference('fps-low', v);
                }}
              />
            </label>
            <p className="subtle">固定完整 1 秒桶，低于门限的有效时间占比。</p>
            <ThresholdSettings
              rules={p.thresholdRules}
              onChange={rules => {
                p.setThresholdRules(rules);
                savePreference('absolute-thresholds', rules);
              }}
            />
        </FloatingPanel>
        <FloatingPanel label="本地采集模板" trigger="本地采集模板" className="local-templates">
            <label>
              模板名称
              <input value={p.templateName} onChange={e => p.setTemplateName(e.target.value)} maxLength={80} />
            </label>
            <button
              disabled={!p.templateName.trim()}
              onClick={() => {
                const next = { ...p.templates, [p.templateName.trim()]: p.selected };
                p.setTemplates(next);
                savePreference('capture-templates', next);
              }}
            >
              保存当前选择
            </button>
            {Object.entries(p.templates).map(([name, ids]) => (
              <button key={name} onClick={() => p.setSelected(ids)}>
                {name}
              </button>
            ))}
        </FloatingPanel>
        <FloatingPanel label="截图与设备日志" trigger={'截图与日志 · ' + (p.attachmentOptions.screenshots === 'off' && p.attachmentOptions.logs === 'off' ? '关' : '开')} className="attachments-options">
          <AttachmentSettings
            freeSpace={p.freeSpace}
            value={
              p.locked && p.statusSession?.attachment_config
                ? (p.statusSession.attachment_config as AttachmentOptions)
                : p.attachmentOptions
            }
            onChange={p.setAttachmentOptions}
          />
        </FloatingPanel>
        <FloatingPanel label="窗口、辅助工具与快捷键" trigger={advancedWarning || '更多设置'}
          className="advanced-options" open={advancedOpen} onOpenChange={setAdvancedOpen}>
          <div className="advanced-options-body">
          {p.serial && p.deviceOnline && s?.target && (
            <WindowSelection
              target={s?.frame_target}
              disabled={!!p.prepareBusy || !p.deviceOnline}
              onSelect={p.onSelectWindow}
            />
          )}
          {p.serial && (
            <BatteryApiControl
              key={p.serial}
              core={p.core}
              serial={p.serial}
              disabled={!p.deviceOnline || !!p.prepareBusy}
            />
          )}
          <label className="inline-choice">
            <input
              type="checkbox"
              title="采集中按 M 标点，按 Shift+S 手动截图" checked={p.shortcutsEnabled}
              onChange={e => p.setShortcutsEnabled(e.target.checked)}
            />
            采集快捷键
            {p.shortcutsEnabled && <small className="subtle">M 标点 · Shift+S 截图</small>}
          </label>
          </div>
        </FloatingPanel>
      </div>
    </fieldset>
  );
}
