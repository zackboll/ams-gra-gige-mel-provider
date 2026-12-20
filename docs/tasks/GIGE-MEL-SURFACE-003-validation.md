# GIGE-MEL-SURFACE-003 — Validation

## Deterministic regression

Baseline commit/tree are recorded in the [design](GIGE-MEL-SURFACE-003-design.md).
Raw evidence is under the feature worktree's ignored `build/surface-003/`.
`baseline/` retains the original source identity, test-only patches, logs and
isolated source worktree. The valid baseline experiment adds only the test,
gates and registration of the test target: the production dispatch/retirement
algorithm is unchanged. Earlier diagnostic setup errors remain in `run.log`,
`corrected-test-run.log` and `ordered-regression.log` (listener signature,
`ErrorOr::get` constness, and CTest option spelling, respectively).

The submitter is stopped with a determined result and a committed configuration
but before callback dispatch. The detach thread signals either that it has
reached the real drain with an outstanding reservation or that it has returned.
No delay or polling decides ordering. `baseline/ordering-result.log` (CTest
exit 8) records:

| Submission / retired recipient | Baseline drain | Baseline deliveries | Required after fix |
| --- | --- | --- | --- |
| ConfigSet / C2 | No | 0 of 1 | Drain; one C2 status |
| C2 CameraCommand / C2 | No | 1 of 2 | Drain; Image reply then status |
| C2 CameraCommand / Image | No | 1 of 2 | Drain; Image reply then status |
| Image CameraCommand / Image | No | 0 of 1 | Drain; one Image reply |

The baseline test checked valid ready futures, unchanged no-subscriber
behavior, and fixture device/backend cleanup before reporting failure. The
corrected probe checks the same ordering plus independent requests, last-owner
Control release, callback exceptions/reentry and no delivery to a retired
recipient. Readback and apply counts are checked against the SDK-free fixture.
The existing timing fixture covers backend exception, partial/quantized and
invalid/unavailable readback, actual Health reporting and retirement fences;
status counts and correlation are checked against those configuration outcomes.

## Replacement of the suppression expectation

The focused Debug probe passed after the fix (`logs/focused.log`). The initial
full Debug run (`logs/dev-first.log`, CTest exit 8, 83/84) failed only the old
`provider_contract` suppression assertion. Under the previous dispatch-time
policy, C2 CameraCommand entered the Image callback before attempting C2 status
admission. Detaching C2 while Image was held therefore found no C2 reservation,
returned immediately and prevented the later status. The test explicitly
required that outcome; the failure was not a new apply or readback failure.

The selected contract reserves both eligible replies with the determined result,
before releasing the operation lock. Image still runs first, but detach of C2
must drain the already-reserved status even if Image has not returned. The new
test holds Image and requires the detach thread's first observation to be entry
to the real drain with a nonzero reservation, not return from detach. It then
releases Image, which deliberately throws, and verifies that one matching C2
status follows Image and that detach finishes. The pre-dispatch tests above
independently cover both recipients and all three submissions. Watchdogs bound
the tests; elapsed time does not decide the ordering.

`provider_contract` retains the original final-owner assertion: the status
callback releases the last external Control and C2 owners, both objects remain
alive and keep-alive works inside the callback, then both expire and a retained
Image handle rejects configuration. The new test also releases the last
external Control owner while Image is held and verifies delivery of the reserved
C2 status and retirement of both attachments. Scoped reservation release
survives callback exceptions and increments the failure count without changing
the future or losing the next reply. Callback mutation and detach reentry are
rejected; supported keep-alive works. Registration remains first-wins with no
replay. Both callback slots are copied before either reservation is counted.

Both failure logs remain unchanged. SHA-256:

- `baseline/ordering-result.log`: `9526dae8f13f7e52c7ed52bdcd1113057ce07f04b7717667fbc4354f6c60f3b6`
- `logs/dev-first.log`: `849fdda6684a90692c20d34b2a170302e3511543e6208df6943636812e315b97`

