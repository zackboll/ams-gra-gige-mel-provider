# GIGE-MEL-SURFACE-OPTIONAL — Validation

## Source and scope

The [design](GIGE-MEL-SURFACE-OPTIONAL-design.md) starts from the PR #104 merge
`452075e33399ff80089dcd83515b2d09d35363a9`, tree
`d8a0fd39a1e32fb85dfddce9288dc72f7c01a22f`. The tests use the SDK-free recording
topology plus the synthetic Stack and task recordings. No camera, calibration,
protection, erase, NUC or detection source is contacted, implemented or
simulated. Evidence is retained under
`build/surface-optional/` in the task worktree (not committed).

## Focused regressions

> **R1:** review found that this registration's `PASS_REGULAR_EXPRESSION` ignored
> the exit status, and that two witnesses swallowed gate failures. Both are
> corrected, with fresh evidence, in the
> [R1 record](GIGE-MEL-SURFACE-OPTIONAL-R1-validation.md); the results below
> are for the reviewed registration.

`provider_optional_metadata_lifecycle` (new CTest, `provider_multistream_tests
optional-metadata`, 30 s timeout, completion marker required) covers every
typed overload: C2 `CalibrationConfiguration`, `CameraProtectCmdResp`,
`CalibrationStatus`; Image `CandidateObjectMessage`,
`CandidateObjectPreProcMessage`, `NUC_TempData`.

- `live_rejection`: exact discovery and attached metadata sets (no
  `CameraProtectCmdResp` or candidate enumerators; no invented values for the
  three types without one). Empty and nonempty callables return
  `NotSupported` three times over, before enable, while enabled and after
  disable. A shared-ownership sentinel proves that no callable is invoked or
  retained, and repeated registration never yields duplicate-slot `Fail`.
- `lifecycle_and_reentry`: `Fail` from admitted C2 and Image callbacks for the
  same and an independent runtime. `Fail` from a callback while detach holds
  the operation mutex and waits for that callback (observed at the
  `detach_waiting` seam, so the rejection takes no operation lock). `Fail`
  on detached handles and `NotSupported` on the replacements. After
  manager-first retirement, the Control-owned attachments still return
  `NotSupported`; after Control retirement every retained handle returns `Fail`.
- `control_retiring`: Control has expired while its destructor is held stopping
  an earlier Image. The later Image and C2 attachments, not yet individually
  detached, return `Fail`; the gate is released and the retirement joined.
- `no_side_effects`: a genuinely delivered Stack product and an Image frame
  are both held by the application while Image acquisition runs. Repeated
  rejections change no device open/close/read/apply, stream, Stack/task
  open, navigation, source ownership, Stack stop request, `CommandStatus`,
  delivery/rejection counters, configuration generation/validity, acquisition
  state or BIT faults. Held bytes are unchanged and both buffers are then
  released explicitly.

The shared `recording_multistream::Device::open_stacked_images` fixture now
records the opened generation (as `recording_stack::Device` already did), so
a delivered Stack product is admitted. No production stack behavior changed.

The existing C2 command contract was run unmodified: the
`provider_contract` C2 unsupported scenarios, `provider_status_admission` and
`native_loader_c2_unsupported`. No missing assertion was identified.

## Baseline failure and negative controls

On the unchanged merged production source, with only the new test, its include
and the CTest registration, `provider_optional_metadata_lifecycle` failed at the
intended lifecycle assertion (CTest exit 8, 0.00 s):

```text
optional metadata [reentry]: mel::CalibrationConfiguration empty registration returned NotSupported, expected Fail
```

Evidence: `build/surface-optional/baseline/lifecycle.{log,xml,exit,identity.txt}`.
The fixture setup and live-rejection stages had already passed.

The first full corrected Debug run
(`build/surface-optional/focused-attempt1/`, 90/91) failed the new test at a
fixture wait. The shared recording backend did not stamp the opened Stack
generation, so the provider correctly rejected the fixture's Stack product. That
failure was in the test fixture, not the rejection contract, and is retained
above. After the fixture correction, `focused-r2/` passed 91/91.

The disposable negative-control runner (`build/surface-optional/negative-controls.py`)
extracts a `git archive` copy of the candidate, never the worktree. It first
rejects its own self-test samples: missing mutation, unexpected pass, unrelated
assertion, wrong test, compilation failure, JUnit timeout, runner timeout,
missing and malformed results. Then, on one Debug build, it requires:

| Run | Mutation | Required result |
| --- | --- | --- |
| `positive` | none | CTest 0 with the completion marker |
| `unconditional-helper` | `reject_unadvertised_metadata` returns `NotSupported` unconditionally (the merged-baseline policy for all six) | CTest 8, `[reentry]: mel::CalibrationConfiguration … expected Fail` |
| `unconditional-image` | Only the three Image overloads return `NotSupported` unconditionally | CTest 8, `[reentry]: ir::CandidateObjectMessage … expected Fail` |
| `retained-callable` | `NUC_TempData` stores the callable in a static, otherwise correct | CTest 8, `[non-retention]: ir::NUC_TempData callable invoked 0 times, use_count 2` |
| `restored` | none, after a byte-identical restoration check | CTest 0 |

