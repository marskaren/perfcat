# Perfcat control protocol v1

## Start operation extension (2026-11-13)

`start` accepts one operation before device work. `snapshot.start_operation`
contains operation ID, frozen requested metrics, target generation, mode,
accepted/deadline times, stage, elapsed time, sources, ready/pending metrics and
cost counters. Its session ID is null until a source can create a record.
The deadline is accepted time + 15 seconds across identity, deployment, probe,
clock and baselines. Replaying the operation ID returns its current result.
Cancellation before a session creates no measurement record. Cancellation after
the first committed qualified observation is an ordinary stop with its original
measurement origin. Target/window/connection changes and conflicting maintenance
are blocked during sessionless preparation. Host exit sends stop and waits for
bounded cleanup. A Core restart marks unfinished operations interrupted and does
not resume them.

Capability states are unknown/checking/supported/unsupported/transient_error.
Only fresh positive evidence is cached for up to 60 seconds with hardware, boot,
package version, PID/start ticks/UID, helper hash and window identity. Dynamic
identity is checked on every start. Available mode admits healthy resource groups
independently and retains late/missing prefixes. Strict mode requires all selected
metrics. A source failure does not reset healthy sources; component, target and
storage failures retain their global boundary. See [STARTUP.md](../core/STARTUP.md).

The component contract is `perfcat-start-operation-v5`; the JSON IPC envelope
stays version 1. Runtime helper Hello must use wire v5. Legacy record decoding is
unchanged. No database schema migration or historical reanalysis is performed.

## Wi-Fi and battery extension (2026-11-12)

`discover_wireless_devices`, `pair_device`, `connect_device`, `disconnect_device`,
`enable_wireless_tcp`, `battery_api_status`, `install_battery_api` accept an
`operation_id` (1..80 characters), require the current control revision and are
only available outside collection/probing/another connection operation.
`cancel_wireless` accepts that operation ID. Pairing takes `endpoint` plus a
six-digit `pairing_code`; manual connect/disconnect take `endpoint`; TCP bootstrap and
API operations take `serial`. TCP bootstrap additionally accepts port 1..65535.
Endpoint syntax is host:port or [IPv6]:port. Pairing and connection are separate.
Pairing code is never included in pending response metadata or stored settings.

`discover_wireless_devices` is read-only. It returns `services`, `manual_available`
and `mdns_status` (available, empty, unavailable or unknown). Each service has
`name`, `endpoint`, `pairing` and `source`. Online transports (`connected`, with
`serial`) precede USB-derived addresses (`usb`, with `usb_serial`) and `mdns`.
An online service-name transport may have an empty endpoint. Pairing addresses
stay separate from connection addresses.

`connect_device` accepts exactly one of `endpoint`, `connected_serial` or
`usb_serial`. The second form revalidates an existing Wi-Fi transport. The
third requires the specified authorized USB device. It reuses a verified
Wi-Fi transport or reads a fresh Wi-Fi address and wireless debugging TLS
port from USB and connects to it. Both hardware serial and boot ID must
match before switching. It never enables legacy TCP, pairs a device, restarts
ADB or drops an existing connection. A successful response includes
`connected`, `serial`, `identity` and `reused`.

`list_devices` returns one logical group per verified boot/hardware identity,
with explicit `transports` choices; uncertain identities are never merged.
New selected metrics: battery_current (mA), battery_voltage (V), battery_power
(mW), battery_charge (mAh), battery_energy (mWh), and thermal (sensor group).
Power is whole-device battery-side, signed positive for discharge. Cumulative
values use only verified unplugged intervals, not an instantaneous-value mean.
Summary `observed_total`, `mean_power_mw`/`mean_current_ma`, effective/unknown/
supply-excluded times, methods, sources and complete are authored by Core.
Missing fields in older records remain missing. See
`docs/acceptance/wifi_temperature_power/IMPLEMENTATION.md` for exact source and
interval policy. The runtime component contract is `perfcat-start-operation-v5`.

Every message is a 4-byte unsigned little-endian UTF-8 byte length followed by one JSON object. Length must be 1..1048576. Protocol stdout never contains logs. Timestamps, sequences, revisions, cumulative counters, and generations are unsigned decimal strings. Protocol version is the integer `1`.

