# Android helper wire protocol v5

The helper is a temporary, unprivileged `shell` process. It does not install an
APK, alter system settings, start Perfetto, or mutate shared timestats.
All integers are unsigned little endian. Do not reinterpret packed structs;
encode/decode fields explicitly. Maximum payload is 65536 bytes.

v5 adds control kind 103: u32 endpoint port (1..65535), exactly 32 lowercase
hexadecimal token bytes, then the owning session ID. It shares the monotonic
control sequence, validates the active lease/session and does not renew it.
It attaches an already verified API endpoint to subsequent observations without
restarting the battery worker. Tokens are never persisted in raw observations.
Runtime Core requires a v5 Hello; archive decoding retains older raw formats.
Control input allows the full 116-byte API payload (36-byte endpoint prefix and
up to 80 session bytes), including fragmented delivery. Kind 103 is rejected
under wire versions below v5. Only explicit lease messages renew the deadline.

Battery and battery_power share one physical worker. Core passes
`--power-fields` with a bit mask of current (1), voltage (2), remaining charge
(4), and remaining energy (8). The mask also enables compact observations.
When the five-second battery context and an electrical observation are due
together, field 14 carries the observation once, with `battery_context_due=true`.
A standalone context uses field 16. Each cycle reads BatteryService once and
records the observation ID, physical read bounds and source costs. Voltage-only
capture reads the supply type and voltage sysfs entries and skips the current
command and optional battery API. Invocations without this option retain the
legacy context fields 6/7/8 and 16.

v4 added source masks `battery_power=128` and `thermal=256` (maximum mask 511).
TLV 14 is raw battery electrical JSON, TLV 15 is raw thermalservice JSON and
TLV 16 is the independent 5-second battery context JSON. Each has schema=1,
at most 32768 bytes, with field status and the existing per-field device read
window. Electrical data retains sysfs raw strings/status/read windows, system
battery output/status and optional public API output/status. No integration or
unit inference runs in the helper. Tags are bounded to 1..16; unknown/malformed
JSON and incompatible runtime Hello versions are rejected by Core.

`battery_power` runs at the configured base period; `thermal` and `battery`
run every five seconds. The source worker hard budget is 750ms for electrical
and thermal reads; optional API reads have their own 100ms receive budget and
cannot discard successful sysfs reads. Stop closure includes electrical reads.
Optional `--battery-api --battery-api-port N --battery-api-token HEX32` enables
an authenticated loopback endpoint opened by Core through the verified APK.
The token is ephemeral and never part of persisted samples. Without these
arguments there is no APK dependency. Source code never starts a game or
changes battery simulation/thermal settings.

## Invocation

```
perfcat-helper --session <ASCII-id> --package <package> --pid <positive-pid> --start-ticks <uint64> --metrics app_cpu,system_cpu,app_rss,battery,cpu_frequency,system_network,app_pss --period-ms 1000
```

Session IDs accept `[A-Za-z0-9_-]{1,80}`. Package accepts
`[A-Za-z0-9_.]{1,200}`. PID/start-ticks identify one process instance, never a UID
aggregate. `--period-ms` is 500..60000 (1000 default), frozen for a run.
System-only collection accepts PID/start-ticks 0; process metrics require both.
`--probe` uses the same identity/selection parameters, emits Hello and one Sample,
then Exit. Production collection requires lease controls on stdin. `--self-test`
executes deterministic parser/protocol/lease fixtures without reading a game.

Stdout is binary protocol only; diagnostics go to stderr. The production PC
transport uses the ADB server's local smart socket (`127.0.0.1:5037`): send a
4-ASCII-hex-length-prefixed `host:transport:<serial>` request, require `OKAY`, then
send a length-prefixed `exec:<command>` request, require `OKAY`; the remaining
connection is the raw duplex binary stream. The installed Windows ADB 36.0.0
`exec-out` only reads stdout and does not forward renewals; `shell -T` still
translated binary LF bytes to CRLF on the PC. Neither is a production duplex
transport. The server is shared and is never killed. Do not automatically
retry on another device. Verify SHA-256 before atomically publishing an immutable component under
`/data/local/tmp/perfcat/components/<sha256>`. Each source executes its own run
file below `/data/local/tmp/perfcat/v1/<session>/`; use a device-local copy if
SELinux denies hard links. Ordinary cleanup removes only the owned run directory,
and conservatively retains the shared component cache. The PC owns deployment and deletion.

## Header (24 bytes)

