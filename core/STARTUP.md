# Partial capture and measurement start

As of 2026-11-13, new sessions default to `startup_mode=available` and
`startup_policy=available_sources_ready_v2`. The user-selected list remains in
`selected_metrics`; `capture_metrics` contains only supported sources.
`unavailable_metrics` preserves names, units and probe reasons in the record,
desktop, HTML report and raw Excel metadata. Unavailable metrics have null
statistics, zero evidence and no passing threshold result. Unknown metric IDs are rejected. Unknown capability permits a scoped start;
if all selected sources prove unavailable the operation fails without a session. Preferences are not edited.

The first qualified selected source starts the shared measurement clock. Other
supported sources keep collecting; each first qualified observation is recorded
in `metric_first_observation_host_ns`. Their missing prefixes retain their own
coverage. Unsupported sources are not launched. Device, identity and persistence
checks remain mandatory. If no source becomes ready, the 15-second timeout applies.

`startup_mode=strict` opts into the former all-selected readiness policy below.
It also rejects any unavailable selected metric before creating a session.

## Strict-mode contract

Strict records declare `startup_policy=selected_sources_ready_v1`. The existing
`starting` lifecycle is the preparation phase. No new IPC envelope version or
database migration is required.

During preparation `actual_start_host_ns` is null and live `elapsed_ms` is zero.
The UI shows target verification, selected metrics that are ready/pending, and a
separate preparation elapsed time. It permits cancellation and does not issue
timeline/range-summary queries or display preparation observations as live charts.
The 15-second deadline is measured from operation acceptance, including the
sessionless preparation stages.

Only selected metric paths gate readiness. Frame metrics require a verified
continuous frame window; tool Jank additionally needs its interval history;
system Jank needs actual target classification. Resource metrics need valid
observations (CPU needs two cumulative readings). Helper hello alone is not
readiness. Observed source failures invalidate pending readiness.

When all selected paths are ready, `begin_measurement` sets one shared host
measurement origin and enters `recording`. It preserves source anchors and
classifier history. Tool cumulative summaries restart at the measurement origin,
so warm-up spikes do not become measured events. Measurement still needs real
successor evidence; the UI does not invent zero FPS or known tail intervals.

The raw records remain intact. Frame/resource rows carry
`raw.capture_phase=preparation|measurement`. Records preserve
`requested_start_host_ns`, `preparation_duration_ns`, `preparation_sample_count`,
`startup_phase`, and `measurement_started`. Preparation rows serve as left-side
context for intervals and are retained in raw exports/archive. Statistical and
chart ranges use `actual_start_host_ns`. Export snapshots and archive roundtrips
preserve the same origin and metadata.

For a cancelled/failed preparation that already created a session, `measurement_started=false`; its legacy
compatible numeric range is zero length (`actual_start_host_ns=end_host_ns`).
This is a zero-duration unstarted record, not a successful measurement. Its
preparation evidence and stop reason are retained.

The startup barrier is separate from the [stop producer drain](STOPPING.md).
End-of-record coverage can still be incomplete and must remain visible.

## Operation and source ownership

`start_operation` exists before `session`. The frontend sends start directly;
it does not perform an automatic all-capability probe before selecting or starting.
The explicit diagnostic probe remains available. An outstanding diagnostic is
cancelled and drained before scoped preparation begins, within the same deadline.
Cancellation before session creation leaves only the persisted operation receipt.
Cleanup receipts are persisted and unconfirmed owned deployments retry separately.
The owned preparation directory and device are persisted before remote work.
Core restart reloads pending preparation cleanup, preserves its original operation
owner, and confirms only that task after its lease is inactive.
Inactive-deployment cleanup reads an untruncated process list and recognizes
both full executable paths and basename-only helper commands with the exact
session argument. Missing or malformed process evidence leaves cleanup unconfirmed.

Source groups are helper (CPU/RSS/frequency/network), battery, PSS, thermal and
frame. Each has its own run directory, attempt, deadline and failure state.
Only one source per group runs in a session. A healthy observation clears that
group's preparation deadline; late groups retain the original operation deadline.
Late admission persists capture_sources/capture_metrics before starting a producer.
The first committed qualified source starts available mode; strict mode waits for
all selected sources. Neither mode changes statistical formulas or missing prefixes.
A source that never provided a qualified observation before its original deadline
is terminal for that session; periodic recovery cannot admit it after the deadline.
Host suspend interrupts a sessionless operation. Resume requires an explicit new
start and cannot continue the cancelled preparation. Transport/probe exceptions
remain transient capability errors and allow a new operation to retry.

All consumers share immutable helper components and bounded clock mappings.
Mapping snapshots copied into raw observations never mutate. The target watcher
has at most one in-flight task, a five-second total budget and 5/10/20/30-second
failure backoff. Session, generation and sequence gates reject stale results;
healthy source groups survive another group's retry.

The frame fast path keeps 500ms nominal sampling. It uses fresh process and
SurfaceFlinger owner/instance/visibility evidence on every query and refreshes
the complete context at most two seconds apart. Unknown formats/ownership,
ambiguity or target/window change use the full path or retain an explicit gap.
Set `PERFCAT_FRAME_FULL_CONTEXT=1` to force the full path for comparison.

Frame preparation obtains the picker inventory from its first full poll. It
does not issue another inventory query before that poll. The second poll still
has to prove a continuous window using a fresh reference; it may use the same
guarded fast path as ordinary collection. Unknown layouts and failed ownership
proof fall back as usual. The later capture owns its own continuity baseline;
probe presentations never become measurement samples.

Frame context uses the helper's bounded raw-evidence command (three concurrent
device commands maximum). Each reply carries `perfcat-frame-context-v1`, command
count and observed concurrency. Core validates these and all fresh evidence;
speculative latency still requires the same freshly proven layer instance.
After the first layer selection or a changed instance, a latency-only command
uses that same owned helper boundary without rereading activity/power/metadata.
Only the exact old-helper `unknown option` reply enables the legacy shell batch
for the remaining lifetime of that collector. A truncated or failed native reply
closes continuity without retrying the same read through another backend.
`PERFCAT_FRAME_LEGACY_CONTEXT=1` forces the old batch for controlled comparison.
