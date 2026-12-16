import type { Dispatch, SetStateAction } from 'react';
import type { CoreBridge } from '../bridge';
import type { ExportJob } from '../protocol';
import { AuxJobs } from '../HistoryActions';
import type { AuxJob } from '../HistoryActions';
import { FloatingPanel } from '../FloatingPanel';
import { jobNames } from '../constants';

export function JobDrawer({
  open,
  onOpenChange,
  activeOrFailedJobs,
  core,
  jobs,
  auxJobs,
  setAuxJobs,
  exportPollError,
  onOpenExport,
  onRetryExport,
  onCancelExport,
  onImported,
  onMaintenanceSucceeded,
}: {
  open: boolean;
  onOpenChange: (open: boolean) => void;
  activeOrFailedJobs: number;
  core: CoreBridge;
  jobs: ExportJob[];
  auxJobs: AuxJob[];
  setAuxJobs: Dispatch<SetStateAction<AuxJob[]>>;
  exportPollError: string | null;
  onOpenExport: (jobId: string, kind: 'html' | 'excel' | 'directory') => void;
  onRetryExport: (jobId: string) => void;
  onCancelExport: (jobId: string) => void;
  onImported: (id: string) => void;
  onMaintenanceSucceeded?: (job: AuxJob) => void;
}) {
  return (
    <FloatingPanel
      label="后台任务"
      className="job-drawer"
      triggerClassName="status-jobs-button no-chevron"
      open={open}
      onOpenChange={onOpenChange}
      trigger={
        activeOrFailedJobs > 0 ? (
          <>
            后台任务 · <span className="job-badge">{activeOrFailedJobs}</span>
          </>
        ) : (
          '后台任务'
        )
      }
    >
      {exportPollError && (
        <p role="alert" className="subtle">
          导出状态轮询失败：{exportPollError}
        </p>
      )}
      {jobs.length === 0 && auxJobs.length === 0 && (
        <p className="subtle job-empty">当前没有正在进行或近期的后台任务</p>
      )}
      {jobs.length > 0 && (
        <section className="panel export-jobs" aria-label="导出任务">
          <h3>导出任务</h3>
          {jobs.map(j => (
            <div className="export-job" key={j.id}>
              <div>
                <b>{jobNames[j.status] || '正在处理'}</b>
                {j.error ? <p role="alert">{j.error}</p> : (
                  <span className="ellipsis-text" title={j.display_dir || j.published_dir || j.output_dir}>
                    {j.display_dir || j.published_dir || j.output_dir}
                  </span>
                )}
              </div>
              {!['failed', 'succeeded', 'cancelled'].includes(j.status) &&
              <progress max={100} value={j.progress || undefined} aria-label="导出进度" />}
              {j.status === 'succeeded' && (
                <div className="actions">
                  {(['html', 'excel', 'directory'] as const).map(kind => (
                    <button type="button" key={kind} onClick={() => onOpenExport(j.id, kind)}>
                      {kind === 'html' ? '打开 HTML' : kind === 'excel' ? '打开 Excel' : '定位文件夹'}
                    </button>
                  ))}
                </div>
              )}
              {j.status === 'failed' && (
                <>
                  <span>原始记录已保留</span>
                  <button type="button" onClick={() => onRetryExport(j.id)}>重试导出</button>
                </>
              )}
              {!['succeeded', 'cancelled'].includes(j.status) && (
                <button type="button" onClick={() => onCancelExport(j.id)}>
                  {j.status === 'failed' ? '放弃此导出' : '取消导出'}
                </button>
              )}
            </div>
          ))}
        </section>
      )}
      <AuxJobs
        core={core}
        jobs={auxJobs}
        setJobs={setAuxJobs}
        onImported={onImported}
        onMaintenanceSucceeded={onMaintenanceSucceeded}
        disablePolling
      />
    </FloatingPanel>
  );
}
