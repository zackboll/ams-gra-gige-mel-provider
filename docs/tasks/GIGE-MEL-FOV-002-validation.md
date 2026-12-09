# GIGE-MEL-FOV-002 — Validation

See the [baseline audit and design](GIGE-MEL-FOV-002-design.md). All operations
are SDK-free recordings, Aravis loopback, or the controlled eBUS fixture. No
physical camera, detector, physical calibration or production timing is in scope.

## Callback and lifecycle contracts

The SDK-free recording uses the loaded virtual product companion with the same
80×60 Mono16 layout and the same complete configuration for the three modeled
products. The native Aravis callback case reuses the actual auxiliary multipart
fixture (products 100 and 300 on receiver 0, 200 on receiver 1). The controlled
Pleora case uses identical Float32 products 100 and 200 on separate receivers
through the same adapter composition path, not production fixed-plan admission.
The native tests use the existing test clock without changing frame bytes or
the production time admission path. For both test sets, the oracle is the angle
between two edge vectors `atan2(abs(cross), dot)`, not the production example's
difference of edge angles.

| Product | Transport | SDK-free callback radians (horizontal, vertical) | Native callback radians (horizontal, vertical) |
| --- | --- | --- | --- |
| 100 | 0 | `(0.27363323832149694, 0.33096297879202810)` | `(0.03371091232258621, 0.01138811905751001)` |
| 300 | 0 | `(0.29953176373852824, 0.33455705395770174)` | `(0.016322184143879055, 0.00954624938287688)` (Aravis) |
| 200 | 1 | `(0.32055249558880955, 0.35747380168564996)` | `(0.036176705951031014, 0.013528940012997743)` |
| 400 | 0 | `(0.08, 0.06)` (pitch approximation) | Not exercised |

The tests check one Control, stable logical IDs, independent listeners and
registered buffers, one receive owner per active transport, byte-exact samples,
no per-frame model calls, and new resolution on enable after disable. The
controlled case joins a receiver while the sibling callback is in flight;
failed queries on the shared and not-yet-started transports have no acquisition
side effects. The sibling resumes and delivers, then retains bytes and its copied
header across Standby, detach and device close. The singleton case repeats
optics publication after size, offset and timing changes, including actual
readback from a partially unsuccessful request. Legacy FOV, no-source pitch,
invalid pitch, errors, exceptions, invalid angles and precedence are covered.
The geometry-only negative control aliases product 200 to product 100's
optical model without altering its otherwise identical configuration or
routing. The normal callback oracle detects the wrong angles for 200.

## Profile module compatibility

The v1 discovery symbol and descriptor, C++ profile revision 3 and existing
vtables are unchanged. Both changed FOV companion headers are already included
in the interface SHA-256 closure. Rebuild all modules against matching host
headers/toolchain/settings, even modules without optics. The loader still rejects
identity mismatches before the module factory. The eight-combination test checks
exact capability exposure, independent companion aliases, final unload and
owned angles usable after unload. A separate build of the base's legacy example
module was refused by the new host with `incompatible C++ build identity`. The
rebuilt product module was accepted for offline selection on both backends
(without `--inspect`, so no device was opened). The header-closure hash changed
from `1ddba5212eaa8ac6c5d55ab6eef4d90422e763ab6e8ded8b07594a5273fec724`
to `a86b1c105c6b56237d032a341eda5869ed3299b96efc2013d577eabe8b163f42`.
Standalone GCC and Clang optics modules exported only
`gige_mel_camera_profile_module_v1` and had no SDK/provider dependencies.

## Local qualification

Base: `abb1e3888103abda3e983ce47026ba268e38cdbd`, tree
`ba1cc9d376963c9f6dc4b4177a70f103666aa5ca`. Executable qualification source:
`e296280697480fefb176282acc38ab996d471822`, tree
`b187b1fb3bf1d30431825ced980be99bb43719de`. The subsequent record commit only
updates documentation and traceability. Debian 13 x86-64, Linux 6.12.121,
GCC 14.2.0 and Clang 19.1.7, with Aravis 0.8.36, eBUS Pv 6.5.3.7155,
external GenApi 3.4.1.1 headers and GenTL 1.6. The native SDK libraries were not
instrumented. Hardware tests were OFF; loopback tests were serialized across
build directories.

The SDK-free lanes and complete combined GCC Debug lane enable
`GIGE_MEL_TEST_CONTROL_AUTHORITY`. ASan uses leak detection and halt on error;
UBSan and TSan use halt on error. Focused native TSan uses existing SDK-boundary
suppressions, with no new suppression.

