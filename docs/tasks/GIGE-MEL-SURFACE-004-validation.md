# GIGE-MEL-SURFACE-004 — Validation

## Baseline regression

The [design](GIGE-MEL-SURFACE-004-design.md) records the starting main and
upstream pins. The feature worktree's ignored `build/surface-004/baseline/`
retains `identity.txt`, a detached source checkout at that baseline,
`test-only.patch`, `test-only-files.txt`, `first.log`, and `ctest.exit`.
The patch adds only the recording counters, regression probe and CTest
registration; no provider, interface or dependency source changes.

CTest exited 8 on the unchanged provider. All 24 command results were
collected before asserting failure. In every case the baseline returned a
ready `ErrorCode::Unsupported`. Live list sends already had the expected
result; live scan and track did not carry the documented `Return::NotSupported`
payload. All three bypassed callback, detach and unavailable-Control checks.
The corrected cases require ready `InvalidState` errors in those three
contexts, and the documented typed rejection in live contexts.

The baseline also established that no source/device calls were made by any
of the three operations. With active work, open/admit/observe/cancel/retire
calls remained `1/1/1/0/0`; after failed Abort/Standby they remained
`1/1/2/2/0`, with the task still owned. Following forced detach the counts
were `1/1/2/2/1`, ownership was released, and no cancellation was reported
successful. Configuration writes/readbacks remained `0/1` and Image/Stack
opens `0/0` throughout. These are preservation assertions, not regressions
expected to fail on the baseline.

The final focused Debug run passed all seven selected CTests, including the
new rejection case, both task targets, the public task consumer and the buffer
and configuration regression suites (`focused-final.log`, CTest exit 0).

## Contract coverage

- `provider_scheduling_rejections`: exact ready results for disabled/enabled
  Standby, idle TaskSched, active work, unresolved cancellation, callback
  reentry, detach and unavailable Control; no changed ownership or source calls.
- `provider_task_scheduling` and `provider_task_admission`: true admission and
  correlated ack, rejection, replacement, capacity, cancellation, disable and
  teardown, retained-handle behavior, callback drain/reentry and exception
  containment. Unsupported registrations do not retain their captures.
- The same task fixture checks configuration status and no apply/readback,
  no acquisition source open while retirement is unresolved, and retained Image
  and Stack bytes. `provider_non_frame_buffers`, `provider_frame_buffer_isolation`
  and `provider_configuration_response` independently cover their contracts.
- The installed MEL-only task consumer checks both typed result arms and an
  operation on a retained detached handle. There is no physical-camera evidence.

## Completeness

From PR #94's `39/94` functional (41.5%) and `63/94` surface (67.0%), only
`IRSTScanTask` and `IRSTTrackTask` move to `STUBBED`. Functional remains
`39/94` (41.5%); surface is `65/94` (69.1%): 31 generic, 8 delegated,
19 partial, 26 stubbed and 10 unimplemented. List send remains partial due
to the unresolved pinned result contract. Stare, abort and ModeCmd remain
partial; acknowledgement and other metadata classifications do not change.

## Qualification configuration and evidence

Full candidate logs are stored under the feature worktree's ignored
`build/surface-004/candidate/`. Each lane records source commit/tree and
working-tree status before and after execution. Full lanes use fresh binary
directories, compare expected compiler, build type, feature and sanitizer
settings to the effective cache, and retain the CTest inventory, test output,
JUnit results and exits. The new `provider_scheduling_rejections` case and the
existing task cases must be registered in all full lanes.

SDK-free GCC Debug/Release, Clang Debug, GCC ASan/UBSan and GCC TSan keep the
authority tests. Stock Aravis Debug/Release, Clang and ASan/UBSan include the
native tests. Hosted-equivalent stock TSan leaves both native factory options
off. The separate unsuppressed instrumented Aravis/GLib lane retains the
existing 15-target matrix including native coverage; no target is added to it.
Additional gates cover installed consumers and examples, common package
isolation, relocated native installation, documentation, inventory/evidence,
dependency, proprietary-content and whitespace verification. All source
execution here is synthetic, Fake/controlled loopback or recording only.

`terminal.txt` and per-gate `.exit` files are the local completion indicators;
running/configured gates are not pass evidence. Hosted CI is separate.