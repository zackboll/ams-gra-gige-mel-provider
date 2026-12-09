# GIGE-MEL-TIME-001A — selected native timing observation design

## Baseline audit (before implementation)

Fetched `main` at `afbd3f8f31041e8d6fac0237b3a68be15fb0649e`, tree
`9e5537464a7a462f2b38e73be4c8d7d741c934a4`, including PRs #72–#75.

| Surface reviewed | Finding and implementation boundary |
| --- | --- |
| `include/gige_mel/backend.hpp` | The installed API already has transport and product IDs, generations, frozen frame metadata, a move-only lease, topology and transactional selected start. The qualified `FrameTimestamp` is a different contract. No installed API changes. |
| `aravis_backend.hpp/.cpp`, `aravis_time_probe.cpp`, `tools/aravis_diagnostic.cpp` | Singleton `time_probe` opens an exact device, reads `configuration()` and a strict timing context, then `create_stream()`/`start()`. Fixed plans explicitly reject those legacy entry points. The CLI hardwires the default backend/profile; retain it and its schema v2, and expose the new operation as an uninstalled composition entry point, not camera discovery or a new hardware CLI. The v2 serializer and exclusive-output guard are reusable. |
| `aravis_stream.hpp/.cpp` | Each `Run` owns a receiver, frozen generation and bounded pending array. A multipart pop validates the whole allocation, builds disjoint slices and creates one shared `LeasedBuffer` owner. Cancellation swaps away pending leases under the run lock and destroys them outside it. Observation currently rejects multipart; plain observation reads SDK facts before releasing the popped reference. Keep the exact native ownership and lock order. |
| `frame_policy.hpp/.cpp`, `camera_profile.hpp` | Multipart `NativePayloadFacts` already takes optional SDK timestamp values; validation does not use them to qualify component `integration_start`. The validated component is selected by observed Data Purpose ID, not logical ID or wire ordinal. No new profile virtual or matched-C++ revision change. |
| `frame_delivery.cpp`, `tests/support/aravis_virtual_clock.cpp` | MEL checks valid, integration-start and the configured domain before delivery, with per-product clock continuity. The separately linked test clock intentionally changes test leases only. Neither is part of this diagnostic. |
| `tests/aravis_timestamp_contract.cpp`, `tests/aravis_multistream_contract.cpp`, `tests/support/aravis_multistream_wire.cpp` | Reuse real SDK Fake and loopback tests; distinguish the fixture's independently scripted wire facts from the report's SDK provenance. Existing weak-reference counters, destination readback and command history can check retirement and one camera-wide owner. |
| `docs/aravis-integration.md`, PROFILE-001 [audit](GIGE-MEL-PROFILE-001-design.md) and [checklist](GIGE-MEL-PROFILE-001-camera-integration-checklist.md) | Preserve the camera-timing checklist and `BLOCKED_SENSOR_INTERFACE_EVIDENCE`. The logical IDs and transport topology of the fixture are not detector evidence. No physical-camera execution. |

## SDK evidence

Aravis 0.8.36 release archive SHA-256
`246deaa0042a387ff1bc00332d0fb80537ce14abde2c28d1a54c91f17adc51bf`,
release source commit `97ff5e330919d7a44b871df4eda669feeafdf342`. Audit public
`arvbuffer.h`, `arvgvstream.h`, `arvgvdevice.h`, and the pinned implementation:

- `arvgvstream.c:458,466,480–484,499,522–528` records host wall time at leader
  processing, consumes the leader's ticks, and chooses converted nanoseconds
  or host-wall-time fallback for **both** image and multipart leaders.
- `arvgvstream.c:1613,1640` samples frequency at each stream's construction,
  ignoring read error (zero). The diagnostic's separate accessor call does
  not measure that sample. The public API does not expose the chosen branch,
  stream frequency sample, or retained raw leader ticks. `arvgvspprivate.h`
  conversion uses unchecked unsigned arithmetic; report the resulting public
  `guint64` exactly and do not undo the conversion. No SDK modifications or
  private-structure access. No known documented raw-tick component here.
- The in-process Fake branch is independently known from SDK source
  (`arvfakestream.c:93`, `arvfakecamera.c:786–787`): host wall clock at fill for
  both fields. This is not the native GigE fixture. GigE always reports
  `actual_stream_timestamp_path=unverified`, even for zero diagnostic frequency
  or equal system and buffer timestamps. No physical event, epoch or accuracy
  follows from either value.

## Ownership and limits

Store receiver-local admitted-payload occurrence, category and optional SDK
values as owned metadata. Stamp once at admission on the receive owner, not
per part; keep it with each pending sibling's lease and native component key.
Use verified fixed channel selection, not product or transport IDs, as the
channel fact; a singleton without channel evidence reports absence. Plain
image identity is a scoped singleton field, not an inferred device identifier.
Retiring the last shared owner still releases/requeues exactly one SDK buffer.

The selected observer borrows an explicit Aravis backend (which already owns
the selected profile), opens once after exclusive file creation, and calls
`start_acquisition()` once with the exact ordered batch. It uses round-robin
polls of at most 5 ms and one steady-clock receive deadline, with no extra
receiver, task or pixel storage. A complete report requires all declared
products of each requested payload; a timeout returns count deficits in the
failure diagnostic, not a success with partial observations. Bounds: 8
transports (adapter limit), 32 payloads each and 10 s (legacy limits), at most
4 components per payload and 1024 total logical observations. Retain only
bounded identity strings (256 bytes per input/value) and metadata, and write
4 KiB lines within a 2 MiB file budget after cleanup.
Native setup/retirement have separate SDK bounds, including command and
receiver-finalizer latency. This is not hard real time.

Cancel every handle, then use the existing Aravis device close coordinator to
retire the entire selected set before releasing the device. This avoids
initiating `AcquisitionStop` in a wrapper and then retrying it in close. The
diagnostic close must also report rather than retry any uncertain outcome left
by a failed start's existing compensation. Keep the primary and cleanup
errors separate, and discard incomplete output (including render/flush/close
failure). Use a trusted output directory, as with the legacy probe. Opening
and acquiring can claim control, configure destinations and issue commands;
metadata readback itself performs no acquisition. Do not run on hardware
without separate authorization.

An SDK-independent JSONL reader is justified: exact unsigned values and
receiver-local identities can be compared offline without attaching a camera.
Restrict comparison to each receiver generation, show restart boundaries
without bridging their clocks, and associate siblings only by their explicit
parent observation. Do not unwrap, align transports or infer exposure timing.

[TIME-001A-R1](GIGE-MEL-TIME-001A-R1-design.md) closes an offline completeness
gap found in independent review. The selected observer does not restart a
receiver within a completed report; separate reports remain independent clock
boundaries even if their generation tokens match.