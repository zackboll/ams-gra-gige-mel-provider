# GIGE-MEL-PIXEL-001 — Qualification

Executed 2026-11-29 on Debian 13.8 x86-64, Linux 6.12.118, GCC 14.2 and
Clang 19.1.7. Starting and last fetched `origin/main` were both
`5e2a5d5660b88d75d752f6bb0cc18f90e87f2f69` (tree
`7047622cbabebafcd3f0f5959917c4c70fe8b731`). Executable source:
`5442f6e6312862ccf7763c815fe3ea64ed35737c`, tree
`73b63c7e7dd146bbc66dc39447d5f824d0270ff9`. The follow-up commit records
evidence and registers the representation guide in the documentation build.

## SDK-free contracts

| Lane (`GIGE_MEL_TEST_CONTROL_AUTHORITY=ON`) | CTest |
| --- | ---: |
| GCC Debug | 64/64 |
| GCC Release | 64/64 |
| Clang Debug | 64/64 |
| GCC ASan/UBSan, leak detection and halt on error | 64/64 |
| GCC ThreadSanitizer, halt on error, no suppression | 64/64 |

`pixel_representation_contract` tests structurally valid Float32, signed
24-bit, scalar/interleaved/planar storage, overflow and minimum source spans.
The focused synthetic Mono16 regression uses 11×3, 27-byte source pitch and
no explicit span: all 76 readable bytes are allocated, not the 66 packed
bytes. It compares every stored byte against an independent full-range oracle
and rejects an oversized pool before allocation.

`provider_multistream` delivers Mono8, Mono12 and Mono16 on two receivers.
In a second topology Mono12 and Mono16 share one receiver and identical ROI,
pitch and extent. Wrong same-width representation, signedness and order are
rejected before publication; exact full-range Mono16 words, one-band Mono
headers, capability depth/pitch/size, source retirement, independent buffer
pools and outstanding destination lifetime are checked. Float32, signed,
interleaved and planar topology declarations can be structurally valid and
still fail MEL admission. Layout and routing tests additionally ran 30 times
each in Debug and TSan during qualification.

## Native fixtures

Combined GCC Debug passed **139/139**, including 60 GenTL-labeled tests and the
Aravis and Pleora regressions. All physical-camera switches were off.

- **Aravis 0.8.36:** `aravis_mono16_simulated` uses the stock Fake Mono16 enum
  and fill for native stride/extent and unqualified timestamp checks, with an
  explicitly arranged GenICam stream-order declaration. An independent arranged
  fill exercises exact full-range bytes, lease retention, restart and MEL
  delivery with a test-only virtual clock. In the arranged fill only, the seam
  supplies received length because the stock API has no custom-fill length
  setter. Neither fixture claims physical or GVSP wire Mono16. Padded and
  malformed extents are exercised through the shared native validator and the
  existing stream/loopback regressions. Focused Aravis ASan/UBSan and TSan each
  passed four stream/word/loopback cases; the new stock extent case also passed
  in both sanitizers after it was added. An initial TSan loopback attempt was
  blocked by a concurrent suite using UDP 3956; the serialized rerun passed.
- **Pleora eBUS Pv 6.5.3.7155 / GenApi 3.4.1:** controlled `PvBuffer` allocation
  verifies SDK Mono16 pixel type/occupied bits, byte padding, exact host copy,
  native buffer retirement and retained host bytes. A Mono12 buffer with the
  same occupied width is refused. The GenApi node fixture covers numeric
  readback and preflight, and the controlled MEL fixture delivers Mono16 only
  with its virtual clock. Native TSan passed 4/4; only `pleora_sdk_contract`
  uses the repository's existing [audited GenApi exception](../pleora-tsan-exception.md).
- **GenTL 1.6:** controlled CTI and Aravis GenApi read-only model admit Mono16
  with explicit Little stream order, reject Big, and retain no-write/no-stream
  behavior. This does not qualify another producer.

No physical camera operation, licensed live Pleora receive experiment, native
multi-stream or auxiliary payload extraction, or production clock qualification
was performed. The vendor SDK libraries were not sanitizer-instrumented.

## Installed and publication checks

- SDK-free Release and combined native Debug installs passed the standalone
  Image and multi-Image examples, installed MEL/Stack/task consumers and dynamic
  synthetic capture. `ldd` confirmed a consumer built from the exact base used
  the new library successfully. Upstream headers and factory ABI are unchanged;
  the installed header diff is `backend.hpp` plus new `pixel_representation.hpp`.
- The combined install passed the Aravis-specific package-isolation verifier.
  Separate Pleora linkage checks verified the pinned adapter runtime and no
  private SDK dependency in the installed provider. No SDK was packaged.
- Matched-C++ state/module examples, identity closure, unload and Cognex
  regressions passed. A `rate_limited_profile` module built from the exact base
  was rejected with `incompatible C++ build identity`; its rebuilt counterpart
  loaded normally. Cognex remains Mono8-only with unchanged identity/rate policy.
- Pinned MEL/JSON integrity, proprietary index/history, whitespace, traceability
  and qualification-index checks passed. Doxygen 1.14.0 site validation retains
  the existing GenTL parser warning only.

Recommended next task: qualify native product/component identification and
bounded auxiliary-part admission in an isolated fixture, and specify a MEL
consumer interpretation contract before attempting Float32 publication.