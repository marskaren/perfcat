import { useEffect, useState } from 'react';
import { errorText } from '../bridge';
import type { CoreBridge } from '../bridge';
import { relativeMilliseconds } from '../protocol';
import type { RecordDetail, Summary } from '../protocol';
import type { TimeRange } from '../workspace-model';
import { FloatingPanel } from '../FloatingPanel';
import { FrameTail } from '../FrameTail';
import { RecordActions } from '../HistoryActions';
import type { AuxJob } from '../HistoryActions';
import { ConfirmDialog } from './ConfirmDialog';
import { displayMetricValue } from '../metric-components';
import { formatBytes, formatNumber, integrityNames, isToolJank, names, stopText } from '../constants';
import { formatCreatedDate, integrityTone } from '../pages/HistoryWorkspace';

type MoreTab = 'menu' | 'move' | 'metadata' | 'reanalyze' | 'archive' | 'stats' | 'raw';

export function ResultToolbarHeading({
  core,
  detail,
  headingRef,
  disabled,
  refreshDetail,
}: {
  core: CoreBridge;
  detail: RecordDetail;
  headingRef?: React.RefObject<HTMLHeadingElement | null>;
  disabled: boolean;
  refreshDetail: () => Promise<void>;
}) {
  const [renaming, setRenaming] = useState(false);
  const [draftName, setDraftName] = useState(detail.record.name);
  const [saving, setSaving] = useState(false);
  const [renameError, setRenameError] = useState('');

  useEffect(() => {
    setRenaming(false);
    setDraftName(detail.record.name);
    setRenameError('');
  }, [detail.record.id, detail.record.name]);

  const submitRename = async () => {
    const trimmed = draftName.trim();
    if (!trimmed || trimmed === detail.record.name) {
      setRenaming(false);
      return;
    }
    setSaving(true);
    setRenameError('');
    try {
      await core.command('edit_record_metadata', {
        record_id: detail.record.id,
        expected_metadata_revision: detail.record.metadata_revision,
        name: trimmed,
        notes: detail.record.notes ?? '',
        ...(detail.record.tags ? { tags: detail.record.tags } : {}),
      });
      await refreshDetail();
      setRenaming(false);
    } catch (e) {
      setRenameError(errorText(e));
    } finally {
      setSaving(false);
    }
  };

  const tone = integrityTone(detail.record.integrity);

  return (
    <div className="session-heading result-heading">
      {renaming ? (
        <div className="inline-rename-row">
          <input
            aria-label="编辑记录名称"
            value={draftName}
            maxLength={200}
            autoFocus
            disabled={saving}
            onChange={e => setDraftName(e.target.value)}
            onKeyDown={e => {
              if (e.key === 'Enter') void submitRename();
              if (e.key === 'Escape') {
                setRenaming(false);
                setDraftName(detail.record.name);
              }
            }}
          />
          <button type="button" className="primary" disabled={saving || !draftName.trim()} onClick={() => void submitRename()}>
            保存
          </button>
          <button
            type="button"
            className="text-button"
            disabled={saving}
            onClick={() => {
              setRenaming(false);
              setDraftName(detail.record.name);
            }}
          >
            取消
          </button>
          {renameError && (
            <span role="alert" className="subtle">
              {renameError}
            </span>
          )}
        </div>
      ) : (
        <div className="result-title-row">
          <h2 ref={headingRef} tabIndex={-1} title={detail.record.name}>
            {detail.record.name}
          </h2>
          <button
            type="button"
            className="text-button rename-pencil-btn"
            aria-label="重命名记录"
            title="重命名记录"
            disabled={disabled}
            onClick={() => {
              setDraftName(detail.record.name);
              setRenaming(true);
            }}
          >
            ✎
          </button>
        </div>
      )}
      <div className="result-meta-strip">
        <span>{formatCreatedDate(detail.record.created_at_utc)}</span>
        {detail.record.target?.model && <span>{detail.record.target.model}</span>}
        {detail.record.target?.package && (
          <span className="ellipsis-text result-meta-pkg" title={detail.record.target.package}>
            {detail.record.target.package}
          </span>
        )}
        {detail.record.target?.version_name && <span>v{detail.record.target.version_name}</span>}
        <span>{stopText(detail.record.stop_reason)}</span>
        <span className={`badge badge-integrity-${tone}`}>
          {integrityNames[detail.record.integrity ?? ''] ?? '待确认'}
        </span>
      </div>
    </div>
  );
}

