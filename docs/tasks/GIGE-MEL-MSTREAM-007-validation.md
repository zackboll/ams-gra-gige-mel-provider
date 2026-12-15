# GIGE-MEL-MSTREAM-007 — Validation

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

See the pull request for the tested commit. Recorded lane results:

| Lane | Full CTest result |
| --- | --- |
| SDK-free GCC Debug | pending |
| SDK-free GCC Release | pending |
| SDK-free Clang Debug | pending |
| SDK-free GCC ASan/UBSan | pending |
| SDK-free GCC TSan | pending |
| Stock Aravis Debug | pending |

Hosted checks and independent review are tracked on the pull request.