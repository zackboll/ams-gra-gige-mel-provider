# GIGE-MEL-REF-TIME — Reference integration-start provenance

**Disposition: `TIMESTAMP_PROVENANCE_BLOCKED`.** Physical qualification is
`PHYSICAL_QUALIFICATION_PENDING`: no owner authorization for this task's scope
was provided, and no device or camera network was contacted. This finding does
not establish that the camera lacks a usable timestamp. It establishes that no
available source is qualified to populate MEL `FrameHeader::systemTime` for
`COGNEX` / `CIC-5000R` / `V3.7-1` on Aravis 0.8.36. See the
[validation record](GIGE-MEL-REF-TIME-validation.md).

## What time must mean

| Topic | Pinned MEL declaration | Provider policy and open questions |
| --- | --- | --- |
| Event | IR MEL [`FrameHeader.h`](../../third_party/ir-mel/include/irmel/library/irmel-types/FrameHeader.h), pin `8d9224519f12b44e0b28815755c56a32a28d24a0`: `systemTime` is the system time associated with the image, **at the start of integration** for staring images; for scanning (TDI) it is the time associated with the first line. | The current reference product is `ImageType::Staring`: the event must be the start of sensor integration for **these pixels**. Frame/trigger start counts only if its relationship to physical integration start is established. End of exposure, readout, transmission and host arrival are not substitutes. `integrationTime` is separate: the provider copies the effective exposure duration frozen for the frame, not a time origin or an offset to subtract from an unspecified event. |
| Units and representation | Constructor, accessors and field use `std::chrono::nanoseconds`; its representation is signed integral (at least 64 bits). The header has no clock-domain, validity or clock-generation field for `systemTime`. | [`FrameTimestamp`](../../include/gige_mel/backend.hpp) supplies a representable nanosecond value, explicit domain and event, source validity and `clock_generation`; [`FrameDescriptor`](../../include/gige_mel/backend.hpp) freezes them with source, image product, native frame ID, stream/configuration generations and effective configuration. Numeric zero is not itself a declaration of absence or validity. |
| Clock and epoch | The declaration says “System time” but specifies no particular clock, absolute epoch, synchronization method, accuracy or time scale (UTC/TAI). It does not on its own guarantee that a Skill interprets device-relative time as system time. | Local admission accepts an exact match to the configured `host_monotonic` (default), `device` or `utc` domain; `unspecified` is not admissible. Device-relative nanoseconds are technically admissible with an identified origin/reset contract, verified event and an explicit consumer agreement that this domain is usable. No absolute epoch is required by the C++ field for that use, but no cross-device/host/Navigation correlation follows. A use requiring a common system time still needs an agreed system clock and an independently established mapping. |
| Continuity and discontinuity | No reset, wrap, monotonicity or cross-acquisition rule is specified for this field. | [`valid_frame()` and the transport worker](../../src/provider/frame_delivery.cpp) reject invalid, wrong-event, wrong-domain and mismatched-run frames before application-buffer acquisition or callbacks. A rejected timestamp cannot establish the clock baseline. Per product, after frame admission, equal values are allowed; a decrease or changed clock generation faults the active route before delivery (the ordinary singleton worker stops). Restart after disable with a newly established mapping; do not bridge a wrap/reset/reconnect by guessing an offset. A wrap can only be unwrapped if counter width, rules and cycle ambiguity are independently resolved; otherwise treat it as a discontinuity. |

The provider copies the admitted time unchanged. Converting ticks to
nanoseconds does not change the time domain. No camera-to-host or camera-to-UTC
conversion is established here. A future domain conversion would require an
independent correlation to the agreed target clock, with offset, rate, validity
window, discontinuity handling and measured uncertainty adequate for that use.
Neither a one-time host arrival difference nor naming a UTC/PTP feature supplies
that correlation. Pending a consumer contract, do not claim MEL temporal
interoperability, synchronization or absolute time from a local counter.

## Candidate sources and reference-camera evidence

