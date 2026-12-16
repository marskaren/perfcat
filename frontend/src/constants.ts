export type PageId = 'prepare' | 'history' | 'compare' | 'diagnostics';

export const isToolJank = (id: string) => id === 'tool_jank' || id === 'tool_big_jank';

export const metrics: Record<string, [label: string, unit: string]> = {
  fps: ['画面帧率', 'FPS'],
  frame_interval: ['帧间隔', 'ms'],
  app_rss: ['应用内存 RSS', 'MiB'],
  battery: ['电池状态', '% / °C'],
  battery_current: ['电池净电流', 'mA'],
  system_network: ['整机网络流量', 'B/s'],

  slow_frames: ['慢帧次数', '次'],
  tool_jank: ['卡顿 (Jank)', '次'],
  tool_big_jank: ['严重卡顿 (BigJank)', '次'],
  app_cpu: ['应用 CPU（单核）', '%'],
  system_cpu: ['整机 CPU', '%'],
  app_cpu_normalized: ['应用 CPU（整机占比）', '%'],
  app_pss: ['应用内存 PSS', 'MiB'],
  long_frames: ['长帧次数 (>100ms)', '次'],
  system_jank: ['系统 Jank', '次'],
  battery_voltage: ['电池电压', 'V'],
  battery_power: ['电池功率', 'mW'],
  battery_charge: ['累计耗电量', 'mAh'],
  battery_energy: ['累计能耗', 'mWh'],
  thermal: ['温控状态', '°C / 等级'],
  cpu_frequency: ['CPU 核心频率', 'MHz'],
};

export const names: Record<string, string> = Object.fromEntries(
  Object.entries(metrics).map(([id, [name]]) => [id, name]),
);

export function capabilityTiming(id: string, period: number, unit: string) {
  if (['fps', 'frame_interval', 'slow_frames', 'long_frames', 'system_jank', 'tool_jank', 'tool_big_jank'].includes(id))
    return '图层轮询 ' + period / 1000 + ' 秒 · 逐帧呈现时间戳' + (id === 'fps' ? ' · 回放 FPS 按 1 秒分桶' : '') + ' · ' + unit;
  return period / 1000 + ' 秒采样 · ' + unit;
}

export const framePreset = ['fps', 'frame_interval', 'slow_frames', 'tool_jank', 'tool_big_jank', 'app_cpu', 'system_cpu', 'app_rss'];
export const resourcePreset = ['app_cpu', 'system_cpu', 'app_rss'];

export const lifecycleNames: Record<string, string> = {
  idle: '准备测试',
  starting: '采集准备中',
  recording: '正在采集',
  stopping: '正在结束测试',
  saving: '正在保存',
  ended: '测试已结束',
};

export const jobNames: Record<string, string> = {
  queued: '排队中',
  preparing: '准备报告',
  generating: '正在生成',
  validating: '正在校验',
  waiting_resources: '优先保证当前测试，导出等待中',
  publishing: '正在发布',
  succeeded: '导出完成',
  failed: '导出失败',
  cancelled: '已取消',
};

export const stopReasons: Record<string, string> = {
  user_stop: '手动结束',
  duration_limit: '达到 8 小时上限',
  user_cancel_start: '已取消开始',
  startup_timeout: '启动超时',
  startup_failed: '启动失败',
  device_rebooted: '设备已重启',
  app_version_changed: '应用版本已变化',
  core_interrupted: '采集服务中断',
  unobservable_timeout: '等待恢复超时',
  storage_failed: '本地保存失败',
  queue_overflow: '采集队列超限',
};

export const stopText = (reason: string | null | undefined) =>
  reason ? (stopReasons[reason] || `异常结束：${reason}`) : '结束原因待确认';

export const integrityNames: Record<string, string> = {
  complete: '完整',
  gaps: '含缺失区间',
  with_gaps: '含缺失区间',
  missing: '含缺失区间',
  uncertain: '异常待确认',
  unknown: '完整性待确认',
  partial_corruption: '部分损坏',
};

export const formatNumber = (value: number | null | undefined, digits = 2) =>
  value == null || !Number.isFinite(value) ? '—' : value.toLocaleString('zh-CN', { maximumFractionDigits: digits });

export const formatDuration = (ms: number) =>
  `${Math.floor(ms / 3_600_000).toString().padStart(2, '0')}:${Math.floor(ms / 60_000) % 60 < 10 ? '0' : ''}${Math.floor(ms / 60_000) % 60}:${Math.floor(ms / 1000) % 60 < 10 ? '0' : ''}${Math.floor(ms / 1000) % 60}`;

export function formatBytes(bytesInput: number | string | null | undefined): string {
  const bytes = Number(bytesInput);
  if (!Number.isFinite(bytes) || bytes < 0) return '—';
  if (bytes < 1024) return `${bytes} B`;
  if (bytes < 1024 ** 2) return `${(bytes / 1024).toFixed(1)} KiB`;
  if (bytes < 1024 ** 3) return `${(bytes / 1024 ** 2).toFixed(2)} MiB`;
  return `${(bytes / 1024 ** 3).toFixed(2)} GiB`;
}