Core arguments: `perfcat-core --data-dir PATH [--adb PATH] [--helper PATH]`. Core writes `hello` once, then handles commands serially. Logs go to stderr. Core is the only owner of session state.

## Envelopes

```json
{"type":"hello","protocol_version":1,"core_instance_id":"...","snapshot":{}}
```

```json
{"type":"command","protocol_version":1,"core_instance_id":"...","command_id":"uuid","session_id":null,"expected_control_revision":"0","target_generation":"0","name":"list_devices","payload":{}}
```

`start` and `cancel_start` additionally require a `start_operation_id` string. Successful replies contain the latest snapshot. Error replies may omit snapshot (notably the oversize-response safety fallback); request `subscribe_snapshot` to refresh. Read-only and termination commands do not fail due to a stale control revision; mutating prepare/start commands do.

```json
{"type":"response","protocol_version":1,"core_instance_id":"...","command_id":"uuid","ok":true,"result":{},"snapshot":{}}
{"type":"response","protocol_version":1,"core_instance_id":"...","command_id":"uuid","ok":false,"error":{"code":"...","message":"中文可操作原因"},"snapshot":{}}
{"type":"event","protocol_version":1,"core_instance_id":"...","session_id":null,"control_revision":"0","event_sequence":"1","event_name":"snapshot","snapshot":{}}
```

`subscribe_snapshot` atomically returns snapshot/event_sequence. UI ignores older events, and requests subscribe_snapshot again after a gap. A host heartbeat uses `heartbeat` through this same serial command queue; response proves coordinator progress.

## Snapshot

```json
{"core_instance_id":"...","control_revision":"0","event_sequence":"0","target_generation":"0","lifecycle":"idle","persistence":"none","settlement":"none","integrity":"unknown","cleanup":"not_required","device_state":"disconnected","target":null,"session":null,"capabilities":[],"metrics":{},"allowed_actions":{"start":{"enabled":false,"reason":"请选择设备和应用"},"cancel_start":{"enabled":false,"reason":"没有启动操作"},"stop":{"enabled":false,"reason":"没有活动测试"}},"history":[],"diagnostics":[],"export_jobs":[]}
```

`target` is `{serial,package,version_name,version_code,pid,process_start_ticks,boot_id,uid,model,android_version,abi}`. Unknown values are null/empty, never guessed. `session` is `{id,name,start_operation_id,selected_metrics,requested_start_host_ns,actual_start_host_ns,stop_reason,elapsed_ms,unobservable_remaining_ms,sealed_data_revision,analysis_revision,metadata_revision,data_path}`. lifecycle is `idle|starting|recording|stopping|saving|ended`. Persistence is `none|writing|committed|failed|recovered_partial`; ended does not imply saved. `metrics` values are objects `{value:null|number,unit,health,reason,source,device_timestamp_ns}`. Only selected metric numeric values appear.

`startup_policy=selected_sources_ready_v1` records keep `actual_start_host_ns=null` and `elapsed_ms=0` throughout `starting`. Snapshot `session.startup` supplies `phase`, preparation `elapsed_ms`, `ready_metrics`, and `pending_metrics`; the existing 15-second timeout and cancel action remain. All selected sources cross one shared measurement-start barrier. Preparation duration/raw context are retained separately. See [STARTUP.md](../core/STARTUP.md) for cancellation and export semantics.

`stop_policy=producer_drain_boundary_v1` freezes `end_host_ns` and elapsed time when stopping begins. `stop_drain` preserves per-producer completion receipts, stop-time clock evidence, the final raw watermark, and timeout/closure evidence. `received` means completion receipts were collected, not that coverage is complete. Terminal boundary reads do not extend the record range. See [STOPPING.md](../core/STOPPING.md).

## Commands and payloads

2026-11-03 UI扩展保持控制协议版本1，新增命令由同一schema约束；数据schema与`.aprof`容器版本独立。新增统计定义见[ANALYSIS_V2](../core/ANALYSIS_V2.md)。

