import { Icon } from '../ui/icons';
import { useRef, useCallback, useEffect, useState } from 'react';
import { errorText } from '../bridge';
import type { AdbStatus, CoreBridge, DiagnosticsBundleResult } from '../bridge';
import type { Device, HostStatus, Session, Snapshot } from '../protocol';
import { capabilityTiming, metrics } from '../constants';
import { SaveDirectory } from '../SaveDirectory';
import { ConfirmDialog } from '../components/ConfirmDialog';

export function DiagnosticsPage({
  core,
  running,
  connected,
  host,
  snapshot,
  statusSession,
  deviceOnline,
  selectedDevice,
  lastDevicesCheck,
  onRefreshDevices,
  headingRef,
}: {
  core: CoreBridge;
  running: boolean;
  connected: boolean;
  host: HostStatus;
  snapshot: Snapshot | null;
  statusSession?: Session;
  deviceOnline: boolean;
  selectedDevice?: Device;
  lastDevicesCheck?: { at: string; total: number; online: number; error: string | null } | null;
  onRefreshDevices?: () => Promise<void>;
  headingRef?: React.RefObject<HTMLHeadingElement | null>;
}) {
  const s = snapshot;
  const [showCleanupHelp, setShowCleanupHelp] = useState(false);
  const [refreshing, setRefreshing] = useState(false);
  const [lastRefreshedAt, setLastRefreshedAt] = useState<string>('');
  const [storageFree, setStorageFree] = useState<string>('');
  const [actionError, setActionError] = useState<string>('');
  const [actionMessage, setActionMessage] = useState<string>('');

  const [confirmRestartOpen, setConfirmRestartOpen] = useState(false);
  const [confirmExportOpen, setConfirmExportOpen] = useState(false);
  const [restarting, setRestarting] = useState(false);

  const [adbInfo, setAdbInfo] = useState<AdbStatus | null>(null);
  const [adbLoading, setAdbLoading] = useState(false);

  const [exportingBundle, setExportingBundle] = useState(false);
  const [bundleResult, setBundleResult] = useState<DiagnosticsBundleResult | null>(null);

  const checkAdb = useCallback(async () => {
    if (typeof core.adbStatus !== 'function') return;
    setAdbLoading(true);
    try {
      const info = await core.adbStatus();
      setAdbInfo(info);
    } catch (e) {
      setAdbInfo({ path: null, version: null, ok: false, error: errorText(e) });
    } finally {
      setAdbLoading(false);
    }
  }, [core]);

  useEffect(() => {
    if (connected) void checkAdb();
  }, [checkAdb, connected]);

  async function handleRefreshStatus() {
    setRefreshing(true);
    setActionError('');
    setActionMessage('');
    try {
      if (typeof core.refresh === 'function') await core.refresh();
      if (onRefreshDevices) await onRefreshDevices();
      if (connected) {
        try {
          const storage = await core.command<{ available_bytes?: string; capacity_bytes?: string }>('get_storage_status');
          if (storage?.available_bytes) {
            const avail = Number(storage.available_bytes);
            if (Number.isFinite(avail)) {
              const gib = (avail / (1024 ** 3)).toFixed(1);
              setStorageFree(`可用 ${gib} GiB`);
            }
          }
        } catch {
          /* ignore storage status error if disconnected */
        }
      }
      await checkAdb();
      const now = new Date().toLocaleTimeString('zh-CN', { hour12: false });
      setLastRefreshedAt(now);
      setActionMessage(`状态已刷新（${now}）`);
    } catch (e) {
      setActionError(errorText(e));
    } finally {
      setRefreshing(false);
    }
  }

  async function handleRestartCore() {
    setConfirmRestartOpen(false);
    setRestarting(true);
    setActionError('');
    setActionMessage('');
    try {
      await core.restartCore();
      setActionMessage('已请求重启采集服务，正在等待新实例自动重连…');
    } catch (e) {
      setActionError(errorText(e));
    } finally {
      setRestarting(false);
    }
  }

  async function handleExportBundle() {
    setConfirmExportOpen(false);
    setExportingBundle(true);
    setActionError('');
    setActionMessage('');
    try {
      const result = await core.exportDiagnosticsBundle();
      setBundleResult(result);
      setActionMessage(`诊断日志包已导出（包含 ${result.files.length} 个文件）。`);
    } catch (e) {
      setActionError(errorText(e));
    } finally {
      setExportingBundle(false);
    }
  }

  const showCapabilities = deviceOnline && !!s?.target && (s?.capabilities?.length ?? 0) > 0;

  const [current, setCurrent] = useState(0);
  const scroll = useRef<HTMLDivElement>(null);
  const selectedPosition = useRef<number | null>(null);
  useEffect(() => {
    const root = scroll.current;
    if (!root || typeof IntersectionObserver === 'undefined') return;
    const sections = [...root.querySelectorAll<HTMLElement>('[id^="settings-"]')];
    // Keep a clicked short section selected when scrolling stops at the bottom.
    const update = () => {
      if (root.scrollTop === selectedPosition.current) return;
      selectedPosition.current = null;
      if (root.scrollTop > 0 && root.scrollTop + root.clientHeight >= root.scrollHeight - 1) {
        setCurrent(sections.length - 1);
        return;
      }
      const top = root.getBoundingClientRect().top + 48;
      const index = sections.findIndex(section => section.getBoundingClientRect().bottom > top);
      setCurrent(index < 0 ? sections.length - 1 : index);
    };
    const observer = new IntersectionObserver(update, { root, threshold: [0, 0.5, 1] });
    sections.forEach(section => observer.observe(section));
    root.addEventListener('scroll', update, {passive:true});
    return () => {
      root.removeEventListener('scroll', update);
      observer.disconnect();
    };
  }, []);
  return (
    <div ref={scroll} className="diagnostics-scroll">
      <div className="settings-index">
        <h2 ref={headingRef} tabIndex={-1}>设置与诊断</h2>
        <nav aria-label="设置分类">
          {['数据保存','连接与服务','能力详情','技术诊断'].map((name,index) => (
            <button type="button" key={name} aria-current={current === index ? 'location' : undefined} onClick={() => {
              setCurrent(index);
              const section = document.getElementById('settings-' + index);
              if (section instanceof HTMLDetailsElement) section.open = true;
              section?.scrollIntoView({block:'start'});
              selectedPosition.current = scroll.current?.scrollTop ?? null;
              section?.focus({preventScroll:true});
            }}>{name}</button>
          ))}
        </nav>
      </div>
      <div className="settings-sections surface-card top-lit-frame">
        <div id="settings-0" tabIndex={-1}>
      <SaveDirectory core={core} disabled={running || !connected} current={s?.save_directory} />
        </div>
      <section id="settings-1" tabIndex={-1} className="panel">
        <div className="diag-card-head">
          <h3>连接与服务</h3>
          {lastRefreshedAt && <span className="subtle">最近刷新：{lastRefreshedAt}</span>}
        </div>
        <div className="actions diag-actions">
          <button type="button" aria-busy={refreshing} disabled={refreshing} onClick={() => void handleRefreshStatus()}>
            {refreshing ? '刷新中…' : '刷新状态'}
          </button>
          <button type="button" aria-busy={adbLoading} disabled={adbLoading} onClick={() => void checkAdb()}>
            {adbLoading ? '检测 ADB…' : 'ADB 状态'}
          </button>
        </div>
        {running && <p className="subtle">当前正在测试中，请先结束当前测试再重启采集服务。</p>}
        {actionError && <p role="alert">{actionError}</p>}
        {actionMessage && <p role="status">{actionMessage}</p>}
        {bundleResult && (
          <div className="diag-bundle-result">
            <span className="ellipsis-text" title={bundleResult.zip_path}>
              输出文件：{bundleResult.zip_path}
            </span>
            <button
              type="button"
              onClick={() =>
                void core.openDiagnosticsDirectory().catch(e => setActionError(errorText(e)))
              }
            >
              打开文件夹
            </button>
          </div>
        )}
        <dl className="facts">
          <dt>服务连接</dt>
          <dd>
            {connected ? '已连接' : '未连接'}
            {storageFree ? ` · ${storageFree}` : ''}
          </dd>
          <dt>设备状态</dt>
          <dd>
            {deviceOnline
              ? '在线'
              : selectedDevice?.state === 'unauthorized'
                ? '未授权'
                : selectedDevice?.state === 'offline' || s?.device_state === 'disconnected'
                  ? '离线'
                  : s?.device_state === 'connected'
                    ? '在线'
                    : '未连接'}
          </dd>
          <dt>当前设备</dt>
          <dd className="ellipsis-text" title={s?.target?.model || '未选择'}>
            {s?.target?.model || '未选择'}
          </dd>
          <dt>当前应用</dt>
          <dd className="ellipsis-text" title={s?.target?.package || '未选择'}>
            {s?.target?.package || '未选择'}
          </dd>
          <dt>本地保存</dt>
          <dd>
            {s?.persistence === 'committed'
              ? '已确认提交'
              : s?.persistence === 'failed'
                ? '保存失败，请保留恢复记录'
                : '目录可写（待首次测试）'}
          </dd>
          <dt>数据位置</dt>
          <dd
            className="ellipsis-text"
            title={statusSession?.data_path || '当前测试输出目录（开始测试后生成）'}
          >
            {statusSession?.data_path || '当前测试输出目录（开始测试后生成）'}
          </dd>
          <dt>
            设备任务清理{' '}
            <button
              type="button"
              className="inline-help-badge"
              aria-label="设备任务清理说明"
              aria-expanded={showCleanupHelp}
              aria-controls="cleanup-help"
              onClick={() => setShowCleanupHelp(value => !value)}
            >
              <Icon name="help" />
            </button>
          </dt>
          <dd>
            {s?.cleanup === 'confirmed'
              ? '已确认'
              : s?.cleanup === 'not_required'
                ? '无需清理'
                : '待确认'}
            {s?.cleanup === 'unconfirmed' && <span> · 请检查设备连接并刷新状态</span>}
            <span id="cleanup-help" className="subtle" hidden={!showCleanupHelp}>
              测试结束或取消后，检查手机 /data/local/tmp/perfcat 中的临时任务是否已清理。
            </span>
          </dd>
          <dt>ADB 状态（只读）</dt>
          <dd>
            {adbInfo ? (
              adbInfo.ok ? (
                <span className="ellipsis-text" title={`${adbInfo.path ?? ''} · ${adbInfo.version ?? ''}`}>
                  {adbInfo.version}
                  {adbInfo.path ? ` (${adbInfo.path})` : ''}
                </span>
              ) : (
                <span>{adbInfo.error || 'ADB 不可用'}</span>
              )
            ) : (
              <span>未检测</span>
            )}
            {lastDevicesCheck && (
              <div className="subtle">
                最近设备列表（{lastDevicesCheck.at}）：
                {lastDevicesCheck.error
                  ? `失败：${lastDevicesCheck.error}`
                  : `共 ${lastDevicesCheck.total} 台设备，${lastDevicesCheck.online} 台在线`}
              </div>
            )}
          </dd>
        </dl>
        <div className="maintenance">
          <h4>维护</h4>
          <button
            type="button"
            aria-busy={restarting} disabled={running || restarting}
            title={running ? '请先结束当前测试' : '重启本地采集服务（不续采旧测试）'}
            onClick={() => setConfirmRestartOpen(true)}
          >
            {restarting ? '重启中…' : '重启采集服务'}
          </button>
          <button
            type="button"
            aria-busy={exportingBundle} disabled={exportingBundle}
            onClick={() => setConfirmExportOpen(true)}
          >
            {exportingBundle ? '打包中…' : '导出诊断日志包'}
          </button>
        </div>
      </section>
      <section className="panel" id="settings-2" tabIndex={-1}>
        <h3>能力详情</h3>
        {showCapabilities ? (
          <div className="table-wrap">
            <table>
              <thead>
                <tr>
                  <th>指标</th>
                  <th>来源</th>
                  <th>状态与说明</th>
                </tr>
              </thead>
              <tbody>
                {s!.capabilities.map(c => (
                  <tr key={c.id}>
                  <td>{metrics[c.id]?.join(" · ") ?? c.name}</td>
                    <td>{c.source || '未确定'}</td>
                    <td>{c.available ? c.id === 'fps' ? capabilityTiming(c.id, c.period_ms, c.unit) : '可用' : c.reason}</td>
                  </tr>
                ))}
              </tbody>
            </table>
          </div>
        ) : (
          <p className="subtle">未开始检查（请先连接设备并选择目标应用）</p>
        )}
      </section>
      <details className="panel" id="settings-3" tabIndex={-1}>
        <summary>技术诊断</summary>
        <p>版本 0.1.0 · 协议 v1</p>
        <pre>
          {JSON.stringify(
            {
              host,
              core_instance_id: s?.core_instance_id,
              control_revision: s?.control_revision,
              event_sequence: s?.event_sequence,
              diagnostics: s?.diagnostics,
            },
            null,
            2,
          )}
        </pre>
      </details>
      </div>

      <ConfirmDialog
        open={confirmRestartOpen}
        title="重启采集服务"
        confirmLabel="确认重启"
        cancelLabel="取消"
        confirmTone="danger"
        onConfirm={() => void handleRestartCore()}
        onCancel={() => setConfirmRestartOpen(false)}
      >
        <p>确认重启本地采集核心服务？重启后将使用新实例自动重连，不会自动续采旧测试。</p>
      </ConfirmDialog>

      <ConfirmDialog
        open={confirmExportOpen}
        title="导出诊断日志包"
        confirmLabel="确认导出"
        cancelLabel="取消"
        confirmTone="primary"
        onConfirm={() => void handleExportBundle()}
        onCancel={() => setConfirmExportOpen(false)}
      >
        <p>
          将收集宿主日志、Core 日志及当前状态摘要并导出为 ZIP 文件。设备序列号仅保留后 4 位，IP
          地址与用户目录将自动脱敏；为便于排查问题，应用包名会保留在日志包中。是否继续？
        </p>
      </ConfirmDialog>
    </div>
  );
}
