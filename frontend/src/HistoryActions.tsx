import { Icon } from './ui/icons';
import { useEffect, useRef, useState } from 'react';
import type { CoreBridge } from './bridge';
import { errorText } from './bridge';
import type { Marker, RecordInfo } from './protocol';
import { formatBytes } from './constants';

export interface AuxJob {
  id: string;
  type: 'archive' | 'maintenance';
  status: string;
  record_id?: string;
  progress?: number;
  error?: string;
  final_path?: string;
  display_path?: string;
  local_record_id?: string;
  duplicate?: boolean;
  kind?: string;
  source_archive?: string;
  details_loaded?: boolean;
  recovery_preview?: {
    archive_sha256: string;
    source_session_id: string;
    recoverable: boolean;
    valid_sample_rows: number;
    invalid_blocks: number;
    missing_ranges: unknown[];
  };
}

type Register = (id: string, type: AuxJob['type']) => Promise<void>;
const terminal = (s: string) => ['succeeded', 'failed', 'cancelled'].includes(s);

export function AuxJobs({
  core,
  jobs,
  setJobs,
  onImported,
  onMaintenanceSucceeded,
  disablePolling = false,
}: {
  core: CoreBridge;
  jobs: AuxJob[];
  setJobs: React.Dispatch<React.SetStateAction<AuxJob[]>>;
  onImported: (id: string) => void;
  onMaintenanceSucceeded?: (job: AuxJob) => void;
  disablePolling?: boolean;
}) {
  const [error, setError] = useState('');
  const [confirmPartial, setConfirmPartial] = useState<string | null>(null);
  const notifiedMaintenance = useRef<Set<string>>(new Set());
  const maintenanceCallbackRef = useRef(onMaintenanceSucceeded);
  maintenanceCallbackRef.current = onMaintenanceSucceeded;

  useEffect(() => {
    if (disablePolling) return;
    for (const j of jobs) {
      if (j.type === 'maintenance' && j.status === 'succeeded' && !notifiedMaintenance.current.has(j.id)) {
        notifiedMaintenance.current.add(j.id);
        maintenanceCallbackRef.current?.(j);
      }
    }
  }, [jobs, disablePolling]);

  async function retryMaintenance(j: AuxJob) {
    try {
      const r = await core.command<{ job_id: string; job: Omit<AuxJob, 'type'> }>('retry_maintenance', {
        job_id: j.id,
      });
      setJobs(old =>
        old.map(v =>
          v.id === j.id ? { ...r.job, id: r.job_id, type: 'maintenance', details_loaded: false } : v,
        ),
      );
    } catch (e) {
      setError(errorText(e));
    }
  }

  useEffect(() => {
    if (disablePolling || !jobs.some(j => !terminal(j.status) || !j.details_loaded)) return;
    let pending = false;
    let live = true;
    const timer = setInterval(async () => {
      if (pending) return;
      pending = true;
      try {
        const next = await Promise.all(
          jobs.map(async j =>
            terminal(j.status) && j.details_loaded
              ? j
              : {
                  ...(await core.command<Omit<AuxJob, 'type'>>(
                    j.type === 'archive' ? 'get_archive' : 'get_maintenance',
                    { job_id: j.id },
                  )),
                  type: j.type,
                  details_loaded: terminal(j.status),
                },
          ),
        );
        if (live) setJobs(next);
      } catch (e) {
        if (live) setError(errorText(e));
      } finally {
        pending = false;
      }
    }, 1000);
    return () => {
      live = false;
      clearInterval(timer);
    };
  }, [core, jobs, setJobs]);

  if (!jobs.length) return null;
  const labels: Record<string, string> = {
    queued: '排队中',
    preflight: '正在检查',
    extracting: '正在解包',
    generating: '正在归档',
    validating: '正在校验',
    publishing: '正在提交',
    published_pending_catalog: '正在登记记录',
    succeeded: '已完成',
    failed: '失败',
    cancelled: '已取消',
    cancelling: '正在取消',
    copying: '正在复制',
    running: '正在处理',
  };

  return (
    <section className="panel">
      <h3>归档与维护任务</h3>
      {error && <p role="alert">{error}</p>}
      {jobs.map(j => (
        <div className="export-job" key={j.id}>
          <div>
            <b>
              {j.type === 'archive' ? (j.kind === 'import' ? '导入数据包' : '归档数据包') : '记录维护'} ·{' '}
              {labels[j.status] || j.status}
            </b>
            <span role={j.error && !j.duplicate ? 'alert' : undefined}>
              {j.duplicate
                ? '已有相同来源的本地副本，未覆盖记录。'
                : j.error || j.display_path || j.final_path}
            </span>
          </div>
          {!terminal(j.status) &&
              <progress max={100} value={j.progress || undefined} aria-label="任务进度" />}
          {j.status === 'succeeded' && j.local_record_id && (
            <button type="button" onClick={() => onImported(j.local_record_id!)}>打开导入记录</button>
          )}
          {j.status === 'failed' && j.type === 'maintenance' && (
            <button type="button" onClick={() => void retryMaintenance(j)}>重试维护任务</button>
          )}
          {j.status === 'failed' && j.type === 'archive' && (
            <button type="button"
              onClick={() =>
                void core
                  .command<AuxJob>('retry_archive', { job_id: j.id })
                  .then(x =>
                    setJobs(old =>
                      old.map(v =>
                        v.id === j.id ? { ...x, type: 'archive', details_loaded: false } : v,
                      ),
                    ),
                  )
                  .catch(e => setError(errorText(e)))
              }
            >
              重试归档任务
            </button>
          )}
          {j.status === 'failed' && j.recovery_preview?.recoverable && (
            <div className="notice warning">
              <span>
                归档部分损坏：仍可验证 {j.recovery_preview.valid_sample_rows}{' '}
                条采样。损坏范围保留为缺失，不纳入有效数据；原数据包保持不变。
              </span>
              <details>
                <summary>查看缺失范围</summary>
                <pre>{JSON.stringify(j.recovery_preview.missing_ranges, null, 2)}</pre>
              </details>
              {confirmPartial !== j.id ? (
                <button type="button" onClick={() => setConfirmPartial(j.id)}>查看部分恢复确认</button>
              ) : (
                <div>
                  <p>确认创建包含缺失的新记录？此操作只能恢复校验通过的数据块，无法还原损坏数据。</p>
                  <button type="button"
                    onClick={() =>
                      void core
                        .command<{ job_id: string }>('import_archive', {
                          source_file: j.source_archive,
                          recover_partial: true,
                          expected_archive_sha256: j.recovery_preview!.archive_sha256,
                          force_copy: true,
                        })
                        .then(async r => {
                          const job = await core.command<Omit<AuxJob, 'type'>>('get_archive', {
                            job_id: r.job_id,
                          });
                          setJobs(old => [...old, { ...job, type: 'archive' }]);
                          setConfirmPartial(null);
                        })
                        .catch(e => setError(errorText(e)))
                    }
                  >
                    确认恢复可验证的部分
                  </button>
                  <button type="button" onClick={() => setConfirmPartial(null)}>返回</button>
                </div>
              )}
            </div>
          )}
          {j.type === 'archive' && !['succeeded', 'cancelled'].includes(j.status) && (
            <button type="button"
              onClick={() =>
                void core
                  .command<AuxJob>('cancel_archive', { job_id: j.id })
                  .then(x =>
                    setJobs(old => old.map(v => (v.id === j.id ? { ...x, type: 'archive' } : v))),
                  )
                  .catch(e => setError(errorText(e)))
              }
            >
              {j.status === 'failed' ? '移除失败任务' : '取消'}
            </button>
          )}
        </div>
      ))}
    </section>
  );
}

