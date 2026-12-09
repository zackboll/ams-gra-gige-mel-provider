# GIGE-MEL-PROFILE-001 — validation

**`BLOCKED_SENSOR_INTERFACE_EVIDENCE`**. The
[design audit](GIGE-MEL-PROFILE-001-design.md) found no authorized actual-sensor
identity, firmware/XML, feature readback, GVCP/GVSP capture, payload/sample
organization or clock/exposure evidence. No native mapping is confirmed for
the detector. This documentation-only change does not add a camera profile,
scaffold, runtime registration, physical execution path, or production clock
mapping. Detector-specific admission and preflight tests are deferred, not
passed by substitution. The [integration checklist](GIGE-MEL-PROFILE-001-camera-integration-checklist.md)
defines what is needed to write and qualify them.

## Source and execution scope

The starting base and executable regression source are the merged
`origin/main` commit `e1722194bb920a6055be4c54c5089391eedb51f4`, tree
`700eeb23c610dafd0896659cba3988349a44cebe`. Only documentation differs on the
delivery branch; its exact Git identity and hosted check status are reported
in the PR. No physical open, acquisition, configuration write, or destination
change was run; hardware test options stayed off.

Local host: Linux x86-64 6.12.121, glibc 2.41, GCC 14.2 and Clang 19.1.7.
Configured and built the existing lane build trees against the merged source
and ran `ctest -j1 --output-on-failure` with control-authority tests enabled.
Runs sharing listener ports were serialized. SDKs were not sanitizer-instrumented;
SDK-free ASan leak detection and sanitizer halt-on-error were enabled.

## Controlled evidence, not detector evidence

| Regression area | Evidence exercised |
| --- | --- |
| Admission, preflight and module compatibility | Existing default and Cognex contracts exercise identity, modeled firmware/feature negatives, truthful readback, zero writes on rejection, exact selection with no fallback, and retained module state/destruction. An independently rebuilt revision-3 Cognex module selected offline; a preceding revision-2 module was rejected before selection. The first direct combined-host CLI invocations failed before selection due to missing GenApi runtime library path and then missing GenApi root; rerunning with the documented SDK runtime environment passed, without changing source. |
| Native plans and receive | `native_payload_bounds`, `aravis_multistream_contract` and `aravis_auxiliary_payload` use project-controlled data, including wrong component identities, layouts, byte order or extents, no partial discovery/delivery, and bytes held through stop/close. The fixture routes 100 and 300 on native channel 0 and 200 on channel 1, with actual loopback receivers. That mapping and the fixture's native identities are not detector observations. |
| Standard MEL | The Aravis auxiliary fixture checks one standard Control, three product-specific Image identities, two receivers, separate listeners and buffers, shared source retirement, and byte-exact Float32/UInt16 delivery under the test clock. Existing multi-stream tests check live join vs. batch-only refusal, Standby and production timestamp rejection; provider lifecycle regressions cover detach. No production timestamp gate was relaxed. |
| Pleora | `pleora_multistream_contract`, `pleora_auxiliary_payload` and `pleora_retirement_contract` cover the existing coordinator and retirement exception paths. Real SDK attached memory is not native multipart wire evidence; production fixed-plan admission remains rejected. |
| GVCP resources | `gvcp_single_owner` uses the merged thread-identity correction and checks descriptor/thread retirement against the expected baseline. This is controlled loopback, not physical authority qualification. |

The original PAYLOAD-001 **145/146** run and the earlier failures and negative
controls in the [retirement follow-up](GIGE-MEL-PAYLOAD-001-R1-validation.md)
remain unchanged. Passing a new run does not supersede them. See the original
[fixture qualification](GIGE-MEL-PAYLOAD-001-validation.md) for its exact
pixel/layout oracles and ownership cases.

## Local qualification

| Campaign | Result |
| --- | --- |
| SDK-free GCC Debug | 66/66 |
| SDK-free GCC Release | 66/66 |
| SDK-free Clang Debug | 66/66 |
| SDK-free GCC ASan/UBSan | 66/66 |
| SDK-free GCC TSan | 66/66 |
| Combined GCC Debug, Aravis 0.8.36 / eBUS Pv 6.5.3.7155 / GenTL 1.6 | 146/146 in 177.88 s, including 60 GenTL tests, the native loopback, multi-stream and auxiliary cases, Pleora exception-safe retirement and corrected GVCP resource retirement. |
| Focused combined GCC Debug | 13/13 admission, module/selection, payload bounds, native multi-stream/auxiliary, Pleora retirement and GVCP cases. A separate serial `gvcp_single_owner` repeat passed 5/5 without changing observation or command budgets. |
| SDK-free Release and combined Debug installed consumers | Fresh prefixes: single, multi and mixed Image examples plus separate MEL, Stack and Task consumers passed. Aravis package isolation verifier passed; neither installed provider has optional SDK dependencies. |
| Dependency integrity | 120 upstream files, two JSON files, pinned Aravis and GenApi archives, GenTL header, and 1,464 external eBUS SDK files verified. The eBUS inventory check verifies bytes, not license entitlement. |
| Documentation and traceability | Doxygen 1.14.0 site checks passed with the single [known GenTL warning](../documentation-warnings.md). MEL traceability checked 125 declaration dispositions and 13 negative controls; the qualification index checked 67 entries and five negative controls. Local task-document links and anchors, Git whitespace, and the proprietary-content guard passed. |

## Remaining qualification

Obtain an authorized firmware-specific evidence bundle. Use the checklist to
resolve SDK-retained auxiliary placement and raw representation before adding
any fixed plan. Perform hardware qualification only under separately approved
scope, then qualify the detector's integration-start clock and exposure
mapping in a separate follow-up. Do not activate production Pleora fixed plans
or claim production delivery as a result of this evidence-gap PR.