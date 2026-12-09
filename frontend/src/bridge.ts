import { invoke, isTauri } from '@tauri-apps/api/core';
import { listen } from '@tauri-apps/api/event';
import { isSnapshot, validateEnvelope } from './protocol';
import type { Command, CoreEvent, HostStatus, Response, Snapshot } from './protocol';
import type {StartTiming} from './start-timing';

export interface Transport {
  invoke<T>(name: string, args?: Record<string, unknown>): Promise<T>;
  listen<T>(name: string, callback: (payload: T) => void): Promise<() => void>;
}
const native: Transport = {
  invoke,
  listen: async (name, callback) => listen(name, event => callback(event.payload as never)),
};
export interface AdbStatus {
  path: string | null;
  version: string | null;
  ok: boolean;
  error: string | null;
}
export interface DiagnosticsBundleResult {
  zip_path: string;
  directory: string;
  files: string[];
}
export interface BridgeState { snapshot: Snapshot | null; host: HostStatus; error: string | null; connected: boolean; closeRequested: boolean }
export class CoreBridge {
  private state: BridgeState = { snapshot: null, host: { phase: 'connecting', reason: null, core_instance_id: null, restart_count: 0 }, error: null, connected: false, closeRequested: false };
  private listeners = new Set<() => void>();
  private retiredInstances = new Set<string>();
  private unlisteners: (() => void)[] = [];
  private startPromise?: Promise<void>;
  private initialized=false;
  private refreshing?: Promise<void>;
  constructor(private transport: Transport = native, private available = isTauri()) {}
  getState = () => this.state;
  subscribe = (listener: () => void) => { this.listeners.add(listener); return () => this.listeners.delete(listener); };
  private update(patch: Partial<BridgeState>) { this.state = { ...this.state, ...patch }; this.listeners.forEach(fn => fn()); }
  clearError() { this.update({ error: null }); }
  continueWorking() { this.update({ closeRequested: false }); }
  async chooseDirectory() { return this.transport.invoke<string | null>('select_directory'); }
  async chooseArchive() { return this.transport.invoke<string | null>('select_archive_file'); }
  async openExport(jobId:string,kind:'html'|'excel'|'directory'){await this.transport.invoke('open_export',{jobId,kind});}
  async openSaveDirectory(){await this.transport.invoke('open_save_directory');}
  async restartCore(){await this.transport.invoke('restart_core');}
  async adbStatus(){return this.transport.invoke<AdbStatus>('adb_status');}
  async exportDiagnosticsBundle(){return this.transport.invoke<DiagnosticsBundleResult>('export_diagnostics_bundle');}
  async openDiagnosticsDirectory(){await this.transport.invoke('open_diagnostics_directory');}
  async readScreenshot(recordId:string,attachmentId:string){return this.transport.invoke<string>('read_screenshot',{recordId,attachmentId});}
  async requestExit() { await this.transport.invoke('request_exit'); }
  async recordStartTiming(timing:StartTiming) { await this.transport.invoke('record_start_timing',{timing}); }
  private accept(snapshot: unknown, allowInstanceChange = false) {
    if (!isSnapshot(snapshot)) throw new Error('收到无效状态，请修复组件安装。');
    const previous = this.state.snapshot;
    if (this.retiredInstances.has(snapshot.core_instance_id)) return;
    if (previous?.core_instance_id !== snapshot.core_instance_id && previous) {
      if (!allowInstanceChange) return;
      this.retiredInstances.add(previous.core_instance_id);
      if (this.retiredInstances.size > 32) this.retiredInstances.delete(this.retiredInstances.values().next().value!);
    }
    if (previous?.core_instance_id === snapshot.core_instance_id && (BigInt(snapshot.event_sequence) < BigInt(previous.event_sequence) || BigInt(snapshot.control_revision) < BigInt(previous.control_revision))) return;
    this.update({ snapshot, connected: true, error: null });
  }
  async start() {
    if(this.initialized)return this.refresh();
    if (this.startPromise) return this.startPromise;
    this.startPromise = this.initialize();
    try {await this.startPromise;} finally {this.startPromise=undefined;}
  }
  private async initialize() {
    if (!this.available) {
      this.update({ host: { ...this.state.host, phase: 'unavailable', reason: '请使用 PerfCat 桌面程序连接手机。浏览器预览不会启动采集。' } });
      return;
    }
    try {
      this.unlisteners.push(await this.transport.listen<CoreEvent>('core://event', event => {
        try {
          validateEnvelope(event);
          const old = this.state.snapshot;
          if (event.snapshot.core_instance_id !== event.core_instance_id || event.snapshot.event_sequence !== event.event_sequence || event.snapshot.control_revision !== event.control_revision ||
              (old?.core_instance_id === event.core_instance_id && BigInt(event.event_sequence) > BigInt(old.event_sequence) && BigInt(event.control_revision) < BigInt(old.control_revision))) {
            void this.refresh();
            return;
          }
          if (this.retiredInstances.has(event.core_instance_id)) return;
          this.accept(event.snapshot, true);
          if (old && old.core_instance_id !== event.core_instance_id) void this.refresh();
        } catch (e) { this.update({ connected: false, error: errorText(e) }); void this.refresh(); }
      }));
      this.unlisteners.push(await this.transport.listen<HostStatus>('host://status', status => {
        this.update({ host: status, connected: ['ready', 'running', 'available'].includes(status.phase) && !!this.state.snapshot });
        if (['ready','running','available'].includes(status.phase)) void this.refresh();
      }));
      this.unlisteners.push(await this.transport.listen<{request_id?:string}>('host://close-requested', payload => {
        this.update({ closeRequested: true });
        if (payload?.request_id) void this.transport.invoke('close_dialog_ack',{requestId:payload.request_id}).catch(e=>this.update({error:errorText(e)}));
      }));
      this.unlisteners.push(await this.transport.listen<{message:string}>('host://exit-failed', failure => this.update({ error:failure.message, closeRequested:true })));
      this.initialized=true;
      const host = await this.transport.invoke<HostStatus>('host_status');
      this.update({ host });
      await this.refresh();
    } catch (e) { this.update({ connected: false, error: errorText(e) });if(!this.initialized){for(const unlisten of this.unlisteners)unlisten();this.unlisteners=[];} }
  }
  refresh() {
    if (this.refreshing) return this.refreshing;
    this.refreshing = (async () => {
      try {
        const result = await this.transport.invoke<{snapshot: Snapshot; event_sequence: string}>('subscribe_snapshot');
        this.accept(result.snapshot, true);
      } catch (e) { this.update({ connected: false, error: errorText(e) }); }
      finally { this.refreshing = undefined; }
    })();
    return this.refreshing;
  }
  async command<T = Record<string, unknown>>(name: string, payload: Record<string, unknown> = {}, options: { commandId?: string; sessionId?: string | null; startOperationId?: string } = {}): Promise<T> {
    const snapshot = this.state.snapshot;
    if (!snapshot || !this.state.connected) throw new Error('采集服务未连接，请等待恢复后重试。');
    const command: Command = {
      type: 'command', protocol_version: 1, core_instance_id: snapshot.core_instance_id,
      command_id: options.commandId ?? crypto.randomUUID(), session_id: options.sessionId === undefined ? snapshot.session?.id ?? null : options.sessionId,
      expected_control_revision: snapshot.control_revision, target_generation: snapshot.target_generation, name, payload,
      ...(options.startOperationId ? { start_operation_id: options.startOperationId } : {}),
    };
    validateEnvelope(command);
    const response = await this.transport.invoke<Response<T>>('core_command', { command });
    validateEnvelope(response);
    if (response.command_id !== command.command_id || response.core_instance_id !== command.core_instance_id) {
      await this.refresh();
      throw new Error('采集服务已变化，请确认当前状态后重试。');
    }
    if(response.snapshot)this.accept(response.snapshot);
    else await this.refresh();
    if (!response.ok) throw Object.assign(new Error(response.error?.message ?? '操作未完成，请查看诊断信息。'),response.error);
    return response.result as T;
  }
  dispose() { this.unlisteners.forEach(fn => fn()); this.unlisteners = []; this.startPromise = undefined; }
}
export const errorText = (error: unknown) => error instanceof Error ? error.message : String(error);
export const bridge = new CoreBridge();
