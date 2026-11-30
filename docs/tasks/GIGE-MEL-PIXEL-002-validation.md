# GIGE-MEL-PIXEL-002 — Qualification

Executed 2026-11-29 on Debian 13.8 x86-64, Linux 6.12.118, GCC 14.2 and Clang
19.1.7. Starting and last fetched base: `6fb874288358126d53e0802ad8c7e07e58e7b57b`,
tree `2821147bddc7ce0b747df290c50e8ba1e505b69f`. Tested executable source:
`1f803dfed4aa3599763a316625d8bc2a704823e6`, tree
`15c793ebff99258a4e0ba7e74be6f226f9aebfc7`. The follow-up only records evidence.

## SDK-free contracts

| Lane (`GIGE_MEL_TEST_CONTROL_AUTHORITY=ON`) | CTest |
| --- | ---: |
| GCC Debug | 65/65 |
| GCC Release | 65/65 |
| Clang Debug | 65/65 |
| ASan/UBSan with leak detection and halt on error | 65/65 |
| TSan with halt on error | 65/65 |

The first final-source ASan lane had an existing `gvcp_single_owner`
`/proc/self/task` count assertion fail without a sanitizer finding during the
concurrent build/test campaign. The full serial CTest rerun passed. GCC Debug
and TSan each ran `pixel_representation_contract`, `provider_multistream`, and
`provider_public_float32_consumer` 30 times per test without failure.

- The binary32 fixtures compare integer bit patterns, including ±0, both signs
  of finite samples, fractions, a subnormal, both infinities and distinct NaN
  payloads. Odd width, padded rows, single-row layout, truncated readable span,
  bounds/overflow, exact encoding and endian mismatches are covered.
- Incomplete agreements (including opting in to only one of two Float32
  products), wrong/unknown IDs, duplicate declarations and wrong descriptors
  leave discovery empty and close the opened device. Integer-only admission
  and the default dynamic Mono8 factory still work without an agreement.
- One recording device supplies Float32 100 / Mono16 300 on transport 0 and
  Float32 200 on transport 1. The identical-layout Float32 products publish
  different bytes, each to its own listener and registered pool. The fixture
  checks two workers, source retirement before callback, independent release,
  retained lifetime across detach, buffer reuse, pool exhaustion, product and
  transport fault isolation, and restart. The common row copy is unchanged;
  no additional full-frame routing copy or cross-product timing claim.

## Native fixtures

Combined GCC Debug with Aravis, Pleora and read-only GenTL passed **140/140**
(60 GenTL-labeled cases), without physical-camera switches.

- **Aravis 0.8.36:** the `C2 Float32` scenario in
  `aravis_gige_loopback_contract_tests` exercises actual simulated UDP receive.
  A public Fake fill callback writes the simulation's binary32 pattern into
  its transmit allocation. The SDK's `ArvGvStream` independently reports
  numeric `0x0120012F`, 13×3 geometry, zero padding, and 156 image/received bytes
  against 156 bytes of capacity. The observation hook changes no decoded facts.
  Source bytes survive stop/close while leased, then the SDK buffer retires.
  The MEL callback requires the virtual test clock and product-0 agreement;
  it sees exact SDK bytes after source lease retirement. The Little declaration
  is explicitly arranged in the simulated GenApi model. Stock Fake lacks a
  Mono32f generator and nonzero wire padding; the latter is not qualified for
  Aravis Float32. The existing simulator wildcard-discovery exception still
  applies; this is not physical or network-isolation evidence. Focused native
  ASan/UBSan and TSan each passed 4/4, including the full GVSP loopback suite.
- **Pleora eBUS Pv 6.5.3.7155 / GenApi 3.4.1:** controlled `PvImage` retains
  numeric Mono32f despite no named enum. A 7×3 image with three padding bytes
  per row reports 32 occupied bits and 93 bytes; the existing bounded copy
  retains the 90-byte readable span, retires the native buffer and preserves
  retained host bytes after native reuse. `Mono32` and `Data32f` are rejected
  even though the SDK allocates them at the same occupied width. The GenApi
  fixture verifies numeric readback and preflight. The controlled MEL test
  verifies exact SDK-memory bytes with test time and no publication with native
  invalid time. Focused Pleora TSan passed 4/4; only `pleora_sdk_contract` used
  the existing [audited GenApi exception](../pleora-tsan-exception.md).
  Licensed live eBUS Float32 receive remains unqualified.
- **GenTL 1.6:** controlled CTI plus Aravis GenApi admitted the exact symbolic
  and numeric Mono32f selection with Little stream order. Missing or Big order,
  `Mono32`, and `Data32f` were refused. No port writes, DataStream open or
  acquisition/stream support; this does not qualify real producers or reception.

The SDK libraries were not sanitizer-instrumented. No physical camera, native
multi-stream, auxiliary GVSP payload extraction, deinterleaving or production
timestamp qualification was attempted.

## Installed and integrity checks

- SDK-free Release and combined native Debug installs: standalone Image,
  multi-Image and `capture_mixed` examples, installed Image/Stack/task consumers,
  and dynamic factory Mono8 capture passed. The mixed example checks the
  deployment mapping before attachment and interprets raw bytes without a
  typed pointer cast. Package isolation passed for Aravis and SDK runtime
  linkage was checked separately for Pleora. No optional SDK was packaged.
- `provider.hpp` adds `ImageRepresentationAgreement` and a three-argument
  composition overload. `backend.hpp` adds the explicit synthetic fixture
  function; `pixel_representation.hpp` adds `float32`. Existing settings,
  descriptor layouts, virtual interfaces and MEL factory symbols are unchanged.
  The exact-base two-argument composition example built against base headers
  loaded and ran against the new provider on this toolchain. Overload-address
  uses may need disambiguation; this is not general binary compatibility.
- The matched-C++ profile closure already hashes affected headers and rejects an
  exact-base `rate_limited_profile` module with `incompatible C++ build identity`.
  The rebuilt module loads; closure, Cognex and unload regressions pass.
- Unchanged MEL/JSON pins, Aravis release archive and GenTL/GenApi SHA-256 pins,
  Pleora pinned mirror revision, proprietary-content checks, traceability and
  whitespace checks were verified. Doxygen 1.14.0 site validation passed with
  the existing GenTL parser warning only; the qualification index passed its
  tracked-link, outcome and negative controls. No vendor source/header modification.

Recommended next task: qualify native per-product/component identification and
bounded auxiliary part admission with an isolated recorded fixture before trying
to extract or route real mixed-representation camera payloads.