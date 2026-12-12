import validate from './generated/protocol-validator.js';
import type {FrameTailEvidence} from './FrameTail';

export const protocolVersion = 1 as const;
export type MetricId = string;
export interface StartOperation {startup_mode?:"available"|"strict";start_operation_id:string;session_id:string|null;status:"accepted"|"preparing"|"started"|"cancelling"|"cancelled"|"failed"|"timed_out";phase:string;elapsed_ms:number;ready_metrics:string[];pending_metrics:string[];requested_metrics:string[];reason?:string}
export interface Capability { state?:"unknown"|"checking"|"supported"|"unsupported"|"transient_error"; id: MetricId; name: string; unit: string; available: boolean; reason: string; reason_code?: string; source: string; period_ms: number }
export interface FrameTarget {mode:'automatic'|'manual';selected_layer:string;active_layer:string;reason:string;candidates:{layer_name:string;layer_id:string;eligible:boolean;owner_verified:boolean;visible:boolean;reason:string;reason_code:string;adapter:string;owner_evidence:string}[]}
export interface Target { serial: string; package: string; version_name: string | null; version_code: string | null; pid: number | string | null; process_start_ticks: string | null; boot_id: string | null; uid: number | string | null; model: string | null; android_version: string | null; abi: string | null }
export interface MetricDetail { id?: string; label: string; value: number|string|null; unit: string; health?:string; reason?:string; numeric?:boolean; observation_host_lower_ns?:string; observation_host_upper_ns?:string }
export interface Metric { event_count?:number|null; observed_total?:number|null;coverage?:number|null;unknown_time_ns?:string;supply_excluded_time_ns?:string;display_basis?:string;complete?:boolean; algorithm_version?:string; scene_note?:string; display_status?:string; window_complete?:boolean; window_start_device_ns?:string|null; window_end_device_ns?:string|null; value: number|string|null; unit: string; health: string; reason: string; source: string; label?:string; numeric?:boolean; device_timestamp_ns?: string; source_sequence?:string; observation_host_lower_ns?:string; observation_host_upper_ns?:string; fresh_observation?:boolean; late_observation?:boolean; details?: MetricDetail[] }