| Offset | Type | Meaning |
| --- | --- | --- |
| 0 | bytes[4] | ASCII `PFH1` |
| 4 | u16 | protocol version = 5 (legacy v2/v3 lease/stop controls also accepted) |
| 6 | u16 | message kind |
| 8 | u32 | payload length, <=65536 |
| 12 | u32 | reserved flags, must be 0 |
| 16 | u64 | sequence; starts at 1 independently per direction |

Unknown kind/version/flags, excessive length, duplicate or decreasing control
sequence, malformed payload, identity mismatch: reject; no implicit lease
renewal. Input EOF stops collection promptly. Output write is nonblocking;
failure to deliver within 2 seconds stops the process rather than allocating an
unbounded queue. The watchdog remains independent of sampling/output work.

## Hello (kind 1, helper → PC)

Fixed prefix, followed by strings:

| Offset | Type | Meaning |
| --- | --- | --- |
| 0 | u64 | CLOCK_BOOTTIME ns |
| 8 | u64 | CLOCK_MONOTONIC ns (excludes suspend) |
| 16 | u64 | actual sysconf(_SC_CLK_TCK) |
| 24 | u64 | PID start ticks |
| 32 | u32 | PID |
| 36 | u32 | requested mask: app_cpu=1, system_cpu=2, app_rss=4, battery=8, cpu_frequency=16, system_network=32, app_pss=64 |
| 40 | u32 | period ms |
| 44 | u32 | lease ms = 10000 |
| 48 | u32 | hard limit seconds = 28800 |
| 52 | u16 | session UTF-8 byte length |
| 54 | u16 | package UTF-8 byte length |
| 56 | u16 | boot ID UTF-8 byte length |
| 58 | u16 | reserved = 0 |
| 60 | bytes | session, package, boot ID, without terminators |

## Sample (kind 2, helper → PC)

Contains only selected metrics and their declared common raw dependencies.
App CPU requests aggregate `/proc/stat` for its machine-share variant, thus
includes the system counters even if system_cpu is unselected. Missing system
counters must not suppress single-core-equivalent App CPU. The PC must not
persist/export an unselected derived system_cpu value.

| Offset | Type | Meaning |
| --- | --- | --- |
| 0 | u64 | BOOTTIME sample completion ns |
| 8 | u64 | MONOTONIC sample completion ns |
| 16 | u64 | expected PID start ticks |
| 24 | u32 | PID |
| 28 | u32 | selected metric mask |
| 32 | u32 | field count |
| 36 | TLV[] | fields, each u16 tag + u16 status + u32 length + bytes |

Field status: 0 valid, 1 permission_denied, 2 missing, 3 parse_error,
4 identity_changed, 5 io_error. Invalid fields have length=0 and no numeric
value; never interpret them as 0. Process identity failure invalidates
app_cpu/app_rss/app_pss; system_cpu can remain valid.

| Tag | Value when valid |
| --- | --- |
| 1 | app_cpu: u64 utime, u64 stime (16 bytes) |
| 2 | system raw: eight u64 values user,nice,system,idle,iowait,irq,softirq,steal (64 bytes); guest/guest_nice excluded |
| 3 | app_rss: u64 bytes (8 bytes) |
| 4 | online CPU set: exact ASCII `/sys/devices/system/cpu/online` content, trimmed; dependency of CPU metrics |
| 5 | actual observed start ticks: u64; present with process metrics for identity diagnostics |
| 6 | battery level: u64 percent, 0..100 |
| 7 | battery temperature: i64 two's-complement, **tenths of degrees Celsius**, divide by 10 for °C |
| 8 | battery charging status: UTF-8 `Unknown`, `Charging`, `Discharging`, `Not charging`, or `Full` |
| 9 | CPU frequency/core state: u32 core count; repeated u32 CPU ID, u16 Status, u16 online(0/1), u64 kHz. Inner invalid states carry kHz=0 as unused wire padding, never a numeric observation. |
| 10 | system network per interface: u32 count; repeated u16 name byte length, u16 class, u64 rx bytes, u64 tx bytes, UTF-8 name. Class 0=unclassified, 1=WLAN candidate, 2=cellular candidate, 3=known virtual/loopback/tunnel. Each name is unique. No cross-interface sum. |
| 11 | App PSS: u64 bytes from exact `Pss:` in `/proc/PID/smaps_rollup`, or identity-checked `dumpsys meminfo PID`; never RSS |
| 12 | Per-field read bounds: repeated u16 field tag, u16 reserved=0, u64 boot_begin, u64 mono_begin, u64 boot_end, u64 mono_end (36 bytes each). No duplicate tags. This is metadata, not a metric. |
| 13 | PSS adapter: u64, 0=`proc_smaps_rollup_v1`, 1=`dumpsys_meminfo_pss_v1`. Present only with PSS. |

