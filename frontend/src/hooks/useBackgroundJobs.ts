import { useEffect, useRef, useState } from 'react';
import { errorText, type CoreBridge } from '../bridge';
import type { AuxJob } from '../HistoryActions';
import type { ExportJob } from '../protocol';
export function useBackgroundJobs(core: CoreBridge) {
  const state = core.getState(),
    s = state.snapshot;
  const [exportPollError, setExportPollError] = useState<string | null>(null);
  const [jobs, setJobs] = useState<ExportJob[]>([]);
  const [auxJobs, setAuxJobs] = useState<AuxJob[]>([]);
  useEffect(() => {
    if (s?.export_jobs)
      setJobs((old) => {
        const next = s.export_jobs.map((j) => ({ ...old.find((v) => v.id === j.id), ...j }));
        return JSON.stringify(old) === JSON.stringify(next) ? old : next;
      });
  }, [s?.export_jobs]);

  useEffect(() => {
    const recovered: AuxJob[] = [
      ...(s?.archive_jobs ?? []).map((j) => ({ ...j, type: 'archive' as const })),
      ...(s?.maintenance_jobs ?? []).map((j) => ({ ...j, type: 'maintenance' as const })),
    ];
    if (recovered.length)
      setAuxJobs((old) => {
        const ids = new Set(recovered.map((j) => j.id));
        const next = [
          ...old.filter((j) => !ids.has(j.id)),
          ...recovered.map((j) => ({ ...old.find((v) => v.id === j.id), ...j })),
        ];
        return JSON.stringify(old) === JSON.stringify(next) ? old : next;
      });
  }, [s?.archive_jobs, s?.maintenance_jobs]);

  useEffect(() => {
    if (
      !state.connected ||
      !jobs.some(
        (j) =>
          !['succeeded', 'failed', 'cancelled'].includes(j.status) || (j.status === 'succeeded' && !j.html_path),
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
          jobs.map((j) =>
            ['succeeded', 'failed', 'cancelled'].includes(j.status) && !(j.status === 'succeeded' && !j.html_path)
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
    if (!state.connected || !auxJobs.some((j) => !isTerm(j.status) || !j.details_loaded)) return;
    let alive = true;
    let pending = false;
    const timer = setInterval(async () => {
      if (pending) return;
      pending = true;
      try {
        const next = await Promise.all(
          auxJobs.map(async (j) =>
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

  const registerJob = async (id: string, type: AuxJob['type']) => {
    const job = await core.command<Omit<AuxJob, 'type'>>(type === 'archive' ? 'get_archive' : 'get_maintenance', {
      job_id: id,
    });
    setAuxJobs((old) => [...old.filter((j) => j.id !== id), { ...job, type }]);
  };

  return { jobs, setJobs, auxJobs, setAuxJobs, registerJob, maintenanceCallbackRef, exportPollError };
}
