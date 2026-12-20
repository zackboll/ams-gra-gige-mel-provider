# GIGE-MEL-SURFACE-INSTR — Validation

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
results are neither repeated nor claimed for this revision. The reference
camera remains `TIMESTAMP_PROVENANCE_BLOCKED`.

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

## Completeness disposition

| Operation | Before | After | Reason |
| --- | --- | --- | --- |
| `InstrumentationChannel.destroy` | `UNIMPLEMENTED` | `UNIMPLEMENTED` | There is no admitted object to retire. |
| `InstrumentationChannel.InstrumentationLevelCmd` | `UNIMPLEMENTED` | `UNIMPLEMENTED` | No entry point or authority for recording scope and meaningful report contents. |
| `InstrumentationChannel.cb-InstrumentationReport` | `UNIMPLEMENTED` | `UNIMPLEMENTED` | No entry point or reporting trigger/correlation contract. |

Denominator remains 94. Functional stays **39/94 (41.5%)** and surface stays
**65/94 (69.1%)**. `Control.attachChannel` remains partial; Track, Stack and
all unrelated rows/exclusions are unchanged.

[98]: https://github.com/zackboll/ams-gra-gige-mel-provider/pull/98