The [physical record](../cognex-cic-5000r.md#timestamp-observations-not-qualification)
reports a 125 MHz observation, 500,000,304–500,000,312 ns deltas at 2 Hz and a
drop from approximately 31,553 s to 218 s between sessions, coinciding with link
renegotiation. That is consistent with a camera-local, reset-dependent counter;
it does not identify the origin, cause of reset, counter width, wrap behavior or
the timestamped event. Historical source capture and virtual-time callbacks are
different evidence. No model/firmware-specific vendor definition of the leader,
a chunk or a frame-correlated exposure event was available in the evidence
reviewed. The feature and absence observations below are bounded to those records.

| Candidate | Value, clock and event | CIC-5000R / V3.7-1 finding and production decision |
| --- | --- | --- |
| Raw GigE Vision (GVSP) image leader | 64-bit unsigned wire field, read as high and low words; native ticks, not yet converted. The field's location ties it to a specific leader/block, not to a known exposure event. Wire width does not establish effective counter width or reset policy. | The recorded device advertises GigE Vision 1.1. No independently paired raw leader/SDK/frame/event witness or authoritative latch-event definition was found. Unknown epoch, counter lifecycle and event; **not sufficient**. |
| Stock `arv_buffer_get_timestamp()` | `guint64` nanoseconds, either frequency-converted leader ticks (native domain unchanged) or a silent host-reception fallback. Getter names no physical event; it carries no path, reset or validity indication. | The retained SDK numerics do not prove the per-stream branch. Even with that branch verified, leader semantics and continuity are still missing. Do not scale this value by 125 MHz again; **not sufficient**. |
| `arv_buffer_get_system_timestamp()` | `g_get_real_time() * 1000LL` in the GigE leader handler: host real-time epoch, microsecond clock samples expressed in nanoseconds. May jump with host time changes; neither steady host time nor a qualified UTC source. | Leader processing is reception, affected by transport/host scheduling. Neither it nor a corrected reception interval can represent integration start; **reject**. |
| Bootstrap tick frequency, GenICam `GevTimestampTickFrequency`, counter/latch/reset features | Frequency in Hz gives scale, not a sample of integration start. A latch/read, even if implemented, samples the clock at its defined latch event; it does not backdate a frame. | 125,000,000 Hz was reported; authoritative latch/reset semantics and their indications were not established. No latch/reset command is needed in this task; **corroboration only**. |
| Chunk timestamp or exposure chunk | Separate payload metadata, with units/domain/event/rollover determined by the model's GenICam definition and firmware. `src/arvchunkparser.c:154–188` reads a named integer node against a supplied buffer; it does not normalize units or qualify the event. An exposure duration chunk is not a start instant. | `ChunkModeActive=false` was observed; no supported timestamp chunk or event semantics were established. The current image policy rejects chunks; do not turn them on or relax layout admission to make them pass. **Unqualified**, not an assertion that all chunks are absent. |
| Explicit `ExposureStart`/`FrameStart` notification or line signal | A device event could qualify if it is defined against sensor integration and paired unambiguously to the exact frame across loss, reordering and restart. Units, domain and reset rules would come from the vendor definition. | `TriggerSelector=FrameStart` with trigger off was observed; that is a configuration selector, not an event report. No applicable event node, per-frame ID association or exposure-active line timing was established. **Unqualified**. |
| PTP, clock status and restart indications | Separate clock evidence, not an event source. Synchronization, if supported, requires an identified scale, lock state and discontinuity/invalidation rules. | No `GevIEEE1588`/`PtpEnable` feature was exposed in the retained inspection. Other diagnostics were not ruled out. A link change alone does not prove a reset or reliably flag every reset; **no synchronization or continuity claim**. |

### Trace through the pinned SDK

Aravis 0.8.36 source pin [`97ff5e330919d7a44b871df4eda669feeafdf342`](https://github.com/AravisProject/aravis/tree/97ff5e330919d7a44b871df4eda669feeafdf342), release archive SHA-256
`246deaa0042a387ff1bc00332d0fb80537ce14abde2c28d1a54c91f17adc51bf`:

1. `src/arvgvdevice.c:565–591` reads GVBS frequency words `0x093C`/`0x0940`
   (`src/arvgvcpprivate.h`), joins them into a `guint64`, and returns zero on
   read error. `src/arvgvstream.c:1613,1640` samples it once per stream with
   no propagated error and caches the value internally. The diagnostic makes
   its **own** earlier frequency read; that successful read does not attest
   to what the stream sampled or which branch it used.
2. `src/arvgvstream.c:458,466,480–484` stamps host wall time, extracts the
   leader ticks (`src/arvgvspprivate.h:389–401`), then converts image leaders
   at nonzero frequency, otherwise copies the host timestamp. Chunk-data
   and multipart have analogous branches; unknown payloads take host time.
   `src/arvgvspprivate.h:576–591` computes
   `floor(ticks / f) * 1,000,000,000 + floor((ticks % f) * 1,000,000,000 / f)`
   in unchecked unsigned arithmetic. At exactly 125 MHz the mathematical
   result is **8 ns per tick**, with no fractional truncation; no second
   multiplication applies to the SDK getter. The SDK result can have already
   wrapped, so a signed-representability check alone cannot prove it safe.
3. `src/arvbuffer.c:379–437` returns the two stored values. The provider's
   observation path reads the getters from the same validated SDK buffer as
   the source lease (or carries the same payload observation into its logical
   components). It performs no second conversion and cannot see the private
   stream frequency or raw leader. `actual_stream_timestamp_path` remains
   `unverified`; neither equality nor inequality of the getters is a
   provenance contract. In-process Fake timestamps are host wall time from
   Fake fill, not evidence about the Cognex.

## Smallest production gap and follow-up contract

The ordinary factory can select the matched Cognex policy and admit native
representation. Production Aravis leases still carry invalid timestamps:
plain receive assigns `FrameTimestamp{}` and multipart has no qualified
integration-start fact to propagate. [DEPLOY-004](GIGE-MEL-DEPLOY-004-design.md)
proved that the standard factory rejects those leases before writing consumer
memory; [DEPLOY-005](GIGE-MEL-DEPLOY-005-design.md) demonstrated controlled
publication only with its separately built, uninstalled qualification clock.
The missing input to the existing pipeline is a **per-frame, source-qualified
integration-start value and continuous clock mapping**. For the leader specifically
there are two independent blockers: the firmware's latch event is not established
and the stock getter offers no production proof of the branch used or of
non-overflowed conversion. Do not promote it on the strength of a successful
diagnostic frequency read or a device ID check.

An independently verified backend can already express qualified time with
`FrameTimestamp`; no MEL or generic backend interface change is needed for
publication. The installed GenICam profile seam is narrower:
[`validate_frame()`](../../include/gige_mel/profile/camera_profile.hpp) judges
facts and returns verdict/stride/span, not timestamp provenance. The optional
[`IProfileImageTiming`](../../include/gige_mel/profile/image_timing.hpp) is for
stopped-state rate/exposure configuration and readback, not per-frame time.
If a future verified source must be bound by external camera modules, first
check whether a backend-owned mapping with existing exact profile admission is
enough. A new matched profile companion would only be justified to convey a
specific, verified native contract with backend-supplied source facts; it would
require updating/checking the profile SDK input closure and rebuilding the
matching archive and modules. No SPI/ABI change or configuration escape hatch
is proposed now.

For any future camera integration, record exact identity/firmware, modes,
native source and event evidence before writing a mapper. Keep SDK provenance
and conversion in the adapter; bind the allowed timing semantics at its
profile/device boundary. Freeze the source and epoch criteria per acquisition,
pair values to the same native block and accepted frame, and document any
permitted device-relative origin with the consumer. Prove that raw ticks and
frequency yield representable signed nanoseconds using checked arithmetic (at
125 MHz, check the tick bound before multiplying by 8), or prove the SDK path
and a pre-conversion bound before trusting already-converted values. State the
rounding policy if conversion is not exact. Reject missing, ambiguous or stale
values. On an observed reset, ownership loss or other discontinuity, invalidate
the mapping and stop/fault the affected acquisition rather than silently
rebaselining. Renew state after verified stop/restart or reopen. A field with no
way to disambiguate discontinuity is not qualified merely because the samples
are nondecreasing.

Before production use, exercise the actual mapper with deterministic source,
frequency, range, association, continuity and restart negatives, including a
control disabling validation that would trip the no-write/no-callback assertions.
Then separately verify installed ordinary factory delivery on the exact camera,
including Mono8 extent/readback, timestamp/frame correspondence, held buffers,
explicit release, stop/detach/retirement and a clean new generation. Do not
enable this phase on the basis of the observation plan alone.

## Bounded physical observation plan (not authorized)

**Owner approval is a prerequisite, not inferred from a past session.** Request
explicit approval for exact-device inspection, transport ownership/acquisition,
the allowlisted volatile writes and cleanup below. Confirm a dedicated link and
no other owner before any camera traffic. Prior setup only: `enp5s0`, host
`192.168.24.10/24` secondary address, camera `192.168.24.101/24`, no camera
gateway; historical host primary and default route were unchanged. Have the
owner confirm/provision that dedicated setup; do not add addresses, scan
interfaces, broadcast on a shared segment or alter camera network configuration.
Select only the known device/address and interface (Aravis ID
`COGNEX-CIC-5000R-21874533`, MAC `00:30:53:1c:9a:65`, serial `21874533`, exact
firmware `106349-08;U;CIC-5000R;V3.7-1;0`). Abort if the interface, route,
identity, access ownership or idle state does not match. Do not use the integer
`DeviceSerialNumber=0` as a match; corroborate the serial with `DeviceID` and
the retained transport identity.

1. **Inspect first, with no feature setters or acquisition.** Confirm how the
   proposed tool opens/releases the device: a controlling SDK open can claim
   GVCP ownership and start heartbeats even when feature queries are read-only.
   Do not do that without approval of those transport side effects. Record identity/XML
   hash, SDK/library identity, ownership and link, image geometry/PFNC, active
   trigger/mode, actual rate/exposure and units/bounds/grid, access status and
   transport destinations. Read or record absent/unreadable independently for:
   bootstrap and GenICam tick frequency, read-only counter/status nodes if
   available without a latch, timestamp/reset/latch node implementation and
   documentation, chunk selectors and available entries/readback without
   selecting/enabling any, event selectors/timestamps/frame IDs, clock/PTP
   status and exposure line documentation. Fetch and retain exact-camera XML
   outside Git if allowed. Distinguish a missing feature from an access error.
2. **Acquire only if separately approved within this scope.** Expect stopped,
   full-frame 2592×1944 Mono8 at offsets 0, `Continuous`, `FrameStart` trigger
   off, Timed/manual exposure, chunks/sequence/test image off. Historical idle
   rate enable was false and its stored rate 10 Hz; confirm the actual snapshot
   with the owner (including 35 ms starting exposure) rather than assuming it.
   No attempt to fix an unexpected mode. Propose at most four legs, up to eight
   complete native frames per leg: 2 Hz/35 ms, 2 Hz/70 ms to compare exposure,
   optionally 5 Hz/35 ms on a confirmed 1 Gb/s camera link, then a new 2 Hz/35 ms
   session after verified stop to check generation boundaries. Admit only exact
   exposure/rate readback (35 µs exposure grid was observed historically); skip
   an unapproved optional leg. Writes are limited to volatile
   `AcquisitionFrameRateEnable`, `AcquisitionFrameRateAbs` and `ExposureTimeAbs`
   as needed, and the SDK's explicitly authorized stream-destination and
   acquisition control (including its stop/close writes). Before acquisition,
   audit the chosen tool against the pin for automatic transport writes and for
   finalizer behavior if Stop or ownership cannot be confirmed. Require a known
   valid packet size and a tool path that does not negotiate or set it. No packet-size, pacing, gain, UserSet,
   firmware, IP or unrelated writes. Snapshot each writable value before touch,
   read back each setter and log the exact ordered changes. Do not use a bulk
   configuration helper that writes unrelated features.
3. **Capture correlated evidence.** For each leg, log block/frame ID,
   stream/configuration generation, applied exposure/rate, a bounded capture
   of leader ticks on the dedicated link if approved, the matching SDK buffer
   and reception values, separate frequency read(s) with limitations, device
   events/line measurements if separately authorized, status, gaps/loss and
   cleanup results. Capture observation only, no qualification-clock injection.
   Match by device/stream, block ID and acquisition instance; keep the raw
   evidence outside Git. A wire comparison is a useful observation, not a
   solution to stock Aravis's lack of per-frame path evidence in production.
   Obtain a firmware-specific vendor statement identifying the GVSP field or
   alternate event, physical exposure relationship, clock origin/width/frequency,
   reset/wrap/validity and frame binding. If an independent exposure reference is
   needed, separately approve a documented exposure-active line or optical
   measurement with known uncertainty that can distinguish sensor start from
   trigger, readout and end. Do not infer event identity from exposure/rate sweeps
   alone. No reboot, induced link loss, clock reset, trigger/line reconfiguration
   or PTP/chunk/event enablement in this plan.
4. **Bound and restore.** Cap observation at 10 minutes total, with acquisition
   limited to 15 seconds per leg (including waiting for frames) and the final
   two minutes reserved for cleanup. Stop on the first unexpected feature or
   readback, SDK/protocol error, incomplete or missing frames/deadline, suspected
   clock jump, ownership loss or interrupted operation; retain results, no
   retries. On normal exit or exception, release source leases, request/verify
   Stop and retire the stream; restore only the allowlisted values and transport
   state while still confirmed owner, compare fresh readback with the original
   snapshot and then release control. Expect idle, all destinations/volatile
   settings restored and no active receiver. Never attempt writes after losing
   authority; if stop/restore cannot be verified, stop traffic, record an
   unconfirmed state and hand off to the owner without reconnecting or writing
   blindly. The run cannot pass with unverified restoration.

An inspection may identify a candidate, not qualify production. The missing
vendor/measurement facts and a trustworthy per-frame acquisition path must
both be resolved before enabling any ordinary exported-factory Image callback
on this camera.