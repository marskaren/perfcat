# Frame source state

The collector, startup readiness and historical applicability share `frame_conditions_observed` in `include/perfcat/observations.hpp`.

The target process instance, layer ownership, visibility and actual presentation continuity establish a usable observation. Activity and power dumps provide auxiliary state. Unknown auxiliary state does not prevent valid frames from being measured. Explicit background, screen-off or process-exit state still closes the current observation window. Unknown process identity or layer ownership remains a hard failure.

`target_screen_on` recognizes `mWakefulness` and Samsung's `getWakefulnessLocked()` format. It preserves unknown and conflicting values instead of guessing. This parser enriches state; adding every possible vendor spelling is not a prerequisite for FPS.

No-new-frame reads remain unknown until a successor closes the interval. The change does not fabricate zero FPS, carry old observations forward, or join different process/layer instances. Time mapping and raw-frame continuity checks remain unchanged.

Regression coverage: `frame_state_fixtures.inc`, `startup_loading_tests.cpp`, and `quality_tests.cpp`. Device acceptance and the wider design review are in `../docs/acceptance/frame_state_20261109/REPORT.md`.