export function ResultToolbarActions({
  core,
  detail,
  analysisSummary,
  historyIds,
  historyLabels,
  historyBusy,
  running,
  connected,
  isPrepareEnded = false,
  recordPage,
  pageOffsets,
  onStartNewTest,
  onExport,
  onSelectRange,
  onOpenRecordPage,
  onAddToCompare,
  registerJob,
  refreshDetail,
}: {
  core: CoreBridge;
  detail: RecordDetail | null;
  analysisSummary: Summary | null;
  historyIds: string[];
  historyLabels: Record<string, string>;
  historyBusy: string | null;
  running: boolean;
  connected: boolean;
  isPrepareEnded?: boolean;
  recordPage: number;
  pageOffsets: number[];
  onStartNewTest: () => void;
  onExport: () => void;
  onSelectRange: (range: TimeRange) => Promise<void>;
  onOpenRecordPage: (offset: number) => Promise<void>;
  onAddToCompare: () => void;
  registerJob: (id: string, type: AuxJob['type']) => Promise<void>;
  refreshDetail: () => Promise<void>;
}) {
  const [moreTab, setMoreTab] = useState<MoreTab>('menu');
  const [deleteDialogOpen, setDeleteDialogOpen] = useState(false);
  const [deleteUsage, setDeleteUsage] = useState<{
    disk_bytes: string;
    file_count: number;
    retained_version_count: number;
  } | null>(null);
  const [deleteBusy, setDeleteBusy] = useState(false);
  const [deleteError, setDeleteError] = useState('');

  useEffect(() => {
    setMoreTab('menu');
    setDeleteDialogOpen(false);
    setDeleteUsage(null);
    setDeleteError('');
  }, [detail?.record.id]);

  const startDeleteReview = async () => {
    if (!detail) return;
    setDeleteBusy(true);
    setDeleteError('');
    try {
      const usage = await core.command<{
        record_id: string;
        disk_bytes: string;
        file_count: number;
        retained_version_count: number;
      }>('record_disk_usage', { record_id: detail.record.id });
      if (usage.record_id !== detail.record.id) {
        throw new Error('记录占用信息不匹配，请重新打开记录。');
      }
      setDeleteUsage(usage);
      setDeleteDialogOpen(true);
    } catch (e) {
      setDeleteError(errorText(e));
      setDeleteDialogOpen(true);
    } finally {
      setDeleteBusy(false);
    }
  };

  const confirmDeleteRecord = async () => {
    if (!detail) return;
    setDeleteBusy(true);
    setDeleteError('');
    try {
      const r = await core.command<{ job_id: string }>('delete_record', {
        record_id: detail.record.id,
        confirmed: true,
      });
      await registerJob(r.job_id, 'maintenance');
      setDeleteDialogOpen(false);
    } catch (e) {
      setDeleteError(errorText(e));
    } finally {
      setDeleteBusy(false);
    }
  };

  const rawMetricColumns = (detail?.record.selected_metrics ?? []).slice(0, 4);
  const originNs = detail?.record.actual_start_host_ns ?? '0';

  return (
    <>
      {isPrepareEnded && <button onClick={onStartNewTest}>开始新测试</button>}
      <button type="button" onClick={onAddToCompare} disabled={!detail}>
        加入对比
      </button>
      <button type="button" className="primary" onClick={onExport} disabled={!detail}>
        导出报告
      </button>
      <button
        type="button"
        className="danger-button"
        disabled={!detail || running || !connected || deleteBusy}
        onClick={() => void startDeleteReview()}
      >
        删除
      </button>
      <FloatingPanel
        label="更多操作与记录详情"
        trigger="更多 ▾"
        className="record-menu"
        onOpenChange={open => {
          if (!open) setMoreTab('menu');
        }}
      >
        {detail && (
          <div className="record-menu-flat">
            {moreTab === 'menu' ? (
              <div className="more-action-list" role="menu">
                <button type="button" role="menuitem" onClick={() => setMoreTab('move')}>
                  迁移
                </button>
                <button type="button" role="menuitem" onClick={() => setMoreTab('metadata')}>
                  编辑备注与标签
                </button>
                <button type="button" role="menuitem" onClick={() => setMoreTab('reanalyze')}>
                  重新分析
                </button>
                <button type="button" role="menuitem" onClick={() => setMoreTab('archive')}>
                  导出数据包 (.aprof)
                </button>
                <button type="button" role="menuitem" onClick={() => setMoreTab('stats')}>
                  统计明细
                </button>
                <button type="button" role="menuitem" onClick={() => setMoreTab('raw')}>
                  原始采样表
                </button>
              </div>
            ) : (
              <div>
                <div className="more-panel-nav">
                  <button type="button" className="text-button" onClick={() => setMoreTab('menu')}>
                    ← 返回菜单
                  </button>
                </div>
                {(moreTab === 'move' ||
                  moreTab === 'metadata' ||
                  moreTab === 'reanalyze' ||
                  moreTab === 'archive') && (
                  <RecordActions
                    key={`${detail.record.id}-${moreTab}`}
                    core={core}
                    record={detail.record}
                    markers={detail.markers}
                    disabled={running || !connected}
                    register={registerJob}
                    refresh={refreshDetail}
                    section={moreTab}
                  />
                )}
                {moreTab === 'stats' && (
                  <div className="stats-detail-panel">
                    <FrameTail event={detail.record.right_censored_frame_event} />
                    <div className="table-wrap">
                      <table>
                        <thead>
                          <tr>
                            <th>指标</th>
                            <th>均值 / 有效区间累计 / Jank 每10分钟率</th>
                            <th>最小</th>
                            <th>最大</th>
                            <th>P95 / P99</th>
                            <th>帧事件次数 / 占比</th>
                            <th>覆盖率</th>
                            <th>有效样本</th>
                          </tr>
                        </thead>
                        <tbody>
                          {historyIds.map(id => {
                            const m = (analysisSummary ?? detail.summary).metrics[id];
                            return (
                              <tr key={id}>
                                <td>{historyLabels[id] || id}</td>
                                <td>
                                  {m?.numeric === false
                                    ? (displayMetricValue(id, m.last) ?? '—')
                                    : formatNumber(
                                        isToolJank(id)
                                          ? m?.event_rate_per_10min
                                          : m?.observed_total ?? m?.mean,
                                      )}{' '}
                                  {isToolJank(id) ? '次/10min' : m?.unit}
                                </td>
                                <td>{formatNumber(m?.min)}</td>
                                <td>{formatNumber(m?.max)}</td>
                                <td>
                                  {formatNumber(m?.p95_ms)} / {formatNumber(m?.p99_ms)}
                                  {m?.small_sample && <small>小样本，仅供观察</small>}
                                </td>
                                <td>
                                  {formatNumber(
                                    isToolJank(id)
                                      ? m?.event_count
                                      : id === 'system_jank'
                                        ? m?.jank_count
                                        : id === 'long_frames'
                                          ? m?.long_count
                                          : m?.slow_count,
                                    0,
                                  )}{' '}
                                  /{' '}
                                  {formatNumber(
                                    isToolJank(id)
                                      ? m?.event_ratio
                                      : id === 'system_jank'
                                        ? m?.jank_ratio
                                        : id === 'long_frames'
                                          ? m?.long_ratio
                                          : m?.slow_ratio,
                                  )}
                                  {(isToolJank(id)
                                    ? m?.event_ratio
                                    : id === 'system_jank'
                                      ? m?.jank_ratio
                                      : id === 'long_frames'
                                        ? m?.long_ratio
                                        : m?.slow_ratio) != null
                                    ? '%'
                                    : ''}
                                </td>
                                <td>
                                  {formatNumber(m?.coverage)}
                                  {m?.coverage != null ? '%' : ''}
                                  {isToolJank(id) && (
                                    <small>算法可判定覆盖 {formatNumber(m?.evaluation_coverage)}%</small>
                                  )}
                                  {id === 'system_jank' && (
                                    <small>分类覆盖 {formatNumber(m?.classification_coverage)}%</small>
                                  )}
                                </td>
                                <td>
                                  {m?.count ?? 0}
                                  {isToolJank(id) && (
                                    <details>
                                      <summary>
                                        可判定 / 有效帧间隔：{m?.eligible_interval_count ?? 0} /{' '}
                                        {m?.valid_interval_count ?? 0}
                                      </summary>
                                      <p>
                                        可判定时长 {formatNumber(Number(m?.evaluated_time_ns ?? 0) / 1e9)} 秒
                                      </p>
                                    </details>
                                  )}
                                </td>
                              </tr>
                            );
                          })}
                        </tbody>
                      </table>
                    </div>
                    {detail.record.selected_metrics
                      .filter(id => (analysisSummary ?? detail.summary).metrics[id]?.details?.length)
                      .map(id => (
                        <details className="group-summary" key={id}>
                          <summary>{names[id] || id} · 最后一次有效分项观测</summary>
                          <p className="subtle">以下不是全程均值；没有跨 CPU 核心或网络接口求和。</p>
                          <dl className="metric-details">
                            {(analysisSummary ?? detail.summary).metrics[id].details!.map((v, i) => (
                              <div key={i}>
                                <dt>{v.label}</dt>
                                <dd>
                                  {typeof v.value === 'number' ? formatNumber(v.value) : v.value ?? '—'}{' '}
                                  {v.unit}
                                </dd>
                              </div>
                            ))}
                          </dl>
                        </details>
                      ))}
                    {!!detail.markers.length && (
                      <div className="saved-labels-block">
                        <h4>已保存 Label（{detail.markers.length}）</h4>
                        <ul className="marker-list">
                          {detail.markers.map((m, i) => (
                            <li key={m.id ?? i}>
                              {m.name}
                              {m.note ? ` · ${m.note}` : ''}
                              {(m.kind ?? 'scene') === 'scene' && (
                                <button
                                  className="text-button"
                                  disabled={!!historyBusy || !m.interval}
                                  onClick={() => void onSelectRange(m.interval!)}
                                >
                                  查看该段统计
                                </button>
                              )}
                            </li>
                          ))}
                        </ul>
                      </div>
                    )}
                  </div>
                )}
                {moreTab === 'raw' && (
                  <div className="raw-samples-panel">
                    <p className="subtle">
                      当前显示 {detail.samples.length} / {detail.total_samples} 条采样
                    </p>
                    <div className="table-wrap">
                      <table>
                        <thead>
                          <tr>
                            <th>序号</th>
                            <th>时间 (s)</th>
                            {rawMetricColumns.map(id => (
                              <th key={id}>{names[id] || id}</th>
                            ))}
                            <th>原始 JSON</th>
                          </tr>
                        </thead>
                        <tbody>
                          {detail.samples.map((row, idx) => {
                            const relMs = relativeMilliseconds(row.host_timestamp_ns, originNs);
                            return (
                              <tr key={row.sequence ?? idx}>
                                <td>{row.sequence}</td>
                                <td>{relMs != null ? (relMs / 1000).toFixed(2) : '—'}</td>
                                {rawMetricColumns.map(id => {
                                  const m = row.metrics?.[id];
                                  return (
                                    <td key={id}>
                                      {m?.value == null
                                        ? '—'
                                        : typeof m.value === 'number'
                                          ? formatNumber(m.value)
                                          : String(m.value)}
                                    </td>
                                  );
                                })}
                                <td>
                                  <details>
                                    <summary>展开</summary>
                                    <pre>{JSON.stringify(row, null, 2)}</pre>
                                  </details>
                                </td>
                              </tr>
                            );
                          })}
                        </tbody>
                      </table>
                    </div>
                    <div className="pagination">
                      <button
                        disabled={!recordPage || !!historyBusy}
                        onClick={() =>
                          void onOpenRecordPage(pageOffsets[Math.max(0, pageOffsets.length - 2)])
                        }
                      >
                        上一页原始行
                      </button>
                      <button
                        disabled={
                          (detail.next_offset ?? recordPage + detail.samples.length) >=
                            detail.total_samples || !!historyBusy
                        }
                        onClick={() => void onOpenRecordPage(detail.next_offset ?? recordPage + 200)}
                      >
                        下一页原始行
                      </button>
                    </div>
                  </div>
                )}
              </div>
            )}
          </div>
        )}
      </FloatingPanel>

      <ConfirmDialog
        open={deleteDialogOpen}
        title={`确认删除“${detail?.record.name ?? ''}”？`}
        cancelLabel="保留记录"
        confirmLabel="确认删除这条记录"
        confirmDisabled={deleteBusy || !deleteUsage}
        onCancel={() => setDeleteDialogOpen(false)}
        onConfirm={() => void confirmDeleteRecord()}
      >
        {deleteUsage ? (
          <p>
            此操作移除本地原始记录和保留的恢复版本；已经导出的报告保留。当前占用{' '}
            <b>{formatBytes(deleteUsage.disk_bytes)}</b>，{deleteUsage.file_count} 个文件，含{' '}
            {deleteUsage.retained_version_count} 个保留版本。
          </p>
        ) : (
          <p className="subtle">正在读取磁盘占用…</p>
        )}
        {deleteError && <p role="alert">{deleteError}</p>}
      </ConfirmDialog>
    </>
  );
}
