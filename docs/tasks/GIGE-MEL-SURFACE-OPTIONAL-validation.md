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

QUALIFICATION_PENDING
