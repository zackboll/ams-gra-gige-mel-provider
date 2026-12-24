# GIGE-MEL-SURFACE-MISSION-R2 — Aravis Fake receive qualification

## Retained failures and comparison sources

The [SURFACE-002 failure](GIGE-MEL-SURFACE-002-validation.md#retained-attempts-and-open-findings)
and R1 stock TSan failed the same odd-frame assertion. R1 was
`cb81280eba4c27a596bef82b472319fe044acf68` (tree
`bd005c7fbcf739f040ba0568c7b02fc6355d4d55`), 98/99 CTests passed,
`TERMINAL_QUALIFICATION_EXIT=8`. Both historical assertions omitted the actual
receive result. Neither failure is a sanitizer finding. The original mission
documentation failure is a separate defect, reproduced and corrected in
[R1](GIGE-MEL-SURFACE-MISSION-R1-validation.md). The original and R1 evidence
roots remain unchanged; `build/surface-mission-r2/retained-failures.sha256`
records their terminal, diagnostics, JUnit and identity hashes as applicable.
The SURFACE-002 stock TSan log hash is recorded separately under `diagnostics/`.

Refreshed main was PR #101 merge `f647d1839d81e1bcddbc4a0b17ea3b35cc4c3dde`
(tree `6e44b507786aae8000b0becd163fa1c5378f4e5b`). Separate archived source copies
of main and R1 used GCC 14.2.0, stock Aravis 0.8.36 and system GLib; the TSan
configuration matched the failed lane (Debug, no native factory, no hardware,
unchanged stock test suppressions). Loader paths and hashes agree across the
comparison. The failing executable links the Aravis test support, adapter and
selection, **not** the MEL provider. The fixture, selected profile, adapter and
settings affecting this executable are unchanged between the two revisions. The
Stack LOS3D guard is not on this execution path. Prior QA-005 observations
motivated inspecting actual progress and cleanup rather than assuming causality
from a later pass; those transport findings do not diagnose this Fake failure.

## Bounded observations and failure mechanism

The disposable diagnostic patches recorded actual rates, start and acquisition
register, allocated buffers, timed pops, borrowed SDK queue lengths, decode
status, payload size, native and presented frame IDs, receive time/result, and
available retirement counts. Static profile policy logging recorded layout and
parity decisions; for the dynamic variant, matching decode and returned policy
diagnostics or accepted frame ID establish the exercised decision. Hooks did not
replace SDK buffers. Log I/O, native readbacks and observations can perturb
scheduling: these runs are behavioral diagnostics, not timing measurements or
qualification retries.

| Diagnostic comparison | Main static / dynamic | R1 static / dynamic |
| --- | --- | --- |
| Stock TSan, four runs each | 4/4 and 4/4 pass | 0/4 and 1/4 pass |
| Ordinary Debug, four runs each | 4/4 and 4/4 pass | 4/4 and 4/4 pass |
| Stock TSan, one run each with one competing worker on a single CPU | Both fail | Both fail |
| First Fake worker wait delayed 230 ms, one per mode and variant | Both fail in both modes | Both fail in both modes |

The uncontrolled R1 TSan failures actually returned generic receive timeout
(error code 6), with successful start, 20 Hz readback, four allocated buffers
and zero decode hits. The timer elapsed 162–227 ms; the snapshots had three
input buffers and no output buffer (one buffer was not on either queue at the
observation). No profile decision was reached. In passing samples a real
successful SDK buffer was decoded and changed to ID 1; the layout admitted it
and the profile rejected it. The next accepted lease carried an even ID. Under
bounded contention, main reproduced the same assertion with zero decode hits.
The controlled delay showed the same failure even in ordinary Debug. The
pinned Fake SDK starts its producer separately from `AcquisitionStart` and
fills a buffer before enqueueing it. Configuring 20 Hz and successfully starting
the stream do not establish that any output is ready when receive starts.

The reproduced defect is the test's missing fixture-readiness condition. These
observations cannot establish what delayed the worker in the two historical
failures, nor are they evidence of a data race or incorrect adapter behavior.

## Correction and controls

**Path A, test-only.** Observe a nonempty SDK output queue through the existing
stream-created hook before the selected profile's first receive. The fixture
wait is predicate-based and bounded at two seconds; it neither pops a buffer
nor retries receive. Keep the 150 ms rejection and 500 ms valid-receive budgets.
Require a decoded, successfully filled buffer with forced ID 1, a timeout after
rejection and the exact profile-specific reason. Report the actual unexpected
result. Preserve the subsequent genuine even frame, retained payload, native
ownership, state retirement and module unload checks. No production logging,
SDK change, sanitizer change or timeout-default change.

With the 230 ms startup delay, both corrected variants passed. In separate
controls, withholding initial output beyond two seconds failed with the
fixture-readiness diagnostic, and changing each variant's actual profile to
accept the forced-odd frame failed with `selected profile delivered forced-odd
frame 1`. The initial dynamic control that changed only the static policy was
retained as a non-mutation witness; the dynamic negative control changed the
module's own policy in the disposable copy. No control changes are shipped.

## Integrated qualification ledger and affected inputs

Only `tests/aravis_stream_contract.cpp`, the backlog paragraph, and this record
change from R1. The corrected clean candidate commit and tree are captured in
`build/surface-mission-r2/corrected-candidate.identity.txt`; the exact file
inventory and per-gate identity records are retained alongside it. No installed
package, source-level SPI, profile identity input, suppression, production
source, CMake registration or dependency pin changes.

| Gate group | Evidence scope |
| --- | --- |
| Original documentation and R1 stock TSan | Failed; excluded from passing evidence. R1 corrected documentation passed and is retained as historical evidence. |
| SDK-free GCC Debug/Release, Clang Debug, ASan/UBSan and TSan | R1: the changed translation unit is not built or registered; SDK-free inputs and 88-test inventories unchanged. |
| Mission negative controls | R1: only `provider_mission_tests` is built and run in the two disposable mutations; inputs unchanged. |
| Installed Debug/Release/Clang consumers and examples; profile SDK | R1: installed targets, generated profile identity inputs, independent consumers, and assertions are unchanged. The Aravis contract executable is not installed. |
| Package isolation (SDK-free Debug; stock Debug/Release/Clang) | R1: checks unchanged provider/install outputs and `aravis_adapter_tests`, not the changed executable. |
| Stock native Debug/Release/Clang/ASan | R1's other 102 tests per configuration have unchanged inputs. R2 rebuilds and executes the full 19-scenario `aravis_stream_contract` for each; inventories are checked against R1 before retaining results. |
| Stock Aravis TSan | R2 executes the entire 99-test hosted-equivalent inventory; the failed R1 assertion is not replaced by a focused result alone. |
| Instrumented TSan | R2 executes the full existing 15-target unsuppressed matrix and independently verifies the evidence. |
| Relocated native install, documentation, integrity and integrated verification | R2 executes fresh. The ledger records gate revision, result and justification; it counts no failure or diagnostic run as a pass. |

Track remains Path C, unadvertised and unattached without authoritative
semantics. Stack discovery remains source-gated; LOS3D is `NotSupported` on a
live attachment and `Fail` on reentry, unavailable Control or detach, with no
retained callback. Acquisition, buffer ownership and the corrected evidence
table are unchanged. Completeness remains **94 applicable**, **40/94 (42.6%)
functional**, **66/94 (70.2%) surface**. No physical camera was contacted.
