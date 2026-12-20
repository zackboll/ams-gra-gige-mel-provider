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

The host, policy archive and external module each compile a build identity.
They hash canonical interface-header bytes in the same order, including all
optional companions and the LOS header reached through `backend.hpp`. The
installed package supplies a generator, template and small link-check source,
not a generated host identity. The archive's object defines a hidden C++
symbol keyed by its compiled identity. The module helper compiles a reference
to the identity derived under the module's own settings. The linker must find
that symbol in the actual archive selected by the imported target, including
when CMake falls back to a differently named configuration. The native loader
still compares the module descriptor's independently built identity with the
host's before creating a profile.

Identity covers actual compiler and standard-library macros, CMake build type
and global/configuration flags, and the supported sanitizer setting. It does
not audit arbitrary target/source options, toolchain wrappers or linker
overrides, which authors must not use to change the matched ABI. Paths do not
enter the identity. The discovery version, descriptor shape, interface version
and pins are unchanged. R2 changes the identity format: rebuild the provider
development package, Cognex and external modules together. Neither the link
check nor descriptor validation authenticates trusted executable code.

The example is one C++ file, with read-only model admission and a narrower
complete-request rate policy. It delegates standard aliases, ROI/exposure
configuration, fresh readback, preflight and frame validation. Test-only code
provides the alias-only camera, records actual wire writes and can quantize
exposure. The example contains no test instrumentation, clock or SDK code.

The installed qualification mounts system tools and work scratch containing
the copied project/package in the build namespace, checks distro CMake, Ninja
and C++20 compiler/linker support there, and inspects imported target,
compiler, dependency and ELF data, and observes the ordinary relocated native
factory over the loopback fixture. Flag, closure, archive configuration and
missing archive identity mismatches are rejected at link. The existing loader
tests exercise the independent module-to-host validation. Focused existing negative, ownership, retirement and
Cognex tests remain in their existing lanes. No production time authority or
new MEL operation is inferred from installed-profile authoring.