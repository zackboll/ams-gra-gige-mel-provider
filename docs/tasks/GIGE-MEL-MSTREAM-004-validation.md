# GIGE-MEL-MSTREAM-004 — Pleora multi-stream validation

Independent review of the original implementation found two retirement and
closure failures. See the [R1 correction and requalification](GIGE-MEL-MSTREAM-004-R1-validation.md).
The original Native eBUS results below are unchanged.

[Design and pinned SDK audit](GIGE-MEL-MSTREAM-004-design.md).

**Disposition: controlled SDK candidate for independent technical review;
native eBUS multi-stream is not qualified or production-enabled.**

Starting and final base: `773bdf33d614ea38d97a41100657aefcf186cc4f`, the
fetched merge of PR #72. Local runs: Debian x86-64, GCC 14.2 and Clang 19.1.7,
eBUS Pv 6.5.3.7155 and GenApi 3.4.1. No physical cameras or vendor changes.

## Level A: controlled SDK buffers and lifecycle

`pleora_multistream_contract` executes the Pleora device transaction and
canonical Pleora host-copy path. Each recorded receiver owns eight real
`PvBuffer` objects. Destination writes, lock state and camera-command outcomes
are controlled, not eBUS wire operations. The exact same test profile class
and instances are used for controlled Pleora and native Aravis fixture admission
in the combined build. Both report identical transport IDs, product descriptors,
effective geometry/timing and two matching MEL Image labels and UUIDs, in both
Float32/Float32 and Float32/Mono16 topologies.

| Contract | Observed evidence |
| --- | --- |
| Admission | Discovery selects/verifies/restores without host/native pool or destination setup. Duplicate stream/product/channel, mismatched count, payload and endianness, unqualified retirement and fixed-plan config/register bypass rejected. Actual GenApi integer/enum selector methods are exercised separately in `pleora_sdk_contract`. |
| Startup and failures | Reversed selection preserves published order. Both host pools and both native receivers prepared before Start; exactly one enable and camera-wide Start. Host/receiver/pipeline/destination failures publish no partial result. An uncertain start has one compensating Stop. Uncertain last Stop is not replayed by a second `stop()` or close. Cleanup diagnostics fence restart and survive explicit close. |
| Independent retirement and join | Controlled join/rejoin never enables, disables or starts the camera again. Nonfinal retirement restores only its own destination and leaves the lock and peer active. Failed join with failed restoration still allows peer receive. A controlled batch-only policy rejects partial fresh start and rejoin; it permits independent retirement. |
| Frame integrity | Real `PvBuffer` exact PFNC and occupied-width facts, padded rows, distinct content at identical formats, exact IEEE-754 bits, Mono16 and same-width format refusal. Frame IDs, receiver/configuration generations, transport/product IDs and invalid production time preserved. The native return counter asserts exactly one release, including when the host pool is full. |
| Memory | Eight native slots and four copied slots per run. 32+32 MiB declared payloads are rejected before setup (768 MiB projected). A 16+24 MiB batch charges 480 MiB; with four retained 16 MiB host slots and a live 24 MiB receiver, rejoin requires 544 MiB and is rejected. Dropping two leases permits rejoin at exactly 512 MiB. Large native reservations are modeled here, not SDK RSS measurements. Retained leases remain byte-exact across stop, close and explicit reopen. |
| Concurrency and faults | Two native `next` calls must rendezvous before either proceeds. Close waits while receiver zero owes a buffer return and races peer stop without duplicate native cleanup. Timeout, incomplete, same-width rejection, local retrieval/return faults and shared loss are covered. Twelve separate process repetitions completed 144 pair/acquire/retire cycles. |
| Standard MEL | One Control; products 100/200 with independent buffers/listeners and Float32 agreements only for Float32. Positive callbacks use the test clock; source leases have retired before their callbacks. Image bytes, stripe-free packed rows and FrameHeader geometry, time, sample size and frame identity checked. Disable leaves the peer progressing; Standby retires both; no callbacks while disabled or with unqualified production time. |

Condensed controlled histories (`setN` and `restoreN` include address/port
readback; `hostN` precedes SDK setup):

