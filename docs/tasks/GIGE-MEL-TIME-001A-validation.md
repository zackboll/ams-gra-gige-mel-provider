# GIGE-MEL-TIME-001A — validation

## Scope and fixture oracles

See the [baseline audit and design](GIGE-MEL-TIME-001A-design.md) and
[selected report contract](../aravis-integration.md#selected-multi-stream-timing-observation-time-001a).
All camera operations use controlled loopback fixtures or the in-process
Fake. No detector or Cognex was contacted, opened or configured.

The `aravis_selected_timing` test uses the pinned SDK's real GVCP/GVSP paths.
A batch-only `AuxGvsp` profile selects transports in reverse order. There is
one device open, one camera-wide Start/Stop pair, and eight allocated/retired
SDK buffers for the two receivers. Channel 0 supplies products 100 and 300
from one native buffer; channel 1 supplies product 200 independently. Three
admitted payloads per transport yield six payload records and nine component
records. The test checks the explicit parent key, distinct receiver and exact
configuration generations, measured geometry/stride and native identities.

The controlled sender uses 1 GHz and scripts repeated SDK values above
`INT64_MAX` followed by a zero timestamp on channel 0; independently, the
plain channel starts at native block ID 65535 and wraps to 1. Additional
cases force zero frequency and a failed frequency read, with the pinned SDK
substituting host wall time. The diagnostic cannot see the branch and reports
`unverified` even in these cases. The independently scripted fixture ticks
are not raw-tick access through the SDK. Offline tests include repeated block
IDs, absent values and receiver-generation changes without bridging clocks.
That generation-transition test exercised the original analyzer, not a
history a single selected observer can emit. See
[TIME-001A-R1](GIGE-MEL-TIME-001A-R1-validation.md) for the production-schema
compatibility check and the corrected completeness regression.

Lifetime/failure coverage includes staging failure of the second receiver;
one stalled, incomplete or malformed transport with independent healthy-peer
progress; overall deadline and missing products; pending sibling cancellation;
observation during receiver stop and device close; retained leases in both
release orders; invalid UTF-8 and injected allocation failures; exclusive
output refusal and real `RLIMIT_FSIZE` write failure; and uncertain native
cleanup. Destination readback, command history and weak buffer-destruction
checks distinguish successful retirement from a falsely successful report.

## Local qualification

Executable qualification source: `98b82efba2b5a46267ae5f15b91726c0299a8c0a`,
tree `e9cb87fbab60f78c86ce6580d0ba560764eb2af6`. Base: `afbd3f8f31041e8d6fac0237b3a68be15fb0649e`,
tree `9e5537464a7a462f2b38e73be4c8d7d741c934a4`. The qualification-record
commit adds documentation only. Linux x86-64 6.12.121, GCC 14.2.0 and Clang
19.1.7; Aravis 0.8.36, eBUS Pv 6.5.3.7155 and GenTL 1.6. Hardware switches
were OFF. Loopback port-3956 tests ran serially across build directories;
the native SDK libraries themselves were not sanitizer-instrumented.

| Campaign | Result |
| --- | --- |
| SDK-free GCC Debug / Release and Clang Debug | **67/67 each**, including SDK-free JSONL analysis. |
| SDK-free GCC ASan/UBSan and TSan | **67/67 each**. ASan leak detection and sanitizer halt-on-error enabled. |
| Combined GCC Debug (Aravis / Pleora / GenTL) | **148/148** in 196.48 s, including all 60 GenTL cases, both Aravis timestamp contracts, multi-stream and multipart ownership/bounds, Pleora retirement exceptions, and corrected `gvcp_single_owner`. |
| Focused native GCC ASan/UBSan | **7/7** in 29.69 s (commands below). |
| Focused native GCC TSan | **7/7** in 32.89 s, same subset and existing SDK-boundary suppressions; no new suppressions. |
| Focused native Clang Debug | **2/2**: singleton timestamp and selected timing contracts. |
| Installed consumers and package isolation | SDK-free Release and combined Debug installs: single, multi and mixed Image examples and separate MEL, Stack and Task consumers. Aravis package isolation verifier passed; no optional SDK dependencies on either common provider. |
| Profile modules | Revision 3 unchanged; prior and independently rebuilt revision-3 Cognex modules both selected offline. The suite ran `profile_identity_closure`, `dynamic_profile_module_contract` and `cognex_profile_contract`. |
| Integrity, documentation and whitespace | 120 upstream files, 2 JSON files, Aravis and GenApi archives, GenTL header, and 1,464 external eBUS SDK files verified. Doxygen 1.14.0 site checks with only the [existing GenTL warning](../documentation-warnings.md); 125 declaration dispositions, 13 negative controls, qualification-index validation and 5 negative controls. Git whitespace and proprietary-content guard passed. |

Reproduce the focused native subset in the configured Debug or sanitizer build:

```sh
ctest --test-dir BUILD_DIR -j1 --output-on-failure -R \
  '^(aravis_selected_timing|aravis_timestamp_contract|aravis_auxiliary_payload|native_payload_bounds|pleora_retirement_contract|pleora_auxiliary_payload|gvcp_single_owner)$'
```

The preliminary combined run was 147/147 before registering offline analysis
in CTest. A first focused sanitizer build command requested the CTest name
`pleora_retirement_contract` as a CMake build target and stopped at Ninja
target resolution; the corrected build uses `pleora_multistream_contract`.

[PR #76](https://github.com/zackboll/ams-gra-gige-mel-provider/pull/76) is
non-draft against `main`. Independent technical review is requested in its
description; no independent repository collaborator or team was available
for a named assignment. Hosted checks are separate from local qualification.

## Remaining qualification

`FrameTimestamp` remains invalid. No physical clock, integration event,
exposure mapping, cross-transport correspondence, epoch, UTC, PTP,
accuracy or continuity through device restart is established. Keep
PROFILE-001 `BLOCKED_SENSOR_INTERFACE_EVIDENCE` and the separate physical
[timing checklist](../aravis-integration.md#camera-timing-qualification-checklist).

**Local disposition: `READY_FOR_INDEPENDENT_REVIEW — TIMESTAMP_OBSERVATION_SCOPE`.**