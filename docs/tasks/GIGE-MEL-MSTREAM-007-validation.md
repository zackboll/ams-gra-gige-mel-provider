# GIGE-MEL-MSTREAM-007 — Validation

Historical reviewed-source evidence. See the [R1 validation](GIGE-MEL-MSTREAM-007-R1-validation.md)
for the corrections and their qualification.

Starting commit `a813a1e8a4ca5432a483d3fa646b03e31d295b40`, tree
`5a550ec39a3916dd5a38ca0cd2746005d27cc030`. See the
[design](GIGE-MEL-MSTREAM-007-design.md). No physical camera was contacted.

## SDK-free timing contracts

`provider_multi_image_timing` (`provider_multistream_tests timing`) uses the
recording backend with two receivers and three products. Its fixture declares
one device-wide rate, one exposure shared by transport 0 (products 100 and 300)
and an independent exposure for product 200. It records reads and attempted/
applied writes separately. Seven scenarios, ending in
`MSTREAM007_TIMING_COMPLETE 7 scenarios`:

| Scenario | Checked behavior |
| --- | --- |
| Admission and validation | No companion keeps `Unsupported` and makes no apply/readback calls. Invalid declarations (inconsistent device or transport scope, incomplete, duplicate, unknown scope) fail init before discovery. Missing, duplicate and unknown IDs, conflicting shared values, a read-only change, floats, out-of-range integers, zero values, missing members, unknown/duplicate decoded members, trailing content, oversize, >32 products, malformed JSON, legacy and future schemas: none produce a native write. Image and C2 CameraCommand remain unsupported. |
| Stopped transaction | Ordered fixture operations: read, rate, transport-0 exposure, product-200 exposure, read. Exact `UINT32_MAX` correlation, Accepted status, generation +1, per-product Health values, no acquisition start, unchanged geometry, buffer size, pitch, bit depth and UUID. The checked-in [example](../../examples/multi-image-timing.json) applies exactly. |
| Failures and recovery | First setter, later setter after writes, quantized readback, missing readback, malformed readback, apply exception after a write and readback exception. Valid partial or quantized actual values are retained and enable uses them; invalid readback reports historical values only, blocks enable, and a fresh valid ConfigSet recovers. |
| Prepared (both policies) | A dormant-owning group, Stack and a task session each reject configuration without writes. After retirement, restart has a fresh token; FrameHeader integration is 4 ms for products 100/300 and 2 ms for 200. Old exposure and stale-token descriptors are rejected. A held old-run buffer (1 ms) is intact; Control replacement keeps the actual snapshot. An unresolved native retirement rejects configuration twice and remains `retirement_unresolved`. |
| Independent restart and drift | Independent receiver: refused while owned, then a new run reports 6 ms; adapter drift refusal fails enable. |
| Concurrency | Deterministic gates inside apply and readback: Health reports `applying` with no values; enable and detach wait for the transaction; last disable races cleanly; callback reentry is `InvalidState` with no status; every observed Health sample is either value-free or one complete snapshot; a detached C2 rejects without status; Control retirement after the transaction preserves actual timing. |

The profile-module test loads `virtual_timing_profile` and
`virtual_timing_all_profile` (navigation, both FOV and timing). It checks
forwarded support, readback and checked writes through the host wrapper. A
deliberately removed loader forwarder made that check fail. The identity
closure test confirms `image_timing.hpp` and `backend.hpp` changes alter the
matched-build identity.

## Controlled Aravis wire qualification

`native_timing_configuration` runs in `aravis_auxiliary_payload` after the
existing prepared and strict-finalizer markers and prints
`PASS native multi-image timing: ...`. The `AuxGvsp` loopback camera exposes
device-wide rate (`0x1008`, Hz) and exposure (`0x100c`, ns) registers through
GenICam Converter nodes in Hz and µs, writable only while not acquiring. The
fixture profile declares device-wide scope for products 100, 200 and 300.