Battery tags 6/7/8 form one selected group, collected together every **5 seconds**.
PSS is collected every **5 seconds**. Frequency and network use the requested
base period (default 1 second), as do CPU/RSS. The selected mask remains frozen
in every sample; not-due low-frequency TLVs are omitted, not repeated as fresh
values and not marked failed. A battery-only run sends samples every 5 seconds.
All invalid due fields still carry an explicit Status. `--probe` reads every
selected group once. Field 5 accompanies any due process group (including PSS).
The PC must inspect individual field status/actual observation timing rather
than assume every selected group appears in every 1-second sample. This applies
to all sources, including CPU, RSS, frequency and network. CPU dependencies
remain together; unrelated sources are delivered as they finish.

Each due source runs in its own temporary process group. The supervisor continues
to process leases/stops, drains bounded pipes, and terminates a source after
500 ms (CPU/RSS/battery/frequency/network) or 2 s (PSS). A timed-out source emits
`io_error` with no value. There is at most one active or retiring worker per
source, with no queued catch-up work. A worker also has a 3 s process-group alarm.
`--collect-once` is the internal worker invocation; it does not accept leases.

CPU and network deltas use the midpoint of their own field's read bounds, not
the packet completion time. Core preserves both host-mapped bounds. PSS checks
PID/start ticks before and after the entire read; meminfo also requires the exact
PID/package heading and a named `TOTAL PSS` or a `TOTAL` row under a `Pss` header.
The fallback runs at the same 5 s cadence and never blocks other sources.

Network exposes separate interface counters and scope; it never labels data as
App/UID traffic or adds VPN/tunnel and physical counters together. Classification
is an explicit name-based hint and does not prove routing. Core derives each
rate, preserving the interface name and resetting the baseline on disappearance,
negative delta, identity/boot change, or period discontinuity. CPU frequency is
scaling_cur_freq in kHz, not CPU utilization or guaranteed hardware residency.

Single-core-equivalent App CPU uses only process ticks, `CLK_TCK`, awake
MONOTONIC elapsed time and matching PID/start ticks. Missing system counters or
an online-set change does not suppress it. Machine-share and system CPU require
valid aggregate counters and the stable online set. Counter regression,
identity change, suspend or nonpositive elapsed time closes the affected
baseline. The first sample is a baseline, not a zero utilization sample.

## Exit (kind 3, helper → PC)

u64 BOOTTIME, u32 reason, u32 reserved=0. Reasons: 0 user_stop, 1 lease_expired,
2 hard_limit, 3 input_eof, 4 bad_control, 5 output_stalled, 6 probe_complete,
7 signal. Exit notification is best effort; process disappearance/lease evidence
must still be checked by the PC. No numeric samples are synthesized on exit.

## Lease/Stop (kind 100/101, PC → helper)

Payload is the exact session ID UTF-8 bytes. PC sends a lease every 2 seconds.
An accepted matching lease extends from current device BOOTTIME by 10 seconds,
capped by the absolute process start + 8 hours. Stop and EOF terminate. The
watchdog checks CLOCK_BOOTTIME independently every <=100ms, including after
device resume. The initial lease is 10 seconds. Sequence numbers are strictly
increasing; stale or cross-session messages never extend ownership.

## Finalize (kind 102, PC → helper, v3 only)

Payload: `u64 target_MONOTONIC_ns`, followed by the exact session ID bytes
(1–80 bytes). The target must be nonzero. This is a terminal barrier like Stop:
no further leases or periodic source jobs are accepted. Core sends it only for
a normal stop after measurement has started. Cancellation and error paths use
ordinary Stop, which launches no extra observations.

Core freezes host cutoff T and converts it using the resource clock mapping:
`target_MONOTONIC = T - offset_lower`. Thus a field whose read begins at/after
the device target has a conservative host lower bound at/after T. Periodic
recalibration is frozen during finalization; a physical clock discontinuity
still invalidates observations and triggers the existing remap path.

The helper drains existing source workers first on each loop. If their valid
read bounds have not reached the target, it may launch **one additional job per
selected cumulative source** (CPU group and/or network), at/after that target.
Existing/retiring jobs cannot overlap a new job for the same source. The total
drain budget is 2 seconds; a final job is launched only with at least 500 ms
remaining and retains the existing source timeout. Invalid readings remain
invalid. Instant sources are drained but never forced for this closure.