| name | payload | result |
|---|---|---|
| heartbeat / ping | `{}` | `{host_time_ns}` |
| subscribe_snapshot | `{}` | `{snapshot,event_sequence}` |
| list_devices | `{}` | `{devices:[{serial,state,model,transport_id}]}` |
| list_apps | `{serial}` | `{apps:[{package,name,version_name,version_code}],foreground_package}` |
| select_target | `{serial,package}` | `{target}`; increments target_generation |
| probe | `{}` | `{capabilities:[{id,name,unit,available,reason,reason_code?,source,period_ms}],target}`; `reason_code` may be `"battery_helper_missing"` when power metrics require the optional battery helper APK |
| start | `{name,selected_metrics:[id],target_fps:null|number,update_expectation:"unknown"|"continuous"|"on_demand"}` | `startOperation` (session_id may be null); accepted != recording |
| cancel_start | `{}` + start_operation_id | original operation outcome; cannot stop another operation |
| stop | `{}` + session_id | current/original settlement |
| mark_scene | `{conditions?:{target_fps,update_expectation,graphics_preset}}` + session_id | `{marker_id,host_time_ns,marker}` after atomic Label/conditions commit; recording only, current time only, auto Label1…Label1000 and palette colors, 350ms duplicate-click guard |
| set_conditions | `{target_fps?,update_expectation?,graphics_preset?}` + session_id | new condition segment; unchanged values inherited |
| edit_scene | `{record_id,marker_id,expected_metadata_revision,name?,color?}` + session_id | `{metadata_revision}`; matching active recording only, trimmed nonempty name up to 50 Unicode code points and `#RRGGBB` color; durable metadata overlay preserves original time and conditions; historical/exported reports are read-only |
| list_history | `{offset:0,limit:50}` | `{records:[],total}` |
| read_record | `{record_id,offset:0,limit:200,interval?:{from_ms,to_ms}}` | `{record,samples,markers,summary,total_samples,next_offset,has_more,page_budget_bytes}` |
| compare_records | `{record_a,record_b,interval_a?:{from_ms,to_ms},interval_b?:{from_ms,to_ms},options?:{statistic,statistics?}}` | `{a,b,a_interval,b_interval,metrics,dictionary_version}`; per-metric comparison level/reasons |
| export_comparison | same comparison payload plus optional `output_dir`, `include_screenshots`, `include_device_logs` | `{job_id,job}`; both records, intervals and attachments frozen |
| export_report | `{record_id,output_dir?,interval?:{from_ms,to_ms},include_screenshots?,include_device_logs?}` | `{job_id,job}` |
| get_export | `{job_id}` | job state |
| cancel_export / retry_export | `{job_id}` | job state |
| edit_record_metadata | `{record_id,expected_metadata_revision,name?,notes?,tags?}` | `{record}`; revision increments, sealed data stays immutable |
| reanalyze_record | `{record_id,expected_analysis_revision,target_fps:null\|number,update_expectation,scene_occurrence_id?}` | `{record,summary}`; selected scene or whole-record analysis revision |
| export_archive | `{record_id,output_file?}` | `{job_id}`; default named subfolder under `reports`, file extension `.aprof` |
| import_archive | `{source_file,force_copy:false,recover_partial:false,expected_archive_sha256?}` | `{job_id}`; partial recovery requires prior matching failed preview and explicit hash |
| get_archive / cancel_archive / retry_archive | `{job_id}` | job state; successful import includes `record` and `published_dir` |
| move_record | `{record_id,destination_dir}` | `{job_id,job}` |
| delete_record | `{record_id,confirmed:true}` | `{job_id,job}`; deletes managed record only |
| get_maintenance | `{job_id}` | persistent move/delete state |
| retry_maintenance | `{job_id}` | `{job_id,job}`; rechecks ownership and commit phase |
| recover_record | `{record_id,destination_dir?}` | `{job_id,job}`; same local ID, new sealed revision, original retained |
| preserve_recovery | `{record_id}` | preserved failed record; releases new-session recovery gate |
| record_disk_usage | `{record_id}` | `{disk_bytes,file_count,retained_version_count,total_version_count,includes_external_exports:false}` |
| set_save_directory | `{path}` or `{reset_default:true}` | `{save_directory}`; applies to subsequent new records; `reset_default:true` clears custom setting and validates default directory |
| get_storage_status | `{}` | `{available_bytes,capacity_bytes}` decimal strings for current save directory; asynchronous |
| query_timeline | `{record_id,query_id,from_ms?,to_ms?,metric_ids?,max_points?,pixel_width?,expected_revisions?}` | `{series,gaps,events,collection_events,collection_events_truncated,actual_range,resolution_ms,query_id,source_revisions,max_points,statistics_source:false}` |
| query_range_summary | `{record_id,query_id,interval?:{from_ms,to_ms},expected_revisions?}` | `{summary,actual_interval,query_id,source_revisions}` from raw facts |
| cancel_query | `{query_id}` | `{cancelled:true}`; cooperative cancellation; UI also discards stale replies |
| capture_screenshot | `{}` + session_id | `{queued:true}` only in recording with screenshots enabled; pending capture ≤1 |
| list_attachments | `{record_id,offset?,limit?,kind?}` | manifest projection, files page≤50, `total,next_offset,counts,events,config,status`; pagination applies after optional kind filtering, counts cover all kinds |
| query_device_logs | `{record_id,cursor?,from_ms?,to_ms?,level?,tag?,query?}` | ≤200 `{id,at_ms,device_time,pid,level,tag,message,raw}` rows, `next_cursor,has_more,time_mapping` |
| get_attachment | `{record_id,attachment_id}` | verified owned local descriptor; canonical path and frozen SHA-256 checked |

