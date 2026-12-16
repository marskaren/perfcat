import { useEffect, useMemo, useRef, useState } from 'react';
import type { MutableRefObject } from 'react';
import { errorText } from '../bridge';
import type { CoreBridge } from '../bridge';
import type { AppInfo, Device, ProcessCandidate, Snapshot } from '../protocol';
import { preference, savePreference } from '../workspace-model';
import type { PageId } from '../constants';

export function useDeviceTarget({
  core,
  connected,
  running,
  pendingStart,
  pageRef,
  setScopeError,
}: {
  core: CoreBridge;
  connected: boolean;
  running: boolean;
  pendingStart: string | null;
  pageRef: MutableRefObject<PageId>;
  setScopeError: (scope: PageId, message: string | null) => void;
}) {
  const [devices, setDevices] = useState<Device[]>([]);
  const [serial, setSerial] = useState('');
  const [apps, setApps] = useState<AppInfo[]>([]);
  const [packageName, setPackageName] = useState('');
  const [foregroundApps, setForegroundApps] = useState<string[]>([]);
  const [recentTargets, setRecentTargets] = useState<{ serial: string; package: string }[]>(() =>
    preference('recent-targets', []),
  );
  const [includeSystem, setIncludeSystem] = useState(false);
  const [processChoice, setProcessChoice] = useState<{ serial: string; pkg: string; pid: string }>();
  const [processCandidates, setProcessCandidates] = useState<ProcessCandidate[]>([]);
  const [recheckingTarget, setRecheckingTarget] = useState(false);
  const [retryPreparation, setRetryPreparation] = useState(0);
  const [lastDevicesCheck, setLastDevicesCheck] = useState<{
    at: string;
    total: number;
    online: number;
    error: string | null;
  } | null>(null);

  const wasRunning = useRef(running);
  useEffect(() => {
    if (wasRunning.current && !running && core.getState().snapshot?.lifecycle !== 'ended')
      setRetryPreparation(n => n + 1);
    wasRunning.current = running;
  }, [running, core]);

  const selectedPid =
    processChoice?.serial === serial && processChoice.pkg === packageName ? processChoice.pid : undefined;

  const {snapshot} = core.getState();
  const [confirmation, setConfirmation] = useState<string>();
  function identity(s: Snapshot | null) {
    const t = s?.target;
    if (
      !s ||
      !t ||
      t.package !== packageName ||
      t.serial !== serial ||
      (selectedPid && String(t.pid) !== selectedPid)
    )
      return;
    return JSON.stringify([
      s.core_instance_id,
      s.target_generation,
      t.serial,
      t.package,
      t.pid,
      t.process_start_ticks,
      t.boot_id,
    ]);
  }
  function confirm() {
    const id = identity(core.getState().snapshot);
    setConfirmation(id);
    return !!id;
  }
  const confirmed = !!confirmation && confirmation === identity(snapshot) && connected;
  const expectedTarget =
    confirmed && snapshot?.target
      ? {
          serial,
          package: packageName,
          pid: snapshot.target.pid,
          process_start_ticks: snapshot.target.process_start_ticks,
          boot_id: snapshot.target.boot_id,
        }
      : undefined;

  const selectionGeneration = useRef(0);
  const previousSerial = useRef('');
  const preferredApp = useRef<{ serial: string; pkg: string } | undefined>(undefined);
  const [wirelessRevision, setWirelessRevision] = useState(0);
  const dismissedPrepareError = useRef<string | null>(null);
  const preparationRef = useRef({ running, pendingStart });
  preparationRef.current = { running, pendingStart };

  const allDevices = useMemo(
    () => devices.flatMap(d => (d.transports && d.transports.length > 0 ? d.transports : [d])),
    [devices],
  );
  const selectedDevice = useMemo(
    () => devices.find(d => d.serial === serial) ?? allDevices.find(d => d.serial === serial),
    [devices, allDevices, serial],
  );
  const deviceOnline = connected && selectedDevice?.state === 'device';
  const hasUnauthorizedDevice = allDevices.some(d => d.state === 'unauthorized');
  const hasOfflineDevice = allDevices.some(d => d.state === 'offline');

  useEffect(() => {
    dismissedPrepareError.current = null;
  }, [serial, packageName, deviceOnline, includeSystem, retryPreparation, selectedPid]);

  useEffect(() => {
    if (!connected || running) return;
    let live = true;
    let pending = false;
    const update = async () => {
      if (pending) return;
      pending = true;
      try {
        const result = await core.command<{ devices: Device[] }>('list_devices');
        if (live) {
          setDevices(result.devices);
          const onlineDevices = result.devices.filter(d => d.state === 'device');
          setLastDevicesCheck({
            at: new Date().toLocaleTimeString('zh-CN', { hour12: false }),
            total: result.devices.length,
            online: onlineDevices.length,
            error: null,
          });
          setSerial(current => {
            if (current) return current;
            if (onlineDevices.length === 1) {
              const sole = onlineDevices[0];
              return sole.transports && sole.transports.length > 0
                ? (sole.transports.find(t => t.state === 'device')?.serial ?? sole.serial)
                : sole.serial;
            }
            return '';
          });
        }
      } catch (e) {
        if (live) {
          setLastDevicesCheck({
            at: new Date().toLocaleTimeString('zh-CN', { hour12: false }),
            total: 0,
            online: 0,
            error: errorText(e),
          });
        }
        /* Host status owns connection errors; polling never fakes device success. */
      } finally {
        pending = false;
      }
    };
    void update();
    const timer = setInterval(() => void update(), 3000);
    return () => {
      live = false;
      clearInterval(timer);
    };
  }, [core, connected, running, wirelessRevision]);

  function selectWirelessTransport(next: string, fromUsb?: string) {
    // Invalidate any older device poll and enumerate the new transport now.
    setWirelessRevision(n => n + 1);
    if (next === serial) {
      // Keep the current selection usable while the list is refreshed.
      setRetryPreparation(n => n + 1);
      return;
    }
    ++selectionGeneration.current;
    preferredApp.current = fromUsb === serial && packageName
      ? { serial: next, pkg: packageName } : undefined;
    setProcessChoice(undefined);
    setProcessCandidates([]);
    setPackageName('');
    setApps([]);
    setSerial(next);
  }

  useEffect(() => {
    if (!serial || !connected || !deviceOnline) return;
    let live = true;
    let pending = false;
    let complete = false;
    if (previousSerial.current !== serial) {
      previousSerial.current = serial;
      if (preferredApp.current?.serial !== serial) preferredApp.current = undefined;
      setApps([]);
      setPackageName('');
    }
    const update = async (isRetry: boolean) => {
      if (!live || pending || complete || preparationRef.current.running || preparationRef.current.pendingStart)
        return;
      if (isRetry && pageRef.current !== 'prepare') return;
      pending = true;
      try {
        const result = await core.command<{
          apps: AppInfo[];
          foreground_package: string;
          foreground_packages?: string[];
        }>('list_apps', { serial, ...(includeSystem ? { include_system: true } : {}) });
        if (live) {
          setForegroundApps(result.foreground_packages ?? [result.foreground_package]);
          setApps(result.apps);
          const preferred = preferredApp.current?.serial === serial ? preferredApp.current.pkg : '';
          preferredApp.current = undefined;
          setPackageName(current => {
            const candidates = [current, preferred, result.foreground_package];
            return candidates.find(pkg => pkg && result.apps.some(a => a.package === pkg)) ?? '';
          });
          complete = true;
          dismissedPrepareError.current = null;
          setScopeError('prepare', null);
        }
      } catch (e) {
        if (live) {
          const msg = errorText(e);
          if (dismissedPrepareError.current !== msg) setScopeError('prepare', msg);
        }
      } finally {
        pending = false;
      }
    };
    void update(false);
    const timer = setInterval(() => void update(true), 3000);
    return () => {
      live = false;
      clearInterval(timer);
    };
  }, [serial, deviceOnline, core, connected, retryPreparation, includeSystem, setScopeError, pageRef]);

  useEffect(() => {
    setConfirmation(undefined);
    setProcessCandidates([]);
    if (!serial || !packageName || !connected || !deviceOnline) return;
    const generation = ++selectionGeneration.current;
    let live = true;
    let pending = false;
    let complete = false;
    const update = async (isRetry: boolean) => {
      if (!live || pending || complete || preparationRef.current.running || preparationRef.current.pendingStart)
        return;
      if (isRetry && pageRef.current !== 'prepare') return;
      pending = true;
      setRecheckingTarget(true);
      try {
        await core.command('select_target', {
          serial,
          package: packageName,
          ...(selectedPid ? { pid: selectedPid } : {}),
        });
        if (live && selectionGeneration.current === generation && !preparationRef.current.running) {
          complete = confirm();
          if (!complete) return;
          dismissedPrepareError.current = null;
          setScopeError('prepare', null);
        }
      } catch (e) {
        if (live && generation === selectionGeneration.current) {
          const msg = errorText(e);
          if (dismissedPrepareError.current !== msg) setScopeError('prepare', msg);
          const failure = e as { code?: string; candidates?: ProcessCandidate[] };
          if (failure?.code === 'ambiguous_process' && failure.candidates) {
            setProcessCandidates(failure.candidates);
            complete = true;
          }
        }
      } finally {
        pending = false;
        if (live) setRecheckingTarget(false);
      }
    };
    void update(false);
    const timer = setInterval(() => void update(true), 3000);
    return () => {
      live = false;
      setRecheckingTarget(false);
      clearInterval(timer);
    };
  }, [
    snapshot?.core_instance_id,
    processChoice,
    selectedPid,
    serial,
    packageName,
    deviceOnline,
    core,
    connected,
    retryPreparation,
    setScopeError,
    pageRef,
  ]);

  const recordRecentTarget = (targetSerial: string, targetPkg: string) => {
    setRecentTargets(old => {
      const next = [
        { serial: targetSerial, package: targetPkg },
        ...old.filter(t => t.serial !== targetSerial || t.package !== targetPkg),
      ].slice(0, 8);
      savePreference('recent-targets', next);
      return next;
    });
  };

  return {
    devices,
    setDevices,
    allDevices,
    serial,
    setSerial,
    selectWirelessTransport,
    selectedDevice,
    deviceOnline,
    hasUnauthorizedDevice,
    hasOfflineDevice,
    apps,
    setApps,
    packageName,
    setPackageName,
    foregroundApps,
    recentTargets,
    recordRecentTarget,confirmed,confirm,expectedTarget,
    includeSystem,
    setIncludeSystem,
    processChoice,
    setProcessChoice,
    processCandidates,
    setProcessCandidates,
    recheckingTarget,
    lastDevicesCheck,
    refreshDevicesNow: async () => {
      try {
        const result = await core.command<{ devices: Device[] }>('list_devices');
        setDevices(result.devices);
        const onlineDevices = result.devices.filter(d => d.state === 'device');
        setLastDevicesCheck({
          at: new Date().toLocaleTimeString('zh-CN', { hour12: false }),
          total: result.devices.length,
          online: onlineDevices.length,
          error: null,
        });
      } catch (e) {
        setLastDevicesCheck({
          at: new Date().toLocaleTimeString('zh-CN', { hour12: false }),
          total: 0,
          online: 0,
          error: errorText(e),
        });
      }
    },
    retryPreparation,
    setRetryPreparation,
    selectionGeneration,
    dismissedPrepareError,
  };
}