## Local qualification — passed

The campaign tested commit `45d61dcafb49ee73abfde5f17270ef650b97f510`, tree
`0027b6726c3132a987d79d9f7711abdba0d31c70`. Before/after identities match and
the tree was clean. This validation note is a documentation-only follow-up;
the qualified code, tests and build configuration are unchanged. Refreshed
`origin/main` matched the tested commit's parent (`4f80ccf63194e89f8feae6cfb62e277a7a3bbce5`).

All 21 local gates returned 0. `candidate/terminal.txt` records
`TERMINAL_QUALIFICATION_EXIT=0`. Under `build/surface-003/candidate/`, per-lane
`*.cache`, `*-inventory.json`, `*-ctest.log`, `*-LastTest.log`, build logs and
gate exits retain the effective settings and outcomes. Every test in each full
inventory was matched to a passing result; none was skipped.

| Lane | Executed result |
| --- | --- |
| SDK-free GCC Debug, GCC Release and Clang Debug | 84/84 each, including both authority tests |
| SDK-free GCC ASan/UBSan and TSan | 84/84 each; no sanitizer diagnostics |
| Stock Aravis 0.8.36/native GCC Debug, GCC Release and Clang Debug | 99/99 each, including native agreement and qualification-delivery gates |
| Stock Aravis/native GCC ASan/UBSan | 99/99; no sanitizer diagnostics |
| Hosted-equivalent stock Aravis GCC TSan | 95/95; no sanitizer diagnostics; native and qualification factories off |
| Unsuppressed instrumented Aravis 0.8.36 / GLib 2.84.4 TSan | Fixed matrix 15/15 from 99 registered CTests; zero diagnostics; native children 11/11 plus Python orchestration 3/3; selected-timing analyzer and cleanup verified |

The response regression and both provider timing tests passed in all ten full
lanes. `candidate/matrix-evidence/` passed independent manifest verification.
The stock-library TSan result is a compatibility check, not the unsuppressed
matrix. Camera-dependent Aravis tests used only Fake cameras or controlled
loopback fixtures in an isolated network namespace. No physical camera was contacted.

- **Install:** SDK-free GCC Debug, GCC Release and Clang Debug installed MEL,
  stack and task consumers passed. Default and deployment-selected capture,
  multi-image capture, and mixed Float32/Mono16 examples passed.
- **Isolation and relocation:** common packages from SDK-free Debug and all
  three non-sanitized stock builds passed adapter-loader, dependency, installed
  content/symbol and external consumer checks. The relocated Release native
  package passed agreement admission/rejection with a separate Aravis runtime.
  The expected production timestamp blocker remained observable, with no Image
  callbacks in those negative cases.
- **Docs and integrity:** documentation build and navigation/publication checks
  passed (one warning in unchanged GenTL Doxygen input). Vendoring, JSON,
  proprietary-content, whitespace, completeness, traceability and evidence-index
  gates passed. Hosted CI is separate from these local results.

## Scope and completeness

The production diff does not change device application or readback logic,
timestamp policy, backend interfaces, or configuration schemas. CameraCommand
still uses a steady host response timestamp, not input time or a device clock.
The fixture checks apply/readback counts, no mutation on prevalidation failure,
and publication of actual partial-readback state. BIT retains dispatch-time
admission.

The completeness overlay upgrades only `C2Channel.cb-CommandStatus` to
`IMPLEMENTED_GENERIC`; Image response remains `IMPLEMENTED_GENERIC`. Camera
commands and ConfigSet remain delegated; both inherited buffer operations remain
partial. See the [dashboard](../mel-completeness.md): 31 generic, 8 delegated,
21 partial, 24 stubbed, 10 unimplemented; functional 39/94 (41.5%) and surface
63/94 (67.0%). This does not qualify backend/device behavior beyond the existing
profiles or change BIT, native acquisition, or production timestamp scope.