`list_history` also accepts text `query` and `{filters:{integrity,date_from,date_to,tag}}`; dates use new records' `created_at_utc`. Old dates remain unknown. `start` accepts `{statistics_thresholds:{fps_low,rules},attachments:{screenshots:"off"|"manual"|"periodic",screenshot_period_seconds:2|5|10,logs:"off"|"target"|"device"}}`; defaults off/off, periods experimental pending per-device perturbation acceptance. Metrics/attachment config freeze into session. Off starts no attachment worker and creates no attachment directory. No pause-capture command was added.

Both exports accept `include_screenshots:false` and `include_device_logs:"none"|"selection"|"full"`; default carries no screenshot/log files. Excerpts cap200 rows and report truncation. Report snapshot freezes options, file checksums and excerpt. Wider device logs require explicit capture-mode selection.

Timeline: ≤8h, ≤16 series, ≤2000 points/series, ≤10000 total, ≤640KiB; extrema/null endpoints and continuity breaks retained. UI displays≤8 and queries only displayed series. Active queries freeze committed sequence/revisions in consistent read transactions. `timeline-index.sqlite` is a rebuildable sidecar, never a statistics input. Background jobs have coordinator pending cap4. Ended raw summaries use bounded8-entry cache; queries and attachment-list polling are excluded from command-reply retention.

Log association is **host receipt time, error unknown**; device monotonic text is preserved separately. Screenshot localization uses capture start/end host interval. Failure/permission/budget events never become zero metrics or crash diagnoses.

Native-only `open_export(jobId,kind=html|excel|directory)` and `read_screenshot(recordId,attachmentId)` accept managed IDs, never arbitrary web-page paths/commands. Opening resolves only successful published results; preview resolves Core ownership/checksum then validates PNG and32MiB limit. No shell text is executed.
| host_suspend / host_resume | `{}` | internal host lifecycle controls |
| shutdown | `{}` | accepted only if no active writer/collection; exits after reply |

Resource metric IDs: `system_cpu` (%), `app_cpu` (single-core equivalent %), `app_cpu_normalized` (%), `app_rss` (MiB), `app_pss` (MiB), `battery`, `cpu_frequency`, `system_network`. Last three are groups: `value:null`, `details:[{label,value:number|string|null,unit,health?,reason?}]`; summary scalar mean/min/max stay null. The system_network group retains every raw interface. Core derives system_network.download and system_network.upload from concurrent Wi-Fi, mobile and Ethernet interface rates before timeline sampling. Separate wifi_download, wifi_upload, mobile_download and mobile_upload children and per-interface rates are optional in the chart. Virtual interfaces and unknown links are excluded from totals. Missing or reset counters break the affected series. Low-frequency fields absent in a helper sample are not new failures. Current phone denies PSS, which stays unavailable.