| Campaign | Result |
| --- | --- |
| SDK-free GCC Debug / Release and Clang Debug | **70/70 each**. |
| SDK-free GCC ASan/UBSan and TSan | **70/70 each**. |
| Combined GCC Debug: Aravis, Pleora and GenTL | **153/153** in 196.20 s. Includes production timestamp rejection, native multi-stream and auxiliary payload, Pleora fixed-plan rejection and retirement, selected timing, and corrected GVCP retirement. |
| Focused native GCC ASan/UBSan | **12/12** in 147.79 s, including both native optics scenarios. |
| Focused native GCC TSan | **9/9** in 33.73 s: the prior TIME-001A regression selection plus both native optics scenarios. |
| Pleora-only GCC TSan | **4/4** in 4.82 s: multistream, retirement, auxiliary payload and product optics. |
| Expanded native GCC TSan | **11/12** in 148.41 s. Both optics scenarios, Aravis multistream/loopback/selected timing, and Pleora retirement and payload passed. The existing combined `pleora_multistream_contract` reported an Aravis/GLib SDK-boundary diagnostic also reproduced on the exact base; see below. |
| Focused FOV and module contracts | All new and legacy FOV scenarios, the geometry-only negative control, both native callback tests, module compatibility and Cognex passed in the applicable full suites. The two SDK-free product callback cases, module capability/lifetime and product-zero readback passed ten repetitions each. |
| Installed consumers and isolation | SDK-free Release and combined Debug installs: standalone single, multi and mixed capture, and separate MEL, Stack and Task consumers. No SDK dependency on the installed common provider; Aravis package-isolation verifier passed. |
| Dependency integrity | 120 pinned MEL files, two JSON files, pinned Aravis/GenApi archives, GenTL header and 1,464 external eBUS file digests verified. |
| Documentation and traceability | Doxygen 1.14.0/Graphviz site validation with the [existing GenTL warning](../documentation-warnings.md), 125 declaration dispositions and 13 negative controls, 71 evidence entries and five negative controls. Proprietary-content guard and whitespace validation passed. |

The preliminary concurrent SDK-free TSan run failed the existing
`gvcp_single_owner` write-budget assertion (`tests/gvcp_control_owner_tests.cpp:188`)
without a sanitizer report. The serial full rerun passed, and no GVCP source,
test or time budget was changed.

The expanded TSan selection includes the combined-build
`pleora_multistream_contract`, which was outside the prior TIME-001A focused
selection. In its existing Aravis comparison, the uninstrumented GLib
`eventfd` interceptor on the Aravis heartbeat thread was reported against the
`write` interceptor during Aravis device close on the main thread. This is
the [already documented SDK-boundary report family](../aravis-integration.md#sdk-versus-project-sanitizer-coverage).
It reproduced in a separate GCC TSan build from the exact `origin/main` base,
with the same SDKs and halt-on-error, before the optics change. No new
suppression, test disablement or native lifecycle change was made. The
expanded combined TSan campaign is not recorded as clean.

The expanded native sanitizer selection (Aravis and Pleora enabled; tests
executed serially) is reproducible from the configured sanitizer build directory:

```sh
ctest --test-dir "$BUILD_DIR" --output-on-failure -j1 -R \
  '^(aravis_(multistream|timestamp|gige_loopback)_contract|aravis_(auxiliary_payload|selected_timing|product_image_fov)|pleora_(multistream_contract|retirement_contract|auxiliary_payload|product_image_fov)|native_payload_bounds|gvcp_single_owner)$'
```

The separate nine-test TSan campaign uses the prior
[TIME-001A selection](GIGE-MEL-TIME-001A-validation.md#local-qualification) plus
`aravis_product_image_fov` and `pleora_product_image_fov`. The Pleora-only build
has Aravis disabled and runs the four Pleora multi-stream tests listed above.

## Remaining qualification and review gates

No physical optical calibration, detector model, LOS, distortion correction,
physical camera operation or production time mapping was qualified. Native
positive MEL callbacks use the test clock; production timestamps remain invalid.
The configured pitch is an approximation. Production Pleora fixed-plan
admission is still disabled. PROFILE-001 remains
`BLOCKED_SENSOR_INTERFACE_EVIDENCE`.

[PR #77](https://github.com/zackboll/ams-gra-gige-mel-provider/pull/77) is
non-draft against `main`. Independent technical review is requested in the PR;
no independent repository collaborator or team is available for assignment.
Fresh independent review and hosted CI remain mandatory merge gates.

**Local disposition: `READY_FOR_INDEPENDENT_REVIEW — VIRTUAL_OPTICS_SCOPE`.**
This is not a clean bill for the expanded combined TSan selection; the
base-reproduced SDK-boundary diagnostic remains visible for independent review.