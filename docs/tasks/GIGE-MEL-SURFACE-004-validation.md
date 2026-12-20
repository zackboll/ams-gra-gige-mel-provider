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

## Local qualification — 21/21 gates passed

Qualified commit: `8f6f9c7c648289f6cfc720064a5e1343b2c0e4ad`, tree
`625ec485b57b2106152a012bb9f45b570f46c727`. The campaign and every gate
recorded the same clean source identity before and after execution. Final
refresh of `origin/main` confirmed the original incorporated baseline and the
qualified commit's parent: `659a3f22f9e24ea249016b7b246b16ca5c7fa0b1`, tree
`95bbc0059883d2e314ebd3d55062dd06028e1a01` (PR #94 merge). The delivery
commit only updates this validation record; executable sources, tests, build
configurations and the completeness inventory are unchanged.

Full candidate logs are stored under the feature worktree's ignored
`build/surface-004/candidate/`. `terminal.txt` records
`TERMINAL_QUALIFICATION_EXIT=0`; all 21 gate exit files contain `0`. The full
lanes used fresh binary directories and verified their effective compiler,
build type, feature switches and sanitizer flags. CTest inventories, original
logs, JUnit results and exit codes are retained. Every registered test in the
ten full CTest runs passed; none was skipped. The new
`provider_scheduling_rejections` case and the existing task cases were present
in every full inventory, including the instrumented matrix build's inventory.

| Lane | Executed result |
| --- | --- |
| SDK-free GCC 14.2 Debug and Release, Clang 19.1.7 Debug | 85/85 each, with both Control authority tests |
| SDK-free GCC ASan/UBSan and TSan | 85/85 each, with authority tests and no sanitizer diagnostics |
| Stock Aravis 0.8.36/native GCC Debug and Release, Clang Debug | 100/100 each, including native agreement and qualification-delivery tests |
| Stock Aravis/native GCC ASan/UBSan | 100/100; no sanitizer diagnostics |
| Hosted-equivalent stock Aravis GCC TSan | 96/96; no sanitizer diagnostics. Both native factory options were off. |
| Unsuppressed instrumented Aravis 0.8.36 / GLib 2.84.4 GCC TSan | Existing matrix 15/15 from 100 registered CTests, including 11 E3 native children; zero sanitizer reports; analyzer and 149-file evidence manifest verified |
| Installed consumers and examples | All three SDK-free compiler/build lanes passed the MEL, Stack and task consumers and the default, deployment-selected, multi-image and mixed-format examples |
| Package isolation | SDK-free Debug and the three non-sanitized stock builds passed |
| Relocated native Release installation | Passed native admission/publication rejection and common isolation with a separate Aravis runtime. The expected timestamp blocker remained observable: rejected leases, zero Image callbacks and restored Start/Stop. This is not production image-delivery qualification. |
| Documentation and integrity | Doxygen generation and verification passed (one existing warning in unchanged GenTL input). Completeness, traceability, evidence index, pinned upstream and JSON integrity, proprietary-content and whitespace checks passed. |

All source execution here was synthetic, Fake/controlled loopback or recording
only. The stock-library TSan run is a compatibility check, separate from the
unsuppressed matrix. Hosted CI is separate from the local qualification result.

## R1 — Scheduling implementation traceability

Independent review of `1bb5dd78e1546025816c9e848b3bbb0b29a4940e` found five
references to a macro removed from the Scheduling implementation. The
[Scheduling inventory](../traceability/scheduling.json) now names the five
typed `SchedulingChannelImpl::registerMetadataCallback` overloads for
`TaskExecutingRep`, `SchedCreatedRep`, `UpdateTrackListResponse`, `TaskEvents`
and `ScanPerformanceReport`. Each reference was matched to its concrete
`Callback<ir::Payload>` definition; no obsolete macro references remain in
the inventory. No other Scheduling references needed correction. Refreshed
`origin/main` confirmed the same incorporated PR #94 merge listed above.

| Focused check | Result |
| --- | --- |
| MEL traceability | Passed with pinned upstream checkouts: 125 declarations verified, 13 negative controls rejected. |
| MEL completeness | Dashboard verified and 11 negative controls rejected. Unchanged: 94 applicable, 31 generic, 8 delegated, 19 partial, 26 stubbed, 10 unimplemented; functional 39/94 (41.5%), surface 65/94 (69.1%). |
| Documentation | Doxygen 1.14.0/Graphviz generation and site verification passed: 1,203 HTML pages and 124 source browsers, with only the [existing GenTL warning](../documentation-warnings.md). |
| Evidence index | 106 entries verified and 5 negative controls rejected. |
| JSON and pinned dependencies | Scheduling JSON parses; all 120 pinned upstream files and both pinned nlohmann/json 3.12.0 files verified offline. |
| Proprietary-content guard and Git whitespace | Passed. |

Git comparisons against the reviewed HEAD and the qualified commit above
show changes only to the Scheduling inventory and this validation record.
Production sources, headers, tests, qualification scripts, build and CI
configuration, dependency pins and completeness classifications are unchanged.
The original 21-gate qualification evidence is preserved. No CTest, sanitizer,
stress, native acquisition or relocation campaign was rerun for R1.