`tool_jank` and `tool_big_jank` reuse the selected frame source independently of system classification. `algorithm_version=perfcat_presented_jank_v1`; complete 1-second rolling `value` is separate from cumulative `event_count`, E/V, `evaluation_coverage`, `evaluated_time_ns` and `event_rate_per_10min`. Unknown is null, never zero. History `raw.frames` stores nullable booleans, decimal-string epoch/previous-three sum, and finite status. New record data schema is 2; the IPC envelope remains version 1. Host hello and workers require component contract `perfcat-start-operation-v5`. See [JANK.md](../core/JANK.md) and [COLLECTION_V3.md](../core/COLLECTION_V3.md).

`fps`, `frame_interval`, `slow_frames`, `long_frames` require a successful current target frame probe. `long_frames` means a valid closed interval strictly over 100ms, independent of target FPS and update expectation; its summary contains `long_count`, `long_ratio`, `count`, and `mean:null`. It uses retained source timestamps/continuity even when unselected `interval_ns` is omitted. `system_jank` is explicitly unavailable without a platform classification source. The read-only SurfaceFlinger implementation remains experimental, not formal Android/API compatibility. Unavailable metrics never become zero or start silently.

Helper batches are sparse by due time. An absent resource TLV is not a new failed observation: battery-only batches do not modify CPU/RSS/network values or baselines. CPU and network rates carry their own `interval_start_host_ns`/`interval_end_host_ns`, so unrelated low-frequency observations cannot shorten a differential window.

`read_record` is asynchronous. Pages contain at most 200 rows, at most 384 KiB of row JSON, and at most approximately 512 KiB for the result. Use `next_offset`, not `offset+limit`. Summary always represents the full requested range, not the page or chart downsample. Invalid/nonfinite ranges or a single row/metadata exceeding the message budget return a controlled error. Scene markers are bounded to 1000; an oversized metadata/marker result is rejected rather than silently losing content.

Frame ranges use `raw.frames[].host_lower_ns/host_upper_ns` derived from bounded device-to-PC clock mapping. Include only `lower>=from && upper<to`; summary reports `uncertain_boundary_frames`. Legacy records without mappings reject subrange queries/exports. Original MONOTONIC `timestamp_ns` remains a decimal string. FPS summary has `effective_time_ns`, `applicable_time_ns`, `coverage`, and `clock_error_interval_ns`. Slow-frame summary has `slow_count`/`slow_ratio`, not a misleading mean.

Snapshot includes `export_jobs`, `archive_jobs`, `maintenance_jobs`, each a compact projection of all active jobs and at most 20 terminal jobs. Fields are `id,status,kind|type,record_id,progress,source_reference,cleanup_pending,error` when applicable. Full details remain available through `get_*`. Archive `published_pending_catalog` is not terminal: Core must commit history registration before acknowledging success. Maintenance `queued`, `queued_recovery`, and `running` block start/shutdown; terminal states are `succeeded`/`failed`. Shutdown also rejects pending read/statistics tasks and any active background job.

Snapshot also includes `save_directory`, `recovery_required` and per-selected-metric `metric_health`. Health expiry uses 3 periods; statistical instantaneous-value holding uses each observation's frozen `2*period+1s` TTL. Coverage uses the shared applicability policy and unknown intervals remain in the denominator. The metric's top-level quality fields mirror its nested `quality` object.

Report commands durably accept a `preparing` job before scanning the record. Acceptance freezes metadata/analysis/scene overlays, source revisions, intervals and both comparison records. `preparing -> queued -> running -> succeeded|failed|cancelled`; progress may wait for resources. Prepare checkpoints and SQLite progress check generation-specific cancellation and resource holds. Retrying an unfinished preparation preserves the original frozen input and increments its generation; old completion cannot revive a cancelled/retried job. Source maintenance remains blocked until the cancelled read thread releases its reference.

