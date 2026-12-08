# Producer drain and fixed stop cutoff

`stop_policy=producer_drain_boundary_v1` freezes `end_host_ns` at the stop request.
The elapsed timer remains fixed throughout `stopping` and `saving`. A stop does
not shorten the range to the last observed frame or extend it to drain completion.

Core closes admission for ordinary recording changes, requests producer stop,
and keeps accepting capture events from the same record/generation until each
producer's FIFO completion receipt. Data callbacks queued before that receipt
are persisted before sealing. Stale generations and capture events after sealing
are rejected. The raw watermark is recorded after all producer receipts.

The frame producer stops ordinary periodic polling. A successful in-flight poll
is always delivered. If its conservative window end is still before the cutoff,
it may perform explicitly labelled terminal `boundary_closure` reads within a
2-second budget. These reads provide successor evidence; their later endpoints
are retained but do not extend the measurement range or become measured events.
This is a deliberate refinement of the plan's "no new queries after stop": no
new ordinary collection cycles are allowed, but bounded closure reads are.

Frame reads check the stop deadline while reading ADB output. The deadline is
also the final classification wait deadline. The classification delivery queue
is serviced independently of successful subsequent frame polls. At timeout,
pending raw batches are delivered with whatever classification evidence exists;
unknown classification never authorizes deleting the raw batch. Source errors
and a missing successor preserve missing/unknown tail coverage.

This implementation still waits up to 750 ms before ordinary system-Jank batches
are delivered; it does **not** implement the complete R03 architecture of immediate
raw persistence plus an independent, idempotent classification revision log.
Final Perfetto flush/recovery and that schema/cache/replay change remain separate.

Normal resource stop after measurement starts uses helper v3 Finalize. Core
passes the fixed cutoff converted into a conservative device MONOTONIC target.
The helper stops ordinary polling and drains existing jobs. Selected cumulative
sources (CPU and network) whose endpoints do not reach the target receive at
most one additional terminal job, explicitly delivered as `boundary_closure`.
Instant sources do not receive forced reads. The 2 s drain budget and existing
500 ms/2 s source limits still apply. Invalid/time-out results remain invalid.
User-stop watchdog allowance is 2.5 s; emergency lease/protocol/signal paths retain
250 ms. The PC helper stream allows 3 s for a terminal message. This is not a
promise of a 2-second total Stop UI duration: deployment, transport handshakes,
device cleanup, persistence and final summary work have separate costs.
Cancellation, abnormal stop and legacy helpers retain drain-only behavior.
Legacy helpers and failures preserve their unclosed interval. Resource receipts
include `resource_closure`, with the cutoff, mapping, device target, terminal
sample count, source endpoint status and unresolved reasons. This is endpoint
evidence; a successful read can still be an invalid delta after a counter reset.

CPU/network coverage (`quality-v1.2.2`) reconstructs consecutive counter
observations from persisted raw field times and counters. Same process/session,
awake clock segment, nondecreasing counters, matching shared endpoint and
compatible calibration bounds allow adjacent windows to form one union across
normal recalibration. Invalid sources, missing endpoints, physical clock changes
and conflicting mappings preserve gaps. The same rule handles a terminal delta
shorter than the host clock uncertainty. Older records with enough raw evidence
can be reanalyzed; missing terminal counters cannot be reconstructed.

New CPU/network values store midpoint-based `aggregation_start_host_ns` and
`aggregation_end_host_ns`, separately from conservative coverage bounds. Range
means weight each interval-average by its overlap with the fixed selection.
They do not recover an exact instantaneous value or split cumulative CPU work
exactly at T. The raw `range_estimation=interval_average_time_overlap` records
this estimation. Legacy rows retain their recorded aggregation boundaries.

Raw frame/resource rows processed during draining have `capture_phase=stop_drain`
and `stop_cutoff_host_ns`. Frame endpoints have `stop_membership`:
`inside`, `uncertain_boundary`, or `boundary_evidence` according to their PC bounds.
These fields are retained in raw blocks/archives; the existing range and conservative
mapping filters remain authoritative. No database schema change is needed.

`stop_drain` stores the request clock evidence, cutoff, budget, per-producer
receipts (raw received/delivered counts, unresolved queue, coverage boundary,
timeout/error or resource terminal receipt), final sequence and receipt time.
Its `status=received` means producer completion received, **not** 100% coverage.
Read the individual producer status and the preserved quality result.

The final tool-Jank cards are reconciled with the sealed historical summary over
the fixed range, excluding uncertain/post-cutoff events from cumulative totals.
HTML/XLSX and archive export/import use the same sealed range and metadata.
