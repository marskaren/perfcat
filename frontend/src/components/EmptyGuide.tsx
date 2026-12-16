import { Icon } from '../ui/icons';
import type { ReactNode } from 'react';
import type { Device, Target } from '../protocol';

export function EmptyGuide({
  title,
  description,
  children,
}: {
  title: string;
  description?: string;
  children?: ReactNode;
}) {
  return (
    <section className="panel empty-guide">
      <h3>{title}</h3>
      {description && <p className="subtle">{description}</p>}
      {children}
    </section>
  );
}

export function PrepareEmptyGuide({
  connected,
  deviceOnline,
  selectedDevice,
  hasUnauthorizedDevice,
  hasOfflineDevice,
  serial,
  packageName,
  target,
  recheckingTarget,
  selectedCount,
  startReason,
  onStart,
  onFocusStep,
}: {
  connected: boolean;
  deviceOnline: boolean;
  selectedDevice?: Device;
  hasUnauthorizedDevice: boolean;
  hasOfflineDevice: boolean;
  serial: string;
  packageName: string;
  target: Target | null;
  recheckingTarget: boolean;
  selectedCount: number;
  startReason: string;
  onStart: () => void;
  onFocusStep: (step: 'device' | 'app' | 'metrics') => void;
}) {
  const step1Done = deviceOnline;
  const step1Status = !connected
    ? '等待采集服务就绪'
    : deviceOnline
      ? `已连接 ${selectedDevice?.model || target?.model || serial}`
      : selectedDevice?.state === 'unauthorized' || hasUnauthorizedDevice
        ? '待授权：请在手机上允许 USB 调试'
        : serial || hasOfflineDevice
          ? '设备离线：请检查数据线或无线连接'
          : '未连接：请通过 USB 或 Wi-Fi 连接 Android 设备';

  const step2Done = deviceOnline && !!packageName && !!target && !recheckingTarget;
  const step2Status = !deviceOnline
    ? '请先连接在线设备'
    : !packageName
      ? '未选择：请在左侧选择正在运行的目标应用'
      : recheckingTarget || !target
        ? `核实中：正在确认 ${packageName}`
        : `已就绪 ${target.package}${target.version_name ? ` (v${target.version_name})` : ''}`;

  const step3Done = !startReason;
  const step3Status =
    selectedCount === 0
      ? '请至少选择 1 项采集指标'
      : startReason
        ? `已选 ${selectedCount} 项 · 请先完成前置条件与配置校验`
        : `已选 ${selectedCount} 项指标，点击开始后按需准备并采集`;

  return (
    <section className="prepare-empty-guide" aria-label="开始测试引导">
      <div className="guide-card">
        <h3>准备开始性能测试</h3>
        <p className="subtle">按以下步骤确认采集目标，点击「开始测试」后将直接呈现实时曲线与区间统计。</p>
        <ol className="guide-steps">
          <li className={`guide-step ${step1Done ? 'done' : 'pending'}`}>
            <span className="guide-step-index" aria-hidden="true">
              {step1Done ? <Icon name="check" /> : '1'}
            </span>
            <div className="guide-step-body">
              <b>连接 Android 设备</b>
              <span>{step1Status}</span>
            </div>
            {!step1Done && (
              <button type="button" onClick={() => onFocusStep('device')}>
                去连接
              </button>
            )}
          </li>
          <li className={`guide-step ${step2Done ? 'done' : 'pending'}`}>
            <span className="guide-step-index" aria-hidden="true">
              {step2Done ? <Icon name="check" /> : '2'}
            </span>
            <div className="guide-step-body">
              <b>选择目标应用</b>
              <span title={target?.package ?? packageName ?? undefined}>{step2Status}</span>
            </div>
            {step1Done && !step2Done && (
              <button type="button" onClick={() => onFocusStep('app')}>
                选择应用
              </button>
            )}
          </li>
          <li className={`guide-step ${step3Done ? 'done' : 'pending'}`}>
            <span className="guide-step-index" aria-hidden="true">
              {step3Done ? <Icon name="check" /> : '3'}
            </span>
            <div className="guide-step-body">
              <b>确认采集指标并开始</b>
              <span>{step3Status}</span>
            </div>
            {step3Done ? (
              <button type="button" className="primary" onClick={onStart}>
                立即开始
              </button>
            ) : (
              step2Done && (
                <button type="button" onClick={() => onFocusStep('metrics')}>
                  调整指标
                </button>
              )
            )}
          </li>
        </ol>
      </div>
    </section>
  );
}
