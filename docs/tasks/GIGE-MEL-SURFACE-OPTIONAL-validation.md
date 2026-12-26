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

NEGATIVE_CONTROLS_PENDING

## Qualification record

QUALIFICATION_PENDING
