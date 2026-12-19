# GIGE-MEL-SURFACE-002 — Validation

The [design](GIGE-MEL-SURFACE-002-design.md) records the refreshed main, upstream
pins, before/after result matrix and compatibility boundary. No physical camera
or proprietary SDK is used for this qualification.

## Focused regression

The two new CTests execute the same test source before and after the correction.
The baseline run used main `5fad0550eff5dabb5ace211d457871c4584446e4`, tree
`714c4046ab9c508441598bdf885c9b8378e14c22`, unmodified `channel_core.cpp` blob
`6b352889d60bfbc31c4229b958b78d1b104c28f9`, with only the CMake test registration
and test translation unit added (`CMakeLists.txt` blob
`f3f2abfdad976dfaec7206fac7e4f676a6811f9f` and test blob
`0ea1849f9d788d8a503b9d99de71040864912120`).

| Stage | CTest | Result |
| --- | --- | --- |
| Before | `provider_non_frame_buffers` | Failed `results.failures == 0`. Example: `C2 attached/disabled unregisterBuffer(same-manager) #1: expected Return 3, got 1` (`NotSupported` vs `BadPointer`). Scheduling showed the same error. Both returned 2 (`Fail`) for register and unregister while enabled. |
| Before | `provider_frame_buffer_isolation` | Failed `results.failures == 0`. Example: `Scheduling disabled unregisterBuffer(registered frame destination) #1: expected Return 3, got 1`; when enabled with a held delivery both calls returned 2. |
| After | Both | 2/2 passed. Admitted non-frame calls consistently return 3 without touching the pool; missing Control, detach and callback reentry still return 2. |

The matrix uses typed MEL handles and repeats both operations across arguments,
enable/disable, callback reentry, detach and Control retirement. The isolation
test uses the existing SDK-free recording Stack and task sources and the
synthetic Image source. It checks actual callback buffer identity, duplicate
registration, unchanged address/size/flags/context, explicit release,
unregistration, and source counters. A bounded callback wait and Stack receive
barrier replace sleeps or retry loops. Image is stopped and drained before byte
inspection, including on a regression that would permit an unexpected refill.
The old return policy is exercised only by testing the unchanged baseline; no
negative-control mutation is present in production.

Raw logs, commands and identities are retained in the ignored
`build/surface-002/` directory of the feature worktree. Baseline and corrected
focused results are `logs/before-ctest.log` (exit 8) and
`logs/after-focused.log` (exit 0).

## Qualified source and gate results

Qualified commit `7f010b384d63427482c8b685bf70017382a6d812`, tree
`6f8f73ccf3a652bba7e9c45f43b517ccbdfa55cb`, directly incorporates main
`5fad0550eff5dabb5ace211d457871c4584446e4`, tree
`714c4046ab9c508441598bdf885c9b8378e14c22`. Main was unchanged at the final
fetch. Before/after identities match for the original and both corrected
campaigns. The delivery follow-up changes only documentation. Retained
passing lanes were not repeated. The local Aravis runs use Fake or a
controlled GigE loopback fixture, not a physical camera. The stock TSan
configuration matches hosted CI; the local Debian toolchain, system GLib and
private loopback namespace are not a claim of an identical hosted runner.

| Established local gate | Result | Evidence under `build/surface-002/` |
| --- | --- | --- |
| SDK-free GCC Debug, fresh `dev` preset with `GIGE_MEL_TEST_CONTROL_AUTHORITY=ON` | 83/83; exit 0 | `diagnostics/dev-corrected/attempt-02/` |
| SDK-free GCC Release, Clang Debug, GCC ASan/UBSan and GCC TSan | 83/83 each; exit 0 | `logs/{release,clang,asan,tsan}.log` and matching exits/inventories |
| Stock Aravis 0.8.36: GCC Debug, GCC Release, Clang Debug and GCC ASan/UBSan (native and qualification factories enabled) | 98/98 each; exit 0 | `logs/stock-{dev,release,clang,asan}.log` and matching exits/inventories |
| Hosted-equivalent stock Aravis TSan | 94/94; CTest and gate exit 0; no TSan reports in the retained test logs | `diagnostics/stock-tsan-hosted-equivalent/` |
| Unsuppressed instrumented Aravis/GLib TSan | 15/15 targets; zero sanitizer reports; 11 E3 native child records; analyzer validated; all 149 evidence files verified against the manifest | `logs/instrumented.log`, `matrix-evidence/` |
| Installed SDK-free consumers and example | GCC Debug (corrected), GCC Release and Clang Debug passed; includes common, StackedImage and task consumers and synthetic single, named, multi-image and mixed captures | `diagnostics/dev-corrected/attempt-02/{consumers,examples}.log`, `logs/installed-{release,clang}.log` |
| Package isolation | Corrected SDK-free Debug package and all three retained stock builds passed | `diagnostics/dev-corrected/attempt-02/isolation.log`, `logs/isolation-{dev,release,clang}.log` |
| Relocated production native installation | Passed agreement admission, common package isolation and the expected production timestamp rejection (zero Image callbacks) | `logs/native-install.log` |
| Documentation and integrity | Doxygen 1.14.0 target, vendored closure, JSON, proprietary-content and whitespace checks, evidence index, traceability (125 declarations) and completeness passed | `logs/docs.log`, `logs/integrity.log` |