export interface Session { sample_period_ms?:number; target_fps?:number|null;update_expectation?:string; capture_metrics?:string[];unavailable_metrics?:{id:string;name:string;reason:string;unit?:string}[];startup_mode?:"available"|"strict";metric_first_observation_host_ns?:Record<string,string>; prep_frame_verified_host_ns?:string; first_formal_fps_host_ns?:string; core_accepted_to_prep_frame_verified_ms?:number; core_accepted_to_first_formal_fps_ms?:number; core_recording_to_first_formal_fps_ms?:number; label_count?:number;current_label?:Marker; startup?:{phase:string;elapsed_ms:number;ready_metrics:string[];pending_metrics:string[]}; startup_policy?:string; measurement_started?:boolean; preparation_duration_ns?:string; preparation_sample_count?:number; created_at_utc?:string;attachment_config?:{screenshots:string;logs:string;screenshot_period_seconds:number}; id: string; name: string; start_operation_id: string; selected_metrics: MetricId[]; requested_start_host_ns: string; actual_start_host_ns: string | null; stop_reason: string | null; elapsed_ms: number; unobservable_remaining_ms: number | null; sealed_data_revision: string; analysis_revision: string; metadata_revision: string; data_path: string }
export interface Snapshot {
  start_operation?:StartOperation|null;
  core_instance_id: string; control_revision: string; event_sequence: string; target_generation: string;
  lifecycle: 'idle' | 'starting' | 'recording' | 'stopping' | 'saving' | 'ended';
  persistence: string; settlement: string; integrity: string; cleanup: string; device_state: string;
  target: Target | null; session: Session | null; capabilities: Capability[]; metrics: Record<string, Metric>;
  allowed_actions: Record<string, { enabled: boolean; reason: string }>;
  save_directory?:string;
  frame_target?:FrameTarget;
  history: RecordInfo[]; diagnostics: unknown[]; export_jobs: ExportJob[];
  archive_jobs?: {id:string;status:string;kind?:string;progress?:number;error?:string;local_record_id?:string;final_path?:string}[];
  maintenance_jobs?: {id:string;status:string;kind?:string;progress?:number;error?:string}[];
}
export interface Device { transports?:Device[]; serial: string; state: string; model: string; transport_id?: string }
export interface AppInfo { package: string; name: string; version_name?: string; version_code?: string }
export interface RecordInfo extends Omit<Session, 'elapsed_ms' | 'unobservable_remaining_ms'> { last_frame_source?:{source:string;adapter:string;layer_name:string;layer_id:string;owner_evidence:string}; statistics_thresholds?:{fps_low:number}; target: Target; lifecycle: string; persistence: string; settlement: string; integrity: string; end_host_ns: string; sample_count: number; right_censored_frame_event?:FrameTailEvidence|null; notes?:string; tags?:string[] }
export interface Sample { sequence: string; device_timestamp_ns: string; host_timestamp_ns: string; metrics: Record<string, Metric> }
export interface Summary { presentation_delay_ms?:number; confirmed_through_ms?:number; threshold_results?:{rule:{metric_id:string;statistic:string;limit:number;unit:string};value:number|null;status:string;reason:string}[]; metrics: Record<string, { reason?:string; observed_total?:number|null;total?:number|null;mean_power_mw?:number|null;mean_current_ma?:number|null;scope?:string;complete?:boolean;methods?:string[];resolution_limited?:boolean;supply_excluded_time_ns?:string;display_basis?:string; one_percent_low_small_sample?:boolean; one_percent_low_fps?:number|null; parent_metric_id?:string; label?:string; numeric?:boolean; last?:number|string|null; health?:string; mean: number | null; min: number | null; max: number | null; count: number; unit: string; p95_ms?:number|null; p99_ms?:number|null; long_count?:number|null; long_ratio?:number|null; slow_count?:number|null; slow_ratio?:number|null; jank_count?:number|null; jank_ratio?:number|null; classification_coverage?:number|null; event_count?:number|null; event_ratio?:number|null; event_rate_per_10min?:number|null; eligible_interval_count?:number; valid_interval_count?:number; evaluation_coverage?:number|null; evaluated_time_ns?:string; algorithm_version?:string; coverage?:number|null; small_sample?:boolean; quality?:Record<string,unknown>; applicable_time_ns?:string; effective_time_ns?:string; not_applicable_time_ns?:string; unknown_time_ns?:string; unknown_loss?:boolean; clock_mapping_valid?:boolean; details?:Metric['details'] }>; sample_count: number; duration_ms: number; selected_metrics: string[] }
export interface Marker { color?:string;ordinal?:number;active?:boolean;end_host_ns?:string; interval?:{from_ms:number;to_ms:number}; kind?: string; id?: string; marker_id?: string; name: string; note: string; host_time_ns?: string; host_timestamp_ns?: string }
export interface RecordDetail { record: RecordInfo; samples: Sample[]; markers: Marker[]; summary: Summary; total_samples: number; next_offset?: number }
export interface Comparison { statistic?:string; threshold_result?:{status:string}|null;metric_id: string; name: string; unit: string; a: number | null; b: number | null; delta: number | null; relative_delta?:number|null; level: string; reason: string }
export interface ExportJob { id: string; status: string; record_id: string; output_dir: string; display_dir?: string; published_dir?: string; html_path?: string; xlsx_path?: string; error?: string; progress: number }
export interface Command { type: 'command'; protocol_version: 1; core_instance_id: string; command_id: string; session_id: string | null; expected_control_revision: string; target_generation: string; name: string; payload: Record<string, unknown>; start_operation_id?: string }
export interface Response<T = Record<string, unknown>> { type: 'response'; protocol_version: 1; core_instance_id: string; command_id: string; ok: boolean; result?: T; error?: { code: string; message: string; candidates?:ProcessCandidate[] }; snapshot?: Snapshot }
export interface ProcessCandidate { boot_id?:string; process_start_ticks?:string; pid:string; uid:string; user_id:number; cmdline:string; start_ticks:string }
export interface CoreEvent { coalesced?:boolean; type: 'event'; protocol_version: 1; core_instance_id: string; session_id: string | null; control_revision: string; event_sequence: string; event_name: 'snapshot'; snapshot: Snapshot }
export interface HostStatus { phase: string; reason: string | null; core_instance_id: string | null; restart_count: number }

export function validateEnvelope(value: unknown): void {
  if (!validate(value)) throw new Error('组件协议不兼容，请修复安装。' + (validate.errors??[]).map(e=>`${e.instancePath} ${e.message}`).join('; '));
}
const decimal = /^(0|[1-9][0-9]*)$/;
export function isSnapshot(value: unknown): value is Snapshot {
  if (!value || typeof value !== 'object') return false;
  const x = value as Partial<Snapshot>;
  return typeof x.core_instance_id === 'string' && !!x.core_instance_id &&
    [x.control_revision, x.event_sequence, x.target_generation].every(v => typeof v === 'string' && decimal.test(v)) &&
    ['idle','starting','recording','stopping','saving','ended'].includes(x.lifecycle ?? '') &&
    typeof x.persistence === 'string' && Array.isArray(x.capabilities) && !!x.allowed_actions &&
    typeof x.allowed_actions === 'object' && !!x.metrics && typeof x.metrics === 'object' &&
    (x.session === null || (!!x.session && typeof x.session.id === 'string' && Array.isArray(x.session.selected_metrics)));
}
export const active = (s: Snapshot | null) => !!s && ['starting', 'recording', 'stopping', 'saving'].includes(s.lifecycle);
export function relativeMilliseconds(timestamp: string, origin: string): number | null {
  if (!decimal.test(timestamp) || !decimal.test(origin)) return null;
  const delta = (BigInt(timestamp) - BigInt(origin)) / 1_000n;
  if (delta > BigInt(Number.MAX_SAFE_INTEGER) || delta < BigInt(Number.MIN_SAFE_INTEGER)) return null;
  return Number(delta) / 1_000;
}
