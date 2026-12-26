# GIGE-MEL-SURFACE-OPTICS — Validation

## Source and scope

[Path A](GIGE-MEL-SURFACE-OPTICS-design.md) starts from PR #103 merge
`49b7f31523e0a5cff5612232d0f3620a5d1d5735`, tree
`70e857b963c490a718abe6d80ed3a0dc082a409d`. The tests use inert recording and
external fixture data. No physical camera optics, production calibration,
motion, synchronization or timestamp changes are qualified.

## Focused regressions

- `provider_static_optical_metadata`: disconnected metadata and acquisition
  policies; required source facts, nonempty lists, bounds, reasons, size/count,
  order, duplicate rejection and known-empty vs unknown; fixed timing exclusion;
  independently owned storage and product isolation across a shared receiver.
  Registration before and during enable, inline dispatch, callback reentry and
  exception containment, exact delivery count, detach drain, replacement and
  held frame survival. Existing legacy known-empty tests remain in
  `provider_contract` and the backend portability suite.
- `provider_optical_metadata_lifecycle`: DistortionMap, Quaternion and Image
  LOS3D non-retention, live and invalid context precedence, same/cross-Control
  reentry, manager-first and Control-first retirement, and unavailable Control
  before the second attachment detaches. No capability/work is added.
- `tests/install_static_defects`: independent SDK-free static backend/profile
  library and MEL consumer built against an installation. The backend selects
  a plain or opt-in device and supplies typed calibration facts, not MEL.

## Baseline and retained failures

`build/surface-optics/baseline/lifecycle.log` retains the initial test-fixture
failure (default navigation report invalid; CTest 8). With a structurally valid
report, `lifecycle-r1.log` and `lifecycle-r1.xml` retain CTest 8 on unchanged
production: optical registration returned `NotSupported` in a provider
callback; the test's completion check `reentry_checked` failed. The first
corrected focused run also retained a fixture failure: its FOV companion
returned zero for intentionally zero-offset rasters. The fixture now supplies
an independent, positive FOV value on the static test route. No production
FOV policy or assertion was changed to make that fixture admissible.
The first standalone build also exposed a missing direct `ImageListener.h`
include in the MEL consumer (`focused/installed.log`); the SDK-free profile
itself compiled. The consumer now includes the declaration directly.

## Qualification record

The initial campaign under `build/surface-optics/candidate/` failed at the
no-reservation control. See the [R1 record](GIGE-MEL-SURFACE-OPTICS-R1-validation.md)
for the retained failure, diagnosis, corrected test and continuation of local
qualification. No unexecuted checks, hosted CI or physical source are claimed.
The denominator is 94, functional 40/94 (42.6%), surface 66/94 (70.2%).
`BadPixelList` remains PARTIAL; the three lifecycle corrections remain STUBBED.