# GIGE-MEL-MSTREAM-003 — Native Aravis qualification

[Design and SDK audit](GIGE-MEL-MSTREAM-003-design.md) ·
[PR #72](https://github.com/zackboll/ams-gra-gige-mel-provider/pull/72)

- Starting and final merge base: `8aeedc765f38f6fcecdf3d1eef38bbdc55624a26`
  (merged PR #71 on `main`, including PRs #68–#70).
- Implementation commit: `5e8a373320cc9713962bfb7e4772eb7971ee9052`,
  tree `94464ec2f07c941069e6e63caddb0f52ddc27980`.
- Native environment: Linux x86-64, GCC 14.2 and Clang 19.1.7, Aravis 0.8.36
  release commit `97ff5e330919d7a44b871df4eda669feeafdf342`, checksum-verified
  release archive. UDP socket path; no SDK source or header edits.

## Native reception and wire history

`aravis_multistream_contract` uses one fixture GVCP endpoint and two
independent GVSP destinations through real `ArvGvDevice` and `ArvGvStream`
objects. The test profile is explicitly injected and is not a production
catalog entry. The socket listener for discovery answers loopback sources
only; this is not network-isolation evidence. No hardware was contacted.

| Scenario | Evidence |
| --- | --- |
| Mixed fresh batch | Requested order `[1, 0]`; product 100: 13×3 Float32, 52-byte pitch, 156-byte readable extent. Product 200: 9×5 Mono16, 18-byte pitch, 90-byte extent. Exact little-endian bytes and independent native IDs/generations; eight queued buffers before Start. |
| Identical representation and shape | Two 13×3 Float32 sources with independent frame IDs and sign-distinguished bit patterns; verified by transport and product, not representation or dimensions. |
| Selection and rollback | Unknown and duplicate selections, duplicate product declaration, ignored selector write, ignored destination write, native SDK create refusal, and allocation-refusal injection. No Start or successful partial publication. Successful cleanup restores each original IP, clears owned ports, and restores selected channel. |
| Fencing and recovery | Ignored selector restoration or port cleanup fences new setup. A peer keeps receiving after receiver-local retirement. SDK-result seam after actual command effect exercises compensating Stop, uncertainty, no repeated Start, idempotent fixed receiver stop, and explicit close recovery. This is not lost-ACK wire qualification. |
| Leases | Starving one four-buffer pool does not starve its peer. Retained bytes survive local stop, rejoin, final stop, close and explicit reopen. Weak native finalization observations count all 12 allocated buffers exactly once after the five held leases release. No old buffer recycles to a new run. |
| Budget | 64 MiB/frame, 256 MiB/pool, 384 MiB per opened device. A 512 MiB batch or live join is rejected before setup; retained 192 MiB plus 256 MiB is rejected, while 128 MiB plus 256 MiB is accepted. Accounted allocation is the actual native pixel storage, not RSS or socket memory. |
| Validation and loss | Changed native byte order is refused before Start. Wrong format and short extent are rejected; incomplete traffic produces a local timeout and incomplete count. The actual Aravis heartbeat observes privilege revocation and both blocked receivers return disconnected. No additional adapter acquisition command or reclaim follows loss. |

Representative condensed wire histories (`+` = programmed port, `−` =
cleared port; discovery's select/restore is included):

```text
Mixed batch + rejoin:
  select 1,0 ; preflight select 1,0 ; select 1, port1+, select 0, port0+, Start
  port0−, port0+, port0−, Stop, port1−, select 1,0
Failed setup (second port write ignored):
  preflight select 1,0 ; port0+, select 1, port1+ [ignored], select 0
  port1−, select 1,0, port0− ; no Start or Stop
Command uncertainty:
  Start, compensating Stop, explicit close Stop [recovery]
  Start, final Stop [uncertain], explicit close Stop [recovery]
MEL (live join):
  select 1,0 ; port0+, Start ; select 1,0 [preflight]
  select 1, port1+, select 0 ; port0−, port0+ ; Standby: port0−, Stop, port1−, select 1,0
```

## Standard MEL integration

The existing provider produces two discoverable standard Image capabilities
under one Control, with explicit Float32 agreements for IDs 100 and 200.
Omitting one agreement fails initialization. Products use independent registered
destinations and workers. The test verifies the exact FrameHeader geometry,
storage size, band count, integration duration, frame ID and test clock, and
matches each source lease retirement to its callback before comparing bytes.
Disabled channels never receive callbacks; rejoin while a peer remains active
does not reissue Start. Standby retires both and issues one final Stop.
Without the virtual clock both native sources are rejected by the existing
timestamp gate. No time synchronization or production integration-start claim.

The controlled **live-join** case qualifies both backend batch and sequential
MEL enable. The **batch-only** variation qualifies backend batch reception and
independent local retirement; individual MEL enables cannot create the required
batch and are explicitly refused. No pre-armed strategy is implemented.

## Regression campaigns and scope

- SDK-free GCC Debug/Release, Clang Debug, ASan/UBSan and TSan: 65/65 in each.
- Native Debug: all Aravis cases including new wire test, Pleora and GenTL
  fixture cases passed in the combined campaign. An unrelated SDK-free
  `controlled_gvcp_loopback` thread-count assertion failed once during a
  concurrent build; it passed on another run. Separate native campaigns sharing
  UDP 3956 must be serialized across build directories.
- Native Aravis ASan/UBSan and TSan campaigns: 11/11 each, including the full
  pinned loopback and multi-stream contracts. The full campaigns preceded the
  final Clang warning fix and diagnostic wording change. Uninstrumented vendor
  SDK, with the existing executable-local GigE/GLib TSan suppression boundary;
  this is not a race audit of SDK internals.
- Repeated Debug: 12 process repetitions × 12 double-receiver cycles (144),
  with concurrent waits and stop/close. No repeated acquisition commands,
  deadlocks, or data/ownership mismatches observed.
- Installed SDK-free Release and combined Debug Image, multi-Image, mixed,
  Stack, and task examples/consumers ran. Aravis package isolation passed;
  Pleora runtime dependencies resolved with the fixture library path. No
  installed headers or vendor payloads changed. The exact-base profile module
  was rejected (`unsupported profile interface revision`) and a matching
  rebuilt module loaded.
- Singleton Release Fake smoke timing: 12 alternating baseline/implementation
  six-frame captures; 70 ms median wall time for both (69–71 ms and 68–70 ms).
  Median peak RSS was 12,772 KiB on both builds in 12 captures per build.
  The same bounded four native buffers and no extra pixel copy are used. This
  frame-rate-limited fixture does not measure saturation throughput or prove a
  physical camera performance bound.
- Doxygen 1.14.0 site validation, traceability and evidence index negative
  controls, MEL/JSON pins and proprietary/whitespace checks passed. One
  [tracked GenTL Doxygen warning](../documentation-warnings.md) remains.

Additional runs and hosted CI are tracked in the PR. Independent technical
review is requested there; GitHub listed no eligible independent collaborator
to assign. This record makes no merge or release recommendation.

Remaining gates: independently review selector/destination failure handling,
device-wide ownership and timestamp boundaries. No physical detector, auxiliary
payload extraction, native Pleora/GenTL multistream, packet resend or physical
clock qualification. Recommended next task: on an authorized isolated fixture,
qualify the target detector's exact profile and both primary payload/clock
contracts before attempting an auxiliary product.