export function ImportRecordForm({
  core,
  disabled,
  register,
  onSubmitted,
}: {
  core: CoreBridge;
  disabled: boolean;
  register: Register;
  onSubmitted?: () => void;
}) {
  const [file, setFile] = useState('');
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const [copy, setCopy] = useState(false);

  async function submit() {
    setBusy(true);
    setError('');
    try {
      const r = await core.command<{ job_id: string }>('import_archive', {
        source_file: file,
        force_copy: copy,
      });
      await register(r.job_id, 'archive');
      setFile('');
      onSubmitted?.();
    } catch (e) {
      setError(errorText(e));
    } finally {
      setBusy(false);
    }
  }

  return (
    <form className="import-record-form" onSubmit={e => {
      e.preventDefault();
      if (!disabled && !busy && file.trim()) void submit();
    }}>
      <p className="subtle">
        另存本地副本，保留来源，不覆盖已有记录。
      </p>
      <label>
        数据包文件
        <input
          value={file}
          onChange={e => setFile(e.target.value)}
          placeholder="本地 .aprof 文件路径"
        />
      </label>
      <label className="inline-choice">
        <input type="checkbox" checked={copy} onChange={e => setCopy(e.target.checked)} />
        来源重复时另存副本
      </label>
      <div className="actions">
        <button type="button"
          disabled={disabled || busy}
          onClick={() =>
            void core
              .chooseArchive()
              .then(p => {
                if (p) setFile(p);
              })
              .catch(e => setError(errorText(e)))
          }
        >
          选择数据包
        </button>
        <button type="submit" className="primary" disabled={disabled || busy || !file.trim()}
          aria-busy={busy} aria-describedby="import-help">
          校验并导入
        </button>
      </div>
      <p id="import-help" className="subtle">{disabled ? '当前测试或连接状态不允许导入。' : '选择或填写本地 .aprof 文件后即可导入。'}</p>
      {error && <p role="alert">{error}</p>}
    </form>
  );
}


