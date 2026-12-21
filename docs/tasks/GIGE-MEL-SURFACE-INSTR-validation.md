# GIGE-MEL-SURFACE-INSTR — Validation

**Instrumentation implementation: `BLOCKED_PENDING_UPSTREAM_SEMANTICS`.**
**Local qualification of the audit and no-source regression: `QUALIFICATION_PASSED`.**

## Baseline and affected inputs

Refreshed `origin/main` at commit `3daa76bba7b3f3ca85fe5259e6322828beb46058`,
tree `57a0126f739e691eb5caecce4ea959fc14eda7df`, including merged [PR #98][98].
The delivery branch is `feature/gige-mel-surface-instr` in a dedicated worktree.
The [design audit](GIGE-MEL-SURFACE-INSTR-design.md) selects Path C. The pinned
IR/Common declaration trees, including the three Instrumentation headers
outside the installed closure, were reviewed in independent upstream Git
checkouts. No camera, camera SDK or proprietary detector data was used.

Only one SDK-free test translation unit and documentation/traceability inputs
are affected. No production source or header, build/install definition,
workflow, dependency/manifest, timestamp, acquisition, or module ABI input
changes from the baseline. The new assertions are limited to the current
absence boundary; there is no new executable provider behavior. Full native,
historical unsuppressed Aravis/GLib matrix, install/relocation and physical
campaigns are not local regression gates for this delta. Their earlier
results are neither repeated nor claimed for this revision. No full SDK-free
suite or sanitizer configuration was run in this focused campaign. The
reference camera remains `TIMESTAMP_PROVENANCE_BLOCKED`.

## No-source regression

The existing `provider_frame_buffer_isolation` test checks the Instrumentation
type and metadata enumerator at Control discovery and on attached Image or
Stack, C2, Health and Scheduling. It attempts Instrumentation attachment with
an empty identity and with each existing channel's identity plus a listener.
It repeats the rejection while Image or Stack owns acquisition and the service
holds a delivery. It checks that no listener ownership or delivery resulted,
that discovery remains unadvertised, and that held bytes and explicit release
are preserved. Existing frame-source start and task-ownership checks remain.
No typed Instrumentation request or callback registration can be tested on a
missing channel; these assertions are not evidence for the three operations.

## Executed local qualification

The original campaign on 2026-12-20 ended `QUALIFICATION_PASSED` with all 18
gate exit records equal to 0. The qualified candidate was commit
`2810e18cbe2638449bd721221dfc8ece1e9a1cfa`, tree
`9cc9e2f739d840bce99275cb0f022f5dcc877c32`. Delivery adds this validation record
update only; the test translation unit and all production inputs are identical
to the qualified candidate. The PR records the delivered commit/tree and the
hosted check status is reported separately.

| Gate | Observed result |
| --- | --- |
| SDK-free GCC 14.2 Debug, Debian 13 | Configured and built the focused targets. CTest inventory verified nine selected tests; **9/9 passed**, serially: `provider_contract`, `provider_task_scheduling`, `provider_scheduling_rejections`, `provider_non_frame_buffers`, `provider_frame_buffer_isolation`, `provider_stacked_image`, `provider_discovery_publication`, `provider_status_admission`, and `provider_configuration_response`. |
| Negative control (separate detached worktree) | Deliberately advertised `InstrumentationReport` on Health without adding a source. The unchanged `provider_frame_buffer_isolation` failed on the new metadata-absence assertion (CTest exit 8, expected). This is a witness for that assertion, not a positive Instrumentation path. The mutation was not delivered. |
| Traceability and completeness | Independent IR/Common checkouts verified against the pins; 125 declaration dispositions reconciled. Generated dashboard matched the existing totals. Traceability rejected 13 negative controls; completeness rejected 11. |
| Evidence, dependencies and affected inputs | Evidence index validated 109 entries and rejected five negative controls. Verified 120 pinned upstream files and two pinned nlohmann/json files. Proprietary-content, affected-input and whitespace gates passed. |
| SDK-free documentation | Doxygen 1.14.0 site check validated 56 authored guides, 1,202 HTML pages and 125 source browsers. Only the existing [GenTL warning](../documentation-warnings.md) was reported. |

The original per-gate logs, exit codes, configured test list, expected-failure
log, source identity and terminal indicator are retained locally under the
feature worktree's `build/surface-instr/qualification/`. No completed gate was
restarted and no duplicate campaign was run for the record update.

## Completeness disposition

| Operation | Before | After | Reason |
| --- | --- | --- | --- |
| `InstrumentationChannel.destroy` | `UNIMPLEMENTED` | `UNIMPLEMENTED` | There is no admitted object to retire. |
| `InstrumentationChannel.InstrumentationLevelCmd` | `UNIMPLEMENTED` | `UNIMPLEMENTED` | No entry point or authority for recording scope and meaningful report contents. |
| `InstrumentationChannel.cb-InstrumentationReport` | `UNIMPLEMENTED` | `UNIMPLEMENTED` | No entry point or reporting trigger/correlation contract. |

Denominator remains 94. Functional stays **39/94 (41.5%)** and surface stays
**65/94 (69.1%)**. `Control.attachChannel` remains partial; Track, Stack and
all unrelated rows/exclusions are unchanged.

To unblock implementation, obtain an authoritative Normal command example
that says what is recorded, how the consumer obtains or interprets it, and
when the report callback fires relative to the typed future. Passing local
qualification does not resolve that semantic dependency.

[98]: https://github.com/zackboll/ams-gra-gige-mel-provider/pull/98