The retained Doxygen run logged one member-matching warning in unchanged
GenTL code. The delivery follow-up rechecked the traceability, completeness
and evidence validators, pinned files, whitespace and task links without
repeating the qualification campaigns.

Both new CTests passed in the corrected Debug and stock TSan inventories and
the retained full CTest lanes. They pin rejection/precedence for both calls and
exercise Image and StackedImage destination identity, held bytes and release
before successful unregistration. The installed Stack consumer also passes
explicit release after detach. Local test evidence does not resolve the
upstream scope of the inherited operations or qualify GPU, RDMA, other external
memory, physical cameras or production native Image delivery.

## Corrections and inventory reconciliation

**Stock TSan.** The [hosted sanitizer job](../../.github/workflows/ci.yml) uses
`CXX=g++`, `TSAN_OPTIONS=halt_on_error=1` and `cmake --preset tsan -B <fresh-build>
-DGIGE_MEL_BUILD_ARAVIS=ON` for its Aravis step. The original local helper also
enabled `GIGE_MEL_BUILD_NATIVE_FACTORY`, `GIGE_MEL_BUILD_NATIVE_QUALIFICATION`,
`GIGE_MEL_INSTALL_NATIVE_FACTORY` and `GIGE_MEL_INSTALL_COGNEX_PROFILE`, and
explicitly set `CMAKE_INSTALL_LIBDIR=lib` and
`GIGE_MEL_ARAVIS_HARDWARE_TESTS=OFF` (also the effective values in the corrected
build). The corrected build has all four extra switches off and retains the
existing stock-library sanitizer settings. Comparing the CTest inventories,
the 98-test expansion adds exactly `deployment_modules_aravis`,
`native_loader_named_sdk`, `native_deployment_image_agreements` and
`native_qualification_image_delivery` to the standard 94 tests. All four
passed in the retained stock non-TSan and ASan/UBSan lanes. Native agreement
admission and qualification delivery are also required targets in the
[separate instrumented matrix](../../.github/workflows/aravis-instrumented-tsan.yml),
not removals from the established stock sanitizer lane.

The corrected stock build resolves Aravis 0.8.36 to the stock SDK prefix
(SHA-256 `bf5667c734abbb235c7e4f1a79811274b0b0469cf2f183800c23482a2c60bda1`)
and GLib to the system library (`libglib-2.0.so.0.8400.4`, SHA-256
`980ab64e995225de1543779e3bafafac9d705904d42ca3b5eb76e7a336cc5e1d`).
The original failing log reports the stock Aravis path and system GLib build
ID `4b881c2eb20a863a8c8f695345453dd32248ffb4`. The instrumented matrix's loader
records for both native targets instead identify the provisioned instrumented
Aravis 0.8.36 (`72e53f00…`) and GLib 2.84.4 (`51b3aaf5…`), with no effective
suppressions. The separate matrix is consistent with the policy established
by [QA-001](GIGE-MEL-QA-001-validation.md), [QA-003](GIGE-MEL-QA-003-validation.md),
[QA-004](GIGE-MEL-QA-004-design.md) and the native admission qualification in
[DEPLOY-003-R1](GIGE-MEL-DEPLOY-003-R1-validation.md).

**SDK-free GCC Debug.** The original campaign reused the focused build
directory. An explicit compiler change triggered a CMake cache reset. The
resulting cache had an empty `CMAKE_BUILD_TYPE` and
`GIGE_MEL_TEST_CONTROL_AUTHORITY=OFF`, even though the outer configure used the
`dev` preset and requested authority tests. The actual 81-test inventory lacked
exactly `control_authority_contract` and `control_authority_stale_gvcp_ack`.
The original 81/81 and its successful installed-consumer/example run are
historical results, not evidence for the intended configuration. The first
fresh Debug attempt then configured correctly but stopped before build on a
local preflight error: it expected `CMAKE_EXPORT_COMPILE_COMMANDS:BOOL=ON`,
whereas CMake recorded `UNINITIALIZED=ON` and produced the compile database.

