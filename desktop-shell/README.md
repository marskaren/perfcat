# Tauri host

`desktop-shell` owns window/process lifecycle and IPC transport. It never computes statistics, chooses a PID/layer, maintains a second session state machine, or declares a session saved. The cached Core snapshot is a read-only projection.

## Frontend contract

| API | Meaning |
|---|---|
| `invoke('core_command', {command})` | Validate the versioned envelope from `protocol/protocol.schema.json`, forward it to Core, return the full response. `ok` must still be checked by the caller. |
| `invoke('subscribe_snapshot')` | Core's atomic `{snapshot,event_sequence}` subscription response. Reissue after an event gap or Core restart. |
| `invoke('host_status')` | Supervisor availability only. Does not imply an active/saved session. |
| `invoke('select_directory')` | Native folder chooser; returns a path or null. |
| `invoke('select_archive_file')` | Native read-only file chooser filtered to `.aprof`; returns a path or null. |
| `invoke('close_dialog_ack', {requestId})` | Acknowledge the matching native close event when the frontend has opened its confirmation dialog. |
| `invoke('request_exit')` | Coordinated Core stop, then shutdown only when Core permits it. Does not return save success. |
| `invoke('restart_core')` | Available only when no active session; bounded fault recovery also happens automatically. |
| `listen('core://event', ...)` | Original Core event or a snapshot projection with its original sequence. Never infer a new session from old events. |
| `listen('host://status', ...)` | `{phase,reason,core_instance_id,restart_count,adb_server_job_verified}`. Lost/unavailable means no live collection claim is allowed. |
| `listen('host://close-requested', ...)` | `{request_id,snapshot,host_status}`: active capture or background work needs the save-and-exit/continue dialog. Acknowledge the request, then call `request_exit` only for confirmed exit. |
| `listen('host://exit-failed', ...)` | Save/exit exceeded 20 seconds; the window remains open and no saved claim is made. |
| `listen('host://core-failure', ...)` | `{reason,core_instance_id}` diagnostic before private Core recovery; no implicit save claim. |

Command and snapshot integer counters are decimal strings. Frames are little-endian u32 byte length + UTF-8 JSON, capped at 1 MiB. Nonblocking actor queues each hold at most 32 control messages; display-only equivalent snapshots are coalesced to at most 10 Hz. Core still persists all raw data.

## Supervision

Windows Core creation is suspended, assigned to a non-inheritable `KILL_ON_JOB_CLOSE` Job, then resumed. This closes the child-launch race. The shared ADB server is started outside the private Job and checked with `IsProcessInJob`; no global kill-server is issued. Missing ADB permits offline history through an explicitly invalid ADB path, preventing an accidental PATH fallback inside Core's Job.

Heartbeats pass through Core's serial control queue every second. Five seconds without a valid heartbeat starts bounded shutdown; after five additional seconds the private process group is terminated. A new idle Core recovers committed records. Three restarts in one minute stop the restart loop and expose a repair/retry action. `WM_POWERBROADCAST` and suspend-aware clock jumps reset the wake response grace and tell Core to check its deadlines. These paths require real system-sleep acceptance in addition to simulated-clock tests.

Coordinated exit waits for report, archive and maintenance jobs, including publication awaiting the history catalog. Long background work does not use the capture-save timeout. If the frontend does not acknowledge a native close request within 1.5 seconds, a native dialog offers save-and-wait or continue. Native lifecycle events are recorded in the data directory's bounded `diagnostics/host.jsonl`.

## Build and evidence

Use `pwsh -File scripts/Build-Desktop.ps1 -Mode test` at repo root. The feature-gated fixture executable is a synthetic protocol peer used only for process/pipe/supervisor tests; it is never bundled with the app and supplies no device results. `-Mode debug` embeds the existing `frontend/dist`, while Vite development uses port 1420. `Cargo.lock`, `package-lock.json`, and packaging hashes freeze the dependency graph.

Full desktop launch, clean-machine installation, actual system suspend/resume, ADB server survival and mobile-side cleanup must each have separate acceptance evidence. Process tests and a successful build do not satisfy those gates.