| Step | Observation |
| --- | --- |
| Open | Timing read once; no timing write. Companion present; the non-timing profile has none and keeps `apply()` unsupported with no timing writes. |
| While owned (all products, then dormant products) | ConfigSet `InvalidState`; no camera write. |
| Stopped apply 25 Hz / 4 ms | Attempted (before-write hook) `AcquisitionFrameRate`, `ExposureTime`; wire `[0x1008=25 applied] [0x100c=4000000 applied]`, both while idle. No selector, port, destination, Start or Stop write; no receiver run. |
| Restart | All three products report 4 ms `FrameHeader` integration time under the virtual test clock. |
| Quantized exposure | Stored 4,000,000 ns instead of 4,005,000; `Return::Fail`, actual retained. |
| Partial failure | Rate write applied, exposure write rejected by the wire camera; Rejected status; valid actual (20 Hz, 4 ms) used by the next acquisition. |
| Native drift | Changing the exposure register directly makes enable fail before any Start with `Native timing changed`; the value is not adopted. |
| Recovery | ConfigSet 50 Hz / 1 ms succeeds; the next run reports 1 ms. |

Ordered receiver setup, multipart routing and the strict Aravis admission
blocker are unchanged; the prior auxiliary markers still pass in order.

## Lane results

Tested commit `9fa9989cb0f8d2d3de172ec1ac87526cf13934d6`, tree
`ff187a60ffb57ec447c3342058631541637e35f3`, clean tracked checkout (this record
adds documentation only). Debian 13 x86-64, GCC 14.2.0, Clang 19.1.7, CMake
3.31.6. A `ninja -n` check confirmed every lane build was current with that
tree before results were recorded.

| Lane | Full CTest result |
| --- | --- |
| SDK-free GCC Debug | 75/75 |
| SDK-free GCC Release | 75/75 |
| SDK-free Clang Debug | 75/75 |
| SDK-free GCC ASan/UBSan | 75/75, zero sanitizer reports |
| SDK-free GCC TSan | 75/75, zero reports |
| Stock Aravis 0.8.36 Debug | 88/88 |

The new `provider_multi_image_timing` CTest passed in every SDK-free lane. The
focused `aravis_auxiliary_payload` target emitted, in order, the MSTREAM-005
prepared marker, the MSTREAM-006 strict-finalizer marker and the new timing
marker. Loopback suites were serialized with `RESOURCE_LOCK` and not run
concurrently with the instrumented matrix.

Recorded failures and reruns during development (before the tested commit):
the first Aravis build failed on a GCC `-Wdangling-reference` diagnostic in
the new test, fixed in source; the first native run failed because the timing
admission readback ran before the fixed plan was published, fixed in
`discover_native_images_locked`; one SDK-free prepared scenario initially
attempted to re-enable with a still-held buffer, corrected in the test to the
documented release/detach sequence. No full-suite failure was replaced by an
isolated rerun.

Matched profile modules: host and independent module identity
`v1;d53993e9c6c426aa2b94a0d36857837aa959743cb7877b6662e038e9082c7e0c` match in
both the SDK-free and Aravis builds; `profile_identity_closure` and the module
tests passed. The Release relocated native installation runner (tests and
examples disabled, Aravis enabled, Cognex module installed) passed, including
its intentional missing-runtime rejection. Doxygen 1.14.0 built with the known
GenTL `with_registers` warning only. Pinned upstream/JSON, proprietary-content,
traceability (and self-test), evidence-index and instrumented-runner guard
tests (130) passed.

## Unsuppressed Aravis matrix

One complete run with TSan-instrumented GLib 2.84.4 and Aravis 0.8.36 using the
existing verified instrumented prefix. Identity: commit `9fa9989`, tree
`ff187a6`, `tracked_changes: 0`. **13/13 passed, zero sanitizer reports**; E3
retained 11 native children; the selected-timing analyzer passed; cleanup
completed. The `aravis-auxiliary-payload` target required and observed all
three path markers including `PASS native multi-image timing: ...`. No target,
registration or suppression was added. Seal verification confirmed 137 files
(133,404,800 bytes); `MANIFEST.sha256` SHA-256
`cb89fca0466e870b6c7733c95c5655cb058c14be35994d8b0f1d7b628104d4c8`.

Hosted checks and independent review are tracked on the pull request.