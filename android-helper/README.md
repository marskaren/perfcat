# Android native helper

Temporary unprivileged C++20 collector; no APK, root, game injection, UI input,
system settings changes, or shared ADB/timestats ownership.

Build from the repository root:

```powershell
pwsh -NoLogo -NoProfile -File android-helper/scripts/build-android.ps1
```

The script accepts `-Ndk` and `-Project`; its default local NDK is pinned r27c
under `work/toolchains`. Output: `android-helper/build/android-arm64/perfcat-helper`.
For portable parser tests use this directory's CMake project (`BUILD_TESTING=ON`).
On Android, `perfcat-helper --self-test` runs the same deterministic fixtures.

`--metrics` freezes a comma-separated subset:

| ID | Source | Period |
| --- | --- | --- |
| app_cpu | main PID utime/stime + aggregate CPU dependency | 1s default |
| system_cpu | aggregate `/proc/stat`, eight counters | 1s default |
| app_rss | main PID `VmRSS` | 1s default |
| battery | level, signed deci-C temperature, charging status | 5s |
| cpu_frequency | each present CPU's online state and scaling_cur_freq kHz | 1s default |
| system_network | unique interface rx/tx bytes; no cross-interface sum | 1s default |
| app_pss | exact main PID `Pss:` from smaps_rollup | 5s; permission-dependent |

CPU frequency is not utilization; network is not App/UID traffic; RSS is not PSS.
Missing sources have an explicit status and no fabricated numeric zero. Slow
sources have independent deadlines and do not repeat stale values every second.

Wire contract and safe raw ADB transport: [PROTOCOL.md](PROTOCOL.md).
The independent `--frame-context` command returns raw activity, power, process,
SurfaceFlinger and window evidence. It accepts a validated session, nonce, PID,
`full`/`fast`/`latency` mode and opaque layer argument. The latency-only mode
requires a layer already selected by Core and does not repeat context reads.
At most three fixed
commands run concurrently, with a one-second dumpsys timeout, a 1.2-second
per-command read budget and a three-second process-group deadline. Each command
has a 1 MiB output cap; the complete response is capped at 4 MiB. Missing evidence
retains a nonzero section status. This command starts no resource worker and
does not select a layer or calculate FPS.
Current device evidence/limitations: [implementation record](../docs/helper-implementation.md).
Full executable test harness: `node android-helper/scripts/verify-device.mjs`.
It requires the intended current device/package and temporarily deploys only this
helper to its unique session directory, then validates stop/lease and cleans it.
Its defaults are the development Pixel 7a; set `ANDROID_SERIAL`, `PERFCAT_PACKAGE`,
`ADB`, and `PERFCAT_ROOT` to explicitly target another authorized environment.

The SurfaceFlinger parser/reference adapter has short real-device overlap
evidence, but is an experimental device-specific source. Parser success alone
does not certify frame coverage, game graphics API, or performance overhead.
