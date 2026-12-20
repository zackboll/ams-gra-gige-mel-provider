# GIGE-MEL-INTEGRATE-001 — Installed matched-profile authoring design

Incorporated refreshed `origin/main` `74da88832c249d5275664def9ebbcfa066cdb1e0`,
tree `125fab1c05ae0f42e4853d1705175e9240da1971` (PR #95 is in main).

## Boundary and packaging

Previously, both the independent test example and the standalone Cognex build
required `GIGE_MEL_SOURCE_ROOT`, took the checkout's private `src` include path,
and recompiled provider `.cpp` files. This did not allow a separately maintained
profile to build from just packaged artifacts.

The `GigeMelProfileSDK` CMake config exports `gige_mel::profile_sdk` and
`gige_mel_configure_profile_module`. `include/gige_mel/profile/` contains the
canonical matched C++ declarations: profile/state, typed features, frame and
transport facts, monochrome policy, module descriptor and optional companions.
The policy archive contains the same snapshot, apply/readback, preflight and
frame-validation definitions used by the host. It has no include or link-time
dependency on a camera SDK, MEL implementation or provider library. Native
receive-side payload and buffer-pool helpers stay outside it. The Cognex
standalone build uses this package; the provider project's independent Cognex
sub-build uses a build export of that same target, not a second implementation.

The module author owns camera policy, not the device, acquisition, or MEL.
The ordinary native factory still resolves one explicit trusted module and owns
adapter composition. The common provider continues to translate MEL, manage
channels, dispatch callbacks and own its buffers. Custom backend embedding is
unchanged and no arbitrary backend plugin or stable ABI is added.

## Matching, ownership and testing

Host and external project hash canonically installed header bytes in the same
order, including all optional companion interfaces and the LOS header reached
through `backend.hpp`. The package supplies a generator and template, not a
generated host identity. Identity also includes the actual compiler's macros,
CMake build/configuration flags, and applied sanitizer selection. Relocation
and installation paths do not enter the identity. The discovery version,
descriptor shape and interface version remain unchanged. The changed closure
requires rebuilding pre-INTEGRATE-001 modules; loader compatibility and pins
are unchanged. Neither the descriptor nor the identity authenticates code.

The example is one C++ file, with read-only model admission and a narrower
complete-request rate policy. It delegates standard aliases, ROI/exposure
configuration, fresh readback, preflight and frame validation. Test-only code
provides the alias-only camera, records actual wire writes and can quantize
exposure. The example contains no test instrumentation, clock or SDK code.

The installed qualification mounts only system tools, work scratch and the
copied project/package in the build namespace, inspects imported target,
compiler, dependency and ELF data, and observes the ordinary relocated native
factory over the loopback fixture. Independently compiled flag and closure
mismatches are rejected. Focused existing negative, ownership, retirement and
Cognex tests remain in their existing lanes. No production time authority or
new MEL operation is inferred from installed-profile authoring.