No mutation touches the callback reservation counter or admission, and every
scenario releases its gates through scope guards. Preflight on the
pre-documentation commit `944a2cf0e46c11f87b95c37b46590d2f3053d240` met every
requirement (`build/surface-optional/negative-preflight/`). The qualification
campaign reruns these controls on the immutable candidate.

The first docs/integrity preflight on candidate
`ac5b2c1285ad95cc3762fa844626a39594b0339f` stopped at
`check_mel_completeness.py --self-test`: the backlog contained a second
`GIGE-MEL-SURFACE-OPTIONAL` heading next to the existing follow-up entry. That
duplicate was a documentation defect. The status text moved into the existing
entry and a new candidate was committed. The first attempt is retained under
`build/surface-optional/preflight-attempt1/`.

## Qualification record

The qualified candidate is `10febcff3743c463bcd755a3ed881cc44969226d`, tree
`c5f461024c4b4f188c7df8253edb2878a2129e4d`. Its parent chain from the baseline
PR #104 merge `452075e33399ff80089dcd83515b2d09d35363a9` contains only this
task. The supervised service `gige-surface-optional-qualification.service`
(invocation `230985a81dff429297d722a76f445e23`) ran from 2026-12-26 13:23 to
14:28 -05:00 on a clean worktree. It recorded `TERMINAL_QUALIFICATION_EXIT=0`,
and every gate recorded identical before and after identities. Debian 13 x86-64
(Linux 6.12.122), GCC 14.2.0, Clang 19.1.7, CMake/CTest 3.31.6, Ninja 1.12.1,
Doxygen 1.14.0, stock Aravis 0.8.36. Every lane used `-j1` CTest with
`halt_on_error=1`; ASan lanes also used `detect_leaks=1`.

| Gate | Result |
| --- | --- |
| integrity | Pass on the candidate: ancestry, whitespace, unchanged `third_party`/CI, bounded changed paths, no macro or header reference, vendor/JSON/proprietary/evidence/traceability/completeness checks and self-tests, totals asserted, `completeness.json` unchanged |
| documentation | Pass: 1208 HTML pages, exactly 3 unchanged Doxygen warnings, 118/118 rendered evidence rows at exact original URLs |
| negative-controls | Pass: runner self-test plus positive, three mutants (exit 8 at their intended lines) and byte-identical restoration on the candidate |
| dev, release, clang, asan, tsan (SDK-free) | 91/91 each, all run and passed, none disabled or skipped |
| installed-dev, -release, -clang | Pass: installed, stack and task consumers plus examples (`capture_one`, `capture_multi`, `capture_mixed`) |
| installed-profile-sdk | Pass: standalone CMake import, identity and module hashes |
| installed-static-defects | Pass: relocated, sandboxed source build, no SDK in include/loader closure |
| stock-dev, stock-release, stock-clang, stock-asan | 106/106 each |
| stock-tsan (hosted-equivalent) | 102/102 |
| isolation-dev, -stock-dev, -stock-release, -stock-clang | Pass: no Aravis symbols in installed binaries; consumer built and ran without `PKG_CONFIG_PATH` |
| instrumented | 15/15 matrix targets PASS, 0 sanitizer reports, 11 E3 native children, analyzer validated (unsuppressed instrumented Aravis/GLib, GCC 14 TSan) |
| matrix-independent | Pass: 149 evidence files (147,016,416 bytes) verified against `MANIFEST.sha256`; recorded verdict PASS |
| relocated-native | Pass: relocated native factory, profile modules, admission/policy rejection and isolation (the expected missing-SDK dlopen diagnostic is asserted) |
| verify | Pass: every gate exit and identity, ledger order, retained failures, preflight and negative-control hashes |

Every inventory matched the exact expected names: the prior SURFACE-OPTICS-R1
inventory plus `provider_optional_metadata_lifecycle`. The required set includes
`provider_status_admission` and `native_loader_c2_unsupported`, so the
unchanged C2 command contract ran in every lane. The adapted driver changes
only paths, the baseline, expected counts, this task's controls and new
assertions. No existing check was removed or weakened. The reused originals are
hashed in `build/surface-optional/reused-from-optics-r1.sha256`.

## Completeness

Unchanged: 94 applicable, 32 generic, 8 delegated, 18 partial, 26 stubbed, 10
unimplemented; functional 40/94 (42.6%), surface 66/94 (70.2%); classification
delta zero. `docs/traceability/completeness.json` is byte-identical to the
baseline. The list of rows with no cited contract test drops from 13 to 10
only because the three Image rows now cite `provider_optional_metadata_tests.inc`.

## Limitations and follow-up

- `GIGE-MEL-SURFACE-CAMERA-RESP-LIFECYCLE` (open): on fixed products, the legacy-only Image
  `CameraCommandResp` registration still returns `NotSupported` before lifecycle
  checks. It is not one of the six corrected registrations.
- All evidence is SDK-free, simulated transport or the instrumented software matrix.
  No physical or production camera was contacted. Nothing here qualifies
  calibration, protection, erase, NUC, LF status, candidate detection, Track,
  Instrumentation, Cognex timestamp provenance or hardware Health/BIT; those
  blockers are unchanged.
