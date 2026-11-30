# GIGE-MEL-MSTREAM-002 — Qualification

Executed 2026-11-29 on Debian 13 x86-64. Starting and last fetched `origin/main`:
`1fe4b311254d0dcc86de483008fbeb5b85e6a144` (PR #68). Tested implementation:
`2a75b1e06a63bbdc77d1a3d9e90515487996dd0f`, tree
`4f70c0764b1670f64861048a5bd98043397218aa`. The follow-up evidence commit changes
only documentation and one internal Doxygen parameter description.

## SDK-free provider contracts

| Local lane (`GIGE_MEL_TEST_CONTROL_AUTHORITY=ON`) | CTest |
| --- | ---: |
| GCC 14.2 Debug | 63/63 |
| GCC 14.2 Release | 63/63 |
| Clang 19.1.7 Debug | 63/63 |
| GCC ASan/UBSan (`detect_leaks=1`, `halt_on_error=1`) | 63/63 |
| GCC ThreadSanitizer (`halt_on_error=1`, no suppressions) | 63/63 |

`provider_multistream` passed **30 consecutive runs in GCC Debug and 30 under
TSan**, including concurrent callbacks, disable/detach against admitted and
not-yet-admitted delivery, lifecycle reentry rejection and final Control release
on transport workers. No sanitizer report. Fixture A exercises real standard
MEL consumers at 10 Hz and 5 Hz, byte-exact Mono8/Mono12 and padded-row removal.
Fixture B uses three products under one opened device, verifies one receive owner
for products 100 and 300 and another for product 200, and varies geometry, native
frame ID, ROI, exposure, clock and FOV independently. Receiver instrumentation
checks start, reuse, subscription retirement and rollback (including a failure
injected after receiver creation and before thread launch). Rejected descriptors
and unsubscribed leases do not consume destinations. A held buffer does not
starve sibling products; bytes survive disable, detach and Control destruction.
Health, fault isolation, Standby and Stack/task admission are also exercised.

`provider_public_multistream_consumer` runs the shipped source example through
the production provider. As a negative control, the same executable was run
with the shared library built from the exact base; `ldd` verified substitution
and `Control::init()` failed. Existing join-gate and Health teardown tests caught
intermediate ordering regressions; both pass without changing those tests.

```sh
cmake --preset tsan -DGIGE_MEL_TEST_CONTROL_AUTHORITY=ON
cmake --build --preset tsan --parallel 2
TSAN_OPTIONS=halt_on_error=1 ctest --preset tsan \
  -R '^provider_multistream$' --repeat until-fail:30
```

## Native regressions and scope

Combined GCC Debug passed **137/137** with Aravis 0.8.36 (Fake and loopback),
Pleora eBUS Pv 6.5.3.7155 with matched GenApi 3.4.1 and the EMVA GenTL 1.6
controlled producer fixture. Focused Pleora TSan passed **3/3** (SDK, register,
MEL); only the SDK contract uses the existing independently audited
[GenApi exception](../pleora-tsan-exception.md). The native byte oracles now
capture expected bytes in the test-only decorator while the original source
lease is valid. Positive publication tests still compare actual MEL bytes to
that oracle and separately require source retirement before consumer entry.
There is no additional production image copy. Existing unqualified native
timestamps still block production MEL delivery.

No physical camera, vendor GenTL producer, native multi-stream receiver,
auxiliary payload decoder or production clock was operated or qualified.
The full hosted Aravis sanitizer matrix is tracked separately in
[PR #69](https://github.com/zackboll/ams-gra-gige-mel-provider/pull/69); the
local native matrix above does not claim full sanitizer coverage of vendor code.

## Installed surface and documentation

- Fresh SDK-free Release and combined native Debug installs passed the standalone
  singleton and multi-Image capture examples, ordinary MEL consumer, and installed
  Stack and task consumers. Dynamic singleton `mel_capture` passed both installs.
- The combined install passed `verify_package_isolation.py`. Installed headers
  match the exact base byte for byte; the provider SONAME, direct dependencies,
  declared factory signatures and package structure are unchanged. A MEL consumer
  built against the exact base ran against the new Release provider with `ldd`
  confirming substitution.
- Matched-C++ profile loader, identity-closure, Cognex, policy, navigation and
  FOV tests passed in the local matrix. No installed or profile-module interface
  or build-identity input has changed.
- Pinned upstream and JSON integrity, proprietary index/history guard, whitespace,
  traceability and evidence-index validation (with negative controls), and the
  Doxygen 1.14.0 documentation site validation passed.

The next task should qualify an actual camera profile's product declarations and
selected acquisition sequencing in an isolated SDK fixture, before admitting a
native auxiliary representation or claiming physical reception/time behavior.