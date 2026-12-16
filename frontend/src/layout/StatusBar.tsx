import { Icon } from '../ui/icons';
import type { ReactNode } from 'react';
import type { PageId } from '../constants';

export function StatusBar({
  statusDotTone,
  statusBarText,
  connected,
  saveDirectory,
  onOpenSaveDirectory,
  running,
  page,
  canStop,
  stopBusy,
  onRequestStop,
  jobsSlot,
}: {
  statusDotTone: 'online' | 'recording' | 'connecting' | 'offline';
  statusBarText: string;
  connected: boolean;
  saveDirectory?: string;
  onOpenSaveDirectory: () => void;
  running: boolean;
  page: PageId;
  canStop: boolean;
  stopBusy: boolean;
  onRequestStop: () => void;
  jobsSlot: ReactNode;
}) {
  return (
    <footer className="workstation-status">
      <span className="status-indicator">
        <span className={`status-dot status-dot-${statusDotTone}`} aria-hidden="true" />
        <span>{statusBarText}</span>
      </span>
      <button
        type="button"
        className="status-dir-button"
        disabled={!connected || !saveDirectory}
        title={saveDirectory || '本地数据目录尚未就绪'}
        onClick={onOpenSaveDirectory}
      >
        <Icon name="folder" />数据目录
      </button>
      {running && page !== 'prepare' && (
        <button type="button" aria-busy={stopBusy} onClick={onRequestStop} disabled={!canStop || stopBusy}>
          <Icon name="stop" />结束并保存
        </button>
      )}
      <div className="status-jobs-slot">{jobsSlot}</div>
    </footer>
  );
}