An additional job is delivered as **kind 5, Terminal Sample**, with exactly the
ordinary Sample payload. In-flight ordinary jobs remain kind 2. All samples
precede kind 3 Exit in wire order. Core persists the read kind, mapping, fixed
cutoff, source statuses and unresolved-source reasons. A complete source
endpoint receipt does not certify counter validity or 100% metric coverage;
the final quality calculation is authoritative.

The v3 Hello header advertises support. Core sends kind 102 only after a v3
Hello; with an older helper it uses ordinary Stop and records
`unsupported_or_unmapped`, preserving any unclosed tail. New Core decodes
v1/v2/v3; old Core must not be paired with the v3 binary.

## Frame-source boundary

### One-shot clock handshake

`perfcat-helper --clock` performs no sampling and immediately exits after one
PFH1 message of kind 4, sequence 1, payload 16 bytes: `u64 BOOTTIME ns`, then
`u64 MONOTONIC ns`. The PC records its suspend-aware monotonic time immediately
before requesting the ADB exec service and immediately after receiving this
message. The device-to-host offset lies between `host_request - device_mono`
and `host_response - device_mono`; retain both bounds and the clock resolution.
This is a frame-source timing dependency, not an implicit system CPU sample.

`--clock-text` emits the same BOOTTIME/MONOTONIC pair as one ASCII line, for the
batched frame context query. Core checks BOOTTIME−MONOTONIC on each resource
sample and before/after each frame query. A change greater than 50 ms closes the
old segment and triggers immediate calibration before new values are accepted.
Read bounds crossing segments are invalid. Calibration failure preserves raw
resource evidence as unknown; it must not reuse the old offset. The 30 s drift
refresh remains in addition to these resume checks, except during finalization.
Ordinary controls remain v2 compatible; finalization requires v3.

### Bounded frame context

`--frame-context --session ID --token PERFCAT_NONCE --pid PID --mode full|fast|latency|conditions|inventory`
is a separate one-shot raw-evidence command. The optional `--latency-layer`
value is passed as one argv item to the fixed SurfaceFlinger command, never
evaluated by a shell. Session, nonce, PID, mode, duplicate keys and value sizes
are validated before reading anything. No resource worker starts in this mode.

Each section is `TOKEN:name`, raw text, then `TOKEN:end:name:STATUS`, on separate
lines. The `contract` section is `perfcat-frame-context-v1`; `cost` reports the
number of dumpsys commands and actual peak concurrency (at most three). Both
context modes include before/after clock pairs, activity, power, process and SF metadata.
Full mode also includes the layer inventory and windows; an explicitly supplied
layer adds latency evidence. Nonzero status cannot prove a fact.
The latency-only mode requires an explicit layer, returns only clock pairs and
latency, and runs one command. Core uses it after the first selection or a changed
layer, so that the standalone query shares the same ownership and exit budget
without repeating the full context.

Commands have a one-second dumpsys timeout, a 1.2-second read deadline and 1 MiB
output cap. The entire one-shot process has its own process group, a three-second
deadline and 4 MiB response cap. Termination, disconnect signals and blocked
stdout cannot leave unbounded owned jobs. Core alone chooses the layer, checks
fresh identity/applicability, joins continuity and calculates metrics. Only an
exact old-helper unknown-option response permits the legacy shell fallback;
truncated responses remain errors. This optional command does not change PFH1.

The helper supplies raw observations. The SurfaceFlinger parser
library validates timestamp rows/overlap for PC collectors, but a parser passing
fixtures is not a proven frame backend. It does not enable or clear timestats,
create privileged Binder calls, or invent SurfaceView/FrameTimeline support.
Real frame ownership/continuity/overhead evidence is required per device/API.

Core now optionally owns an independent, bounded Android Perfetto FrameTimeline
session for system Jank. The helper's BOOTTIME/MONOTONIC handshake remains its
clock dependency; no FrameTimeline events or system Jank classifications are
fabricated by the helper. See [the Core adapter contract](../core/FRAMETIMELINE.md).

Thermal TLV 15 remains bounded to 32768 bytes including JSON escaping. Large successful dumps retain the current HAL temperatures section up to the next top-level heading or EOF, plus the thermal status line when present. Either source is sufficient. The payload records `dump_trimmed` and `original_bytes`. If both sources are absent or the encoded data exceeds the limit, `thermal_dump_status` is nonzero.