export type RecordActionSection = 'all' | 'metadata' | 'reanalyze' | 'archive' | 'move';

export function RecordActions({
  core,
  record,
  markers = [],
  disabled,
  refresh,
  register,
  section = 'all',
}: {
  core: CoreBridge;
  record: RecordInfo;
  markers?: Marker[];
  disabled: boolean;
  refresh: () => Promise<void>;
  register: Register;
  section?: RecordActionSection;
}) {
  const [name, setName] = useState(record.name);
  const [notes, setNotes] = useState(record.notes ?? '');
  const [tags, setTags] = useState<string[]>(record.tags ?? []);
  const [tagInput, setTagInput] = useState('');
  const [fps, setFps] = useState('');
  const [expectation, setExpectation] = useState('unknown');
  const [destination, setDestination] = useState('');
  const [confirmDelete, setConfirmDelete] = useState(false);
  const [busy, setBusy] = useState(false);
  const [error, setError] = useState('');
  const [message, setMessage] = useState('');

  useEffect(() => {
    setName(record.name);
    setNotes(record.notes ?? '');
    setTags(record.tags ?? []);
    setTagInput('');
    setConfirmDelete(false);
    setMessage('');
  }, [record.id, record.metadata_revision, record.name, record.notes, record.tags]);

  async function run(fn: () => Promise<void>) {
    setBusy(true);
    setError('');
    setMessage('');
    try {
      await fn();
    } catch (e) {
      setError(errorText(e));
    } finally {
      setBusy(false);
    }
  }

  const [analysisScene, setAnalysisScene] = useState('');
  useEffect(() => {
    setAnalysisScene('');
  }, [record.id]);
  const [diskUsage, setDiskUsage] = useState<{
    disk_bytes: string;
    file_count: number;
    retained_version_count: number;
  } | null>(null);

  async function reviewDelete() {
    setConfirmDelete(false);
    setDiskUsage(null);
    await run(async () => {
      const usage = await core.command<{
        record_id: string;
        disk_bytes: string;
        file_count: number;
        retained_version_count: number;
      }>('record_disk_usage', { record_id: record.id });
      if (usage.record_id !== record.id)
        throw new Error('记录占用信息不匹配，请重新打开记录。');
      setDiskUsage(usage);
      setConfirmDelete(true);
    });
  }

  const addTagsFromText = (raw: string) => {
    const pieces = raw
      .split(/[,，\n]/)
      .map(s => s.trim())
      .filter(Boolean);
    if (!pieces.length) return;
    setTags(old => {
      const next = [...old];
      for (const piece of pieces) {
        if (next.length >= 50) break;
        if (!next.includes(piece)) next.push(piece);
      }
      return next;
    });
    setTagInput('');
  };

  const blocked = disabled || busy;

  const content = (
    <>
      {error && <p role="alert">{error}</p>}
      {message && <p role="status">{message}</p>}
      {(section === 'all' || section === 'metadata') && (
        <section>
          {section === 'all' && <h4>记录信息与标签</h4>}
            {record.last_frame_source?.adapter && (
              <details className="subtle"><summary>末次帧图层解析方式</summary>
                {record.last_frame_source.adapter} · {record.last_frame_source.layer_name}
              </details>
            )}
          <div className="details-form two-fields">
            <label>
              名称
              <input maxLength={200} value={name} onChange={e => setName(e.target.value)} />
            </label>
            <label>
              备注
              <input maxLength={2000} value={notes} onChange={e => setNotes(e.target.value)} />
            </label>
          </div>
          <div className="tags-editor">
            <label>
              记录标签（回车或逗号添加，最多 50 个）
              <div className="tag-input-row">
                <input
                  value={tagInput}
                  placeholder="输入标签后按回车"
                  maxLength={200}
                  disabled={tags.length >= 50}
                  onChange={e => {
                    const val = e.target.value;
                    if (val.includes(',') || val.includes('，')) addTagsFromText(val);
                    else setTagInput(val);
                  }}
                  onKeyDown={e => {
                    if (e.nativeEvent.isComposing) return;
                    if (e.key === 'Enter') {
                      e.preventDefault();
                      addTagsFromText(tagInput);
                    }
                  }}
                />
                <button
                  type="button"
                  disabled={!tagInput.trim() || tags.length >= 50}
                  onClick={() => addTagsFromText(tagInput)}
                >
                  添加
                </button>
              </div>
            </label>
            {tags.length > 0 && (
              <div className="tag-chip-list">
                {tags.map(tag => (
                  <span key={tag} className="tag-chip">
                    {tag}
                    <button
                      type="button"
                      aria-label={`移除标签 ${tag}`}
                      onClick={() => setTags(old => old.filter(t => t !== tag))}
                    >
                      <Icon name="close" />
                    </button>
                  </span>
                ))}
              </div>
            )}
          </div>
          <div className="actions">
            <button className="primary" type="button"
              aria-busy={busy} disabled={busy || !name.trim()}
              onClick={() =>
                void run(async () => {
                  const finalTags = tagInput.trim()
                    ? Array.from(new Set([...tags, tagInput.trim()])).slice(0, 50)
                    : tags;
                  await core.command('edit_record_metadata', {
                    record_id: record.id,
                    expected_metadata_revision: record.metadata_revision,
                    name: name.trim(),
                    notes,
                    tags: finalTags,
                  });
                  setTags(finalTags);
                  setTagInput('');
                  await refresh();
                  setMessage('记录信息已保存，重新导出后可查看更新。');
                })
              }
            >
              保存记录信息
            </button>
          </div>
        </section>
      )}
      {(section === 'all' || section === 'reanalyze') && (
        <section>
          {section === 'all' && <h4>重新分析</h4>}
          <p className="subtle">
            保留原始数据，生成新版本后需重新导出报告。
            {analysisScene && '仅修订此场景至下一场景的区间。'}
          </p>
          <label>
            重算范围
            <select value={analysisScene} onChange={e => setAnalysisScene(e.target.value)}>
              <option value="">全程</option>
              {markers
                .filter(m => !m.kind || m.kind === 'scene')
                .map((m, i) => (
                  <option key={m.id ?? m.marker_id ?? i} value={m.id ?? m.marker_id}>
                    {i + 1}. {m.name}
                  </option>
                ))}
            </select>
          </label>
          <div className="details-form two-fields">
            <label>
              目标帧率
              <input
                type="number"
                min={1}
                max={480}
                value={fps}
                onChange={e => setFps(e.target.value)}
                placeholder="例如 60"
              />
            </label>
            <label>
              更新预期
              <select value={expectation} onChange={e => setExpectation(e.target.value)}>
                <option value="unknown">未知</option>
                <option value="continuous">持续更新</option>
                <option value="on_demand">按需更新 / 静止画面</option>
              </select>
            </label>
          </div>
          <div className="actions">
            <button className="primary" type="button"
              aria-busy={busy} disabled={blocked}
              onClick={() =>
                void run(async () => {
                  await core.command('reanalyze_record', {
                    record_id: record.id,
                    expected_analysis_revision: record.analysis_revision,
                    target_fps: fps ? Number(fps) : null,
                    update_expectation: expectation,
                    ...(analysisScene ? { scene_occurrence_id: analysisScene } : {}),
                  });
                  await refresh();
                  setMessage('新的分析版本已保存。');
                })
              }
            >
              生成新分析版本
            </button>
          </div>
        </section>
      )}
      {(section === 'all' || section === 'archive') && (
        <section>
          {section === 'all' && <h4>导出可导入数据包</h4>}
          <p className="subtle">所选指标和必要原始数据将另存到 reports 子目录。</p>
          <div className="actions">
            <button className="primary" type="button"
              aria-busy={busy} disabled={busy}
              onClick={() =>
                void run(async () => {
                  const r = await core.command<{ job_id: string }>('export_archive', {
                    record_id: record.id,
                  });
                  await register(r.job_id, 'archive');
                })
              }
            >
              导出数据包
            </button>
          </div>
        </section>
      )}
      {(section === 'all' || section === 'move') && (
        <form onSubmit={e => {
          e.preventDefault();
          if (blocked || !destination.trim()) return;
          void run(async () => {
            const r = await core.command<{ job_id: string }>('move_record', {
              record_id: record.id, destination_dir: destination.trim(),
            });
            await register(r.job_id, 'maintenance');
          });
        }}>
          {section === 'all' && <h4>测试记录维护</h4>}
          <p className="subtle">维护期间暂停接受新测试。正在导出引用的记录不能移动或删除。</p>
          <label>
            迁移到本地目录
            <input value={destination} onChange={e => setDestination(e.target.value)} />
          </label>
          <div className="actions">
            <button type="button"
              aria-busy={busy} disabled={blocked}
              onClick={() =>
                void run(async () => {
                  const p = await core.chooseDirectory();
                  if (p) setDestination(p);
                })
              }
            >
              选择迁移目录
            </button>
            <button className="primary" type="submit" aria-busy={busy} disabled={blocked || !destination.trim()}>
              校验并迁移记录
            </button>
            {section === 'all' && (
              <button type="button" className="danger-button" aria-busy={busy} disabled={blocked} onClick={() => void reviewDelete()}>
                删除测试记录
              </button>
            )}
          </div>
          {section === 'all' && confirmDelete && diskUsage && (
            <div className="notice warning">
              <span>
                确认删除“{record.name}”？此操作移除本地原始记录和保留的恢复版本；已经导出的报告保留。当前占用{' '}
                {formatBytes(diskUsage.disk_bytes)}，{diskUsage.file_count} 个文件
                {diskUsage.retained_version_count > 0 && `，含 ${diskUsage.retained_version_count} 个保留版本`}。
              </span>
              <button type="button"
                aria-busy={busy} disabled={blocked}
                onClick={() =>
                  void run(async () => {
                    const r = await core.command<{ job_id: string }>('delete_record', {
                      record_id: record.id,
                      confirmed: true,
                    });
                    await register(r.job_id, 'maintenance');
                    setConfirmDelete(false);
                    setMessage('删除已受理，完成后刷新记录列表。');
                  })
                }
              >
                确认删除这条记录
              </button>
              <button type="button" onClick={() => setConfirmDelete(false)}>保留记录</button>
            </div>
          )}
        </form>
      )}
    </>
  );

  if (section !== 'all') {
    return <div className="record-actions record-actions-flat">{content}</div>;
  }

  return (
    <details className="record-actions">
      <summary>记录信息、分析配置与数据管理</summary>
      {content}
    </details>
  );
}