```text
reversed batch: select1 select0 host1 host0 open1 set1 pipeline1 open0 set0 pipeline0 enable Start
retire/rejoin:  retire0 restore0 host0 open0 set0 pipeline0
explicit close: Stop retire0 retire1 disable restore0 restore1 close
ignored port1:  host0 host1 open0 set0 pipeline0 open1 set1 retire1 retire0 restore0 [no Start]
uncertain start: enable Start Stop retire1 retire0 disable restore1 restore0
```

The device lock covers control, membership and teardown, not receive. Native
receive and release hold only the wrapper and receiver guards; close takes the
device and receiver guards but never the wrapper guard. The host slot and its
accounting token are independent of SDK, profile and device lifetime.

## Level B: actual native eBUS reception limits

An isolated Linux user/network namespace with only loopback reused the
MSTREAM-003 wire fixture. An explicit SDK probe (not the production factory)
connected one real `PvDeviceGEV` by IP and disconnected successfully. At rest,
`GetIntegerValue("TLParamsLocked", value)` observed `0 → 1 → 0` across successful
`StreamEnable(1)` and `StreamDisable(0)`. Different channel arguments do not
give independent locks. The fixture recorded privilege claim (`0xa00=1`),
heartbeat interval (`0x938=5000`), and privilege release (`0xa00=0`). Both
channel-specific `PvStreamGEV::Open` calls failed `25 NOT_FOUND` (no suitable
data receiver). No destination, pipeline or acquisition command was attempted
after those failures. This does not establish failure on every real interface.

A separate execution of the existing `pleora_veth_audit.py` with `--scenario
aravis --mode disabled --frames` reached one actual user-mode receiver/Pipeline
Start, successful Retrieve/Release, Pipeline.Stop and Close. Buffer operation
reported `1538 NO_LICENSE`, and `RequestMissingPackets` was neither readable nor
writable in that mode. This was single-stream, stream-only evidence; do not
combine it with the two-channel control probe to claim two successful receivers.
No determination of simultaneous native reception, live join, active selector
or destination restoration, or independent native retirement was possible.
Production eBUS refuses native plans; there is no runtime qualification override.

## Local campaigns

- SDK-free GCC Debug and Release, Clang Debug, ASan/UBSan and TSan: **65/65 each**
  with opt-in controlled authority tests and isolated loopback reruns. Initial
  parallel campaigns hit the existing GVCP thread-count assertion; isolated
  reruns passed. No failure was suppressed.
- Combined GCC Debug Aravis/Pleora/GenTL: **142/142**, including actual Aravis
  multi-stream loopback, controlled Pleora contracts and 60 labeled GenTL cases;
  the two focused Pleora tests passed again after adding selector assertions.
  Pleora-only Clang, ASan/UBSan and TSan: **7/7 each**. The existing exact-report
  GenApi lock-order exception remains confined to its audited SDK executable;
  no new suppression for the multi-stream test. This is not instrumentation of
  vendor binaries or a successful native eBUS teardown under TSan.
- Installed SDK-free Release and native Debug Image, multi-Image, mixed, Stack
  and Task consumers passed. Aravis package isolation passed with an absolute
  install prefix; Pleora's optional diagnostic resolved its external dependencies,
  and the common provider remained SDK-independent. Exact matched profile-module
  tests passed without interface or build-identity changes.
- Singleton controlled MEL smoke (12 alternating runs each; MSTREAM-003 Debug
  artifacts vs implementation): median wall time 167.1 vs 166.2 ms; median peak
  RSS 24,680 vs 24,638 KiB. Includes SDK initialization, fixture and provider
  work. Fixture timing cannot establish physical throughput or SDK saturation.
- Dependency checks verified the 120 upstream MEL files, 2 JSON files, pinned
  Aravis release archive, GenApi archive and all 1,464 external SDK manifest entries.
- Doxygen 1.14.0, link and anchor validation, MEL traceability, qualification
  index negative controls, proprietary content and whitespace checks passed.
  The existing [GenTL Doxygen warning](../documentation-warnings.md) remains.

Remaining gates: successful native receive and restoration with an entitled
two-channel fixture, independent review of this transaction, native live-join
and retirement qualification, and production clock evidence. No auxiliary
payload, deinterleaving, physical throughput, hardware or timestamp claims.