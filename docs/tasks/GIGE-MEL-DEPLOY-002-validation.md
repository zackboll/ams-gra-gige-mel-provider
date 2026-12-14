# GIGE-MEL-DEPLOY-002 — Validation

## Source and scope

- Fetched starting `origin/main`: `762edc081fca0e22f0de6fefa1c2a45b4fc51c12`,
  tree `63f41902de771cfdaf1c464ae312fe0a0c32a621` (PR #83).
- Local host: Debian 13 x86-64, Linux 6.12.121, GCC 14.2, Clang 19.1, stock
  external Aravis 0.8.36. The PR records tested commit/tree and final HEAD.
- No physical camera contacted. No production timestamps, native MEL Image
  publication, camera firmware or optics qualified.

## Offline deployment evidence

`scripts/qualify_native_install.py` stages the default install separately from
the two explicit components, moves the prefix, then builds a copy of the
standalone consumer with SDK search/runtime environment removed. A tests-disabled
GCC Release build was used. The external Aravis runtime used for execution was
separate from the configure-time SDK path. Evidence printed by the runner:

- `readelf -d`: `.so.0.1.0` through `.so.0`/`.so` relative symlinks, distinct
  SONAMEs, no RPATH/RUNPATH and no common/native cross-dependencies. The native
  DSO needs `libaravis-0.8.so.0` and the applicable GLib libraries; the common
  needs none of them. Cognex has no provider or SDK dependency.
- `nm -D --defined-only`: three upstream factory names and only the public
  provider C++ functions in the native DSO; only the existing discovery symbol
  in the Cognex module. Independent exact-signature `dlsym`/`dladdr` confirms the
  factories belong to the requested relocated library.
- `ldd` and `LD_DEBUG=libs`: external Aravis `libaravis-0.8.so.0.8.36`, relocated
  native DSO and relocated Cognex module. The runner reports resolved paths and
  SDK SHA-256 (local Aravis:
  `bf5667c734abbb235c7e4f1a79811274b0b0469cf2f183800c23482a2c60bda1`).
  No provider build artifacts, original stage paths, unexpected
  package files, or SDK discovery in consumer configuration. The ordinary
  install remains common-only; the existing isolation verifier is unchanged.
- In separate processes the common DSO delivered legacy and named synthetic
  images and rejected native rows with or without modules. The native DSO
  delivered a named synthetic Image and selected Aravis with both built-in and
  Cognex profiles. Native checks looked up Control/Buffer and saw empty pre-init
  capabilities; **never** called native `Control::init`. Unavailable backend,
  mismatched profile, and stale pre-relocation module path failed without fallback.
  Image tests registered host storage, checked its delivered address and context,
  copied the Mono8 image, released each delivery, and observed reuse of the
  single slot before disable/unregister/detach.
  A separate directly linked consumer also delivered synthetic Image using only
  `gige_mel::provider_native`; its ELF dependency names the native SONAME, not
  the common provider.
- With no SDK environment, native `dlopen` failed at `libaravis-0.8.so.0`, even
  for synthetic. No factory call or change of provider followed.

## Configuration and module contracts

- `deployment_contract` validates v1 and v2, including bound and decoded
  paths, invalid later rows before construction, exact IDs, no Float32
  agreement and the reserved name. The existing recorded init test preserves
  exact ID binding and no pre-init open.
- `deployment_modules_common` confirms no external loading in the SDK-free
  factory. `deployment_modules_aravis` tests the native factory with independent
  test modules: missing file, wrong discovery, malformed descriptor, identity
  mismatch, erroneous factory, canonical ID mismatch, backend mask mismatch,
  built-in override, synthetic and unavailable adapter. The fixture records
  zero loads for nonselected modules and structural errors. Two manager lookups
  each create a fresh selected profile in addition to the loader probe; config
  replacement does not change either. Their destroy callbacks run separately,
  with module finalization only after the last one retires.
- Existing `dynamic_profile_module_contract`, Cognex policy, Aravis Fake/loopback,
  profile navigation and FOV tests remain the evidence for independent opened
  state, companions and controlled SDK lifecycle. The new installed tests
  exercise artifact composition, not an open native source.

## Regression coverage and limitations

The SDK-free Debug and ASan/UBSan suites each passed 74/75 initially, with
different assertions in the unchanged `gvcp_single_owner` loopback test while
other builds were active. Both passed a focused rerun; no sanitizer issue was
reported. Focused v2, module and prior loader contracts passed on ASan/UBSan.
SDK-free TSan passed 75/75. Aravis-only Debug passed 88/88, including the Aravis
Fake and loopback lifecycle tests. SDK-free GCC Release and Clang Debug passed
75/75 each. All use the ordinary regression gates.

Invalid install option combinations were rejected, as was the local
TSan-instrumented Aravis prefix when configuring native installation. A separate
build with `GIGE_MEL_BUILD_NATIVE_FACTORY=ON` and both install options left OFF
installed only the original common binaries and package.
The pinned upstream/JSON bytes, traceability, qualification index, proprietary
content guard and Doxygen 1.14.0 checks passed (existing GenTL
`with_registers` warning only).

Local Pleora files are from the earlier mirrored fixture setup with no confirmed
development entitlement. They were not used for this task. Pleora-only and
combined native installs require a licensed external SDK and remain unexecuted.
Their CMake options and runner path are documented, not offered as evidence.

Hosted CI adds one bounded GCC Aravis tests-disabled relocation run to existing
development coverage. SDK-free sanitizer, stock-library TSan, and separate fixed
instrumented Aravis matrix coverage are retained. No SDK lifecycle tests were
added to `cmake/GigeMelAravis.cmake`; offline module tests live with the factory
registrations, not in the instrumented matrix. See the PR for final hosted status.