The second fresh attempt checked effective values and the compile database.
It verified GCC 14.2.0, Ninja, Debug, testing and control authority enabled,
and SDKs, native artifacts and sanitizers disabled. Its inventory matched the
83-test Clang Debug inventory exactly, including both control-authority tests
and both SURFACE-002 tests. Identity, configure, build, inventory, CTest,
install, consumers, examples, isolation and final verification each exited 0.
The isolation verifier used the retained stock Debug adapter only as a loader
positive control; the inspected provider, package and separate consumer used
the fresh SDK-free Debug build and install prefix.

## Retained attempts and open findings

- **Original expanded stock TSan:** `logs/stock-tsan.log`, corresponding exit,
  CTest inventory and build cache remain retained. CTest exit **8**, **95/98**
  passed and the original supervisor ended `TERMINAL_QUALIFICATION_EXIT=1`
  (**QUALIFICATION_FAILED**). The separate hosted-equivalent pass does not
  replace or recategorize that run.
  - `native_deployment_image_agreements`: main-thread `write(eventfd)` during
    device finalization versus the Aravis heartbeat thread's creation of that
    descriptor. The GLib build ID and `+0xb8d09`/`+0xb8afa` offsets match the
    [QA-001 source trace](GIGE-MEL-QA-001-design.md#native-close-lifecycle-source-traced).
    The cancellable's `GMutex` orders the operations, but stock GLib's futex
    mutex obscures that ordering from TSan. This is consistent with the
    established QA-001 visibility limitation, not evidence of a provider-owned
    descriptor race.
  - `native_qualification_image_delivery`: `g_queue_pop_tail` frees a queue
    allocation on the provider receiver thread, versus `g_malloc` on the
    Aravis stream thread. This is a different boundary, consistent with the
    documented stock GLib `GAsyncQueue` handoff visibility limitation. The
    native consumer does not link the test-scoped suppression used by the
    dedicated stock Aravis tests. Both native targets passed unsuppressed with
    instrumented libraries. There was no dedicated stock-vs-instrumented
    comparative reproduction for this report, and the matrix pass alone does
    not prove its cause. Neither stack implicates buffer registration or
    unregistration.
  - `aravis_stream_contract` line 1316: the first `receive(150ms)` after
    starting the Fake stream at 20 Hz did not satisfy the odd-frame rejection
    assertion. The atomic flag forces the decoded frame ID at receive time;
    the rejection reason appears in the timeout only when the adapter records
    a rejected frame. The failing assertion does not print the actual return
    or distinguish no delivery from a different validation outcome. This test
    does not link the provider, and its adapter and fixture code are unchanged
    from main. The single diagnostic rerun (separate from qualification) and
    the full hosted-equivalent run passed. **The original timing/delivery
    failure remains unresolved**: neither machine load nor the GLib visibility
    issues were established as its cause. See
    [GIGE-MEL-QA-ARAVIS-ODD-FRAME](../mel-completion-backlog.md#gige-mel-qa-aravis-odd-frame--fake-stream-rejection-reliability).
- **Original GCC Debug:** `logs/dev*` and `logs/installed-dev*` retain the
  misconfigured 81/81 and associated invalid installation evidence. The
  independent `logs/isolation-dev.*` checked the stock Debug build and remains
  valid for that build.
- **Failed Debug preflight:** `diagnostics/dev-corrected/` retains the original
  configuration, terminal exit 1, log and checksum; no build or tests ran.
  `diagnostics/dev-corrected/attempt-02/` is separate. The stock TSan log checksum
  and the one-off stream diagnostic are retained under `diagnostics/`.

## Completeness

Only `Channel.registerBuffer` and `Channel.unregisterBuffer` assessments were
updated; scope and upstream questions prevent upgrades. The regenerated
[dashboard](../mel-completeness.md) remains 30 generic, 8 delegated, 22 partial,
24 stubbed, 10 unimplemented, 24 not applicable and seven excluded type seams.
Functional coverage is 38/94 (40.4%); surface coverage is 62/94 (66.0%). The
remaining work is recorded as `GIGE-MEL-SURFACE-BUFFER-AUTHORITY` in the
[backlog](../mel-completion-backlog.md).