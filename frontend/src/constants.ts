export type PageId = 'prepare' | 'history' | 'compare' | 'diagnostics';

export const isToolJank = (id: string) => id === 'tool_jank' || id === 'tool_big_jank';

export const names: Record<string, string> = {
  battery_current: '整机电池净电流',
  battery_voltage: '电池电压',
  battery_power: '整机电池侧净功率',
  battery_charge: '整机电池侧累计电荷',
  battery_energy: '整机电池侧累计能耗',
  thermal: '热传感器与热限制等级',
  battery: '电池状态（电量 / 温度 / 充电）',
  cpu_frequency: 'CPU 逐核频率',
  system_network: '整机各接口流量',
  fps: '显示 FPS',
  frame_interval: '显示帧间隔',
  slow_frames: '工具慢帧',
  long_frames: '长帧（超过 100 ms）',
  system_jank: '系统 Jank',
  tool_jank: 'Jank（帧间隔算法）',
  tool_big_jank: 'BigJank（帧间隔算法）',
  app_cpu: 'App 主进程 CPU（单核等效）',
  app_cpu_normalized: 'App 主进程 CPU（整机占比）',
  system_cpu: '整机 CPU',
  app_rss: 'App 主进程 RSS',
  app_pss: 'App 主进程 PSS',
};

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
