# Collection remediation candidate, 2026-11-04

This is an implementation tranche, not closure of R01–R07 or a release.

New captures declare `frame_time_contract=device_monotonic_fixed_epoch_v1`,
`statistics_algorithm=perfcat-analysis-v3` and
`tool_jank_epoch_policy=physical_applicability_v2`. SQLite remains physical schema
2. JSON metadata/raw fields carry the contract; no migration rewrites old files.
The existing IPC version remains 1 (the added metadata is extensible).
Core, desktop supervisor and both workers negotiate
`component_contract=perfcat-collection-time-v3`. An older v2 component set is
rejected; distribute a matching build together. This protects component mixing,
not old-program write access to a physical schema-2 record.

`frames.timestamp_ns` and `interval_ns` remain the original device MONOTONIC
facts. `frames.host_ns` / raw `host_timestamp_ns` now name an analysis coordinate:
one fixed initial calibration midpoint offset per generation/physical segment.
It is used by live, history and exported closed-frame curves. Their projection
version is `closed-frames-device-v2`. This coordinate must not be interpreted as
a fresh PC calibration estimate. `host_lower_ns`, `host_upper_ns` and
`raw.clock_mapping` retain the actual calibration bounds and calibration sample;
they can exclude uncertain PC selection boundaries. `raw.analysis_offset_ns`
and `raw.frame_epoch` identify the fixed transform. All nanosecond values remain
decimal strings in raw JSON and text in the exported raw workbook.

Calibration changes alone do not break device continuity. A monotonic/boot
rollback or a BOOTTIME-minus-MONOTONIC change >50ms resets the frame reference.
Frame-specific ordered-clock checks are separate from resource clock mapping:
resource observations can legitimately precede a newly acquired calibration.
Proven adjacent device windows are joined across calibration changes for time
coverage, charging conservative PC uncertainty at the union's outside boundaries.
Old raw samples without the new contract retain the prior quality path.

Scene labels and target budget changes do not reset tool Jank. Physical source,
target generation, continuity segment and on-demand applicability define its
context. Budget boundary exclusions still apply to budget slow frames. They
no longer exclude 1% Low intervals in v3. Formula thresholds remain v1; the
context policy is independently versioned. Comparison rejects different frame
time/epoch contracts, including a legacy/new pair.

FrameTimeline diagnostics declare `decoder_contract=perfetto_v59_1_packet_state_v2`.
Packet defaults, sequence state, flags 13/41/42 and NEEDS_INCREMENTAL_STATE are
processed before the event fast return. `packets` counts all packets;
`frame_packets` counts frame-event packets. `packet_losses` counts noninitial
observed loss flags, not the number of missing packets. Initial flags and skipped
incremental packets have independent counters. Any runtime loss taints that
decoder's entire capture; a CLEAR alone does not make it trusted again. Matched
evidence includes the surface and display sequence IDs. The fixed reference is
[Perfetto v59.1 TracePacket](https://raw.githubusercontent.com/google/perfetto/v59.1/protos/perfetto/trace/trace_packet.proto).

Target watching now calls `Adb::watch_target(previous)` every 5 seconds. One
bounded shell request brackets PID/start_ticks, UID and cmdline with boot reads
and checks the package version. The successful initial descriptor is reused only
while boot ID is unchanged. A reboot invalidates descriptor fields and stops the
record through the existing coordinator identity path. Counts distinguish ADB
host processes/requests, device source reads and response bytes; this is not a
claim that one shell has one command or that device CPU has improved.

Open contracts: raw/classification revision journaling and snapshot watermarks
(R03), committed-classification invalidation (R05), bounded restart/drain (R06),
fast/slow source evidence and adaptive capacity budgets (R02), O01–O03, high-RTT
calibration recovery and long-term alignment drift (R01), and schema downgrade
write protection remain incomplete. A v2 reader can still open physical schema 2;
this candidate must not be released as a fully negotiated new data contract.