GUI export commands omit paths. The host passes `--reports-dir <host-executable-directory>/reports`; standalone Core defaults to its own executable directory, independently of process CWD and record storage. Each new report uses a bounded, Windows-safe test name, local export timestamp and unique job ID. Retry keeps the accepted directory; legacy `perfcat-<id>` jobs remain readable. `get_export` includes `folder_name`, `display_dir` (GUI-relative), and absolute owned paths used by the host. Archive defaults create a separate named folder containing `record.aprof`; `get_archive.display_path` provides its GUI-relative path. Explicit API output paths remain supported; relative overrides resolve against the reports root.

Report attachment defaults are `include_screenshots:true` and `include_device_logs:"full"`. Screenshots follow each record's report interval; full logs retain all captured device logs. `"selection"` exports at most 200 log rows with truncation status; `"none"` excludes logs. Missing capture creates no synthetic attachment. A/B exports freeze both sides and separate relative links under `screenshots/A|B` and `logs/A|B`. Report manifests and restart validation include all frozen attachments.

Open presentation gaps are retained as `raw.frame_events`; a session ending before another frame includes `record.right_censored_frame_event`. `unknown_no_new_presentation_evidence` means no successor proof, not an ANR or confirmed stall. It is excluded from closed-interval counts/percentiles.

No device or fixture results are represented as genuine phone data. Test fixtures are confined to test executables and cannot activate a production session.

The 2026-11-04 collection candidate adds versioned frame-time/epoch metadata and
keeps legacy records on their original projection path. See
[`core/COLLECTION_V3.md`](../core/COLLECTION_V3.md) for exact fields and incomplete
classification/snapshot/downgrade contracts. It is not the completed R01–R07
protocol and does not authorize a release claim.

Window selection (2026-11-05): snapshots expose `frame_target` with `mode`,
`selected_layer`, `active_layer`, `candidates` and `reason`. Each candidate retains
the exact `layer_name`, decimal `layer_id`, `eligible`, `owner_verified`, `visible`,
`adapter`, `owner_evidence` and rejection reason. Discovery never proves ownership.
Automatic mode succeeds only when exactly one candidate passes ownership, buffer,
instance identity and visibility checks; multiple eligible candidates require a choice.

`select_window {layer_name: string}` accepts only a currently eligible candidate;
the empty string explicitly returns to automatic selection. It requires current
control revision/generation and an idle/ended target, rejects changes during a
probe or capture, increments revision/generation and invalidates capabilities.
With the v5 start-operation contract, the next `start` validates the selected
sources and their window dependencies. The GUI submits that single start
operation; it does not automatically run an all-capability `probe`. An explicit
`probe` remains available when the user requests a complete capability check.
Same-app target refresh preserves the selection; choosing a different device or
package clears it.

`target.frame_selection` persists the exact raw name and layer ID plus device,
package, boot ID, PID, full UID and process start ticks. Every poll revalidates
ownership and visibility. Disappearance, ID replacement, contradictory ownership,
or a different process instance latches `lost:true` for the capture, stops target
frame polling, and reports unknown frame metrics without stopping resource
metrics. Recreating a worker or reconnecting cannot clear the latch. Explicit
selection after ending the capture is required. Temporary invisibility or missing
metadata is not itself proof of destruction; such periods remain unverified.
Raw frame batches retain `layer_selection_mode`, `layer_id`, `layer_adapter` and
`layer_owner_evidence`. A layer ID change resets frame continuity independently
of the raw query name. System Jank capability remains independently verified.

Read/loss boundary: `frame_layer_read_failed` covers nonzero shell status, empty
required output, internal dumpsys timeout/error diagnostics, and unrecognized or
inconsistent list inventory. It invalidates this frame batch and the continuity
baseline, preserves the manual selection, and retries. Opaque selected names stay
in candidate diagnostics even without a package hint. `selected_surface_unobserved`
means the current observations cannot certify disappearance; it is also recoverable.
Absence is terminal only when a successful, recognized list omits the selection
and the independent, coherent metadata dump also omits its raw name and bound
numeric instance ID. A list omission while metadata still contains that instance
cannot latch loss. Conflicting/duplicate evidence is `layer_evidence_conflict`,
not a verified ownership replacement. A confirmed differing owner or instance ID,
or a process identity change, retains the terminal-loss rule above.
