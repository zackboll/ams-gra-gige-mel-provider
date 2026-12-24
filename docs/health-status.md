# Partial provider Health and diagnostic snapshots

## Virtual task session ownership (GIGE-MEL-045)

For the explicitly recording-qualified [virtual task profile](task-scheduling-provider.md),
MFA_Status reports Operate while a genuine task-admission session is owned,
including between tasks. It never asserts physical sensor activity or task
completion. Standby/detach retirement unpublishes that ownership; rejected mode
commands do not publish Operate. Existing acquisition_state/counters remain
Image/Stack-only and the 12-field detailed schema is unchanged. Subsystem CSCI
uses Operational for a task session, not Imaging. Ordinary cancellation leaves
diagnostic history, retained BIT completions and revision untouched; normal
Health/BIT sampling still observes existing configuration/acquisition faults.
No source calls run under Health state locks.

This is a **partial Health implementation** for the experimental Mono8
image-stream profile, not full Health or MEL conformance. It reports observed
software-provider facts, not physical-health certification. No hardware/SDK
combination, hardware BIT, calibration, security audit, navigation, temperature,
transport packet statistics, synchronized UTC clock, or hardware inventory is
qualified or fabricated. The [provider-software BIT profile](software-bit.md)
adds observed-state results/current software faults, with host UTC wall-clock
estimate timestamps only; it is not physical-health certification.

- <!-- subpage --> [Provider-software BIT](software-bit.md)
- <!-- subpage --> [Software subsystem status](subsystem-status.md)

## Public MEL surface

After successful Control initialization, discovery contains Image, C2, and
`ChannelType::HealthAndStatus`. Existing Image/C2 UUIDs remain unchanged. Health
uses manager-local UUID bytes all zero except final byte 3 and label
`<instance>/health`. Use its advertised identity and matching type; one Health
attachment per manager is allowed. No Image listener or buffers are required.
Reattachment after detach creates fresh callback-registration state.

The exact Health metadata capability set is `ChannelCommsTestRep`, `MFAStatus`,
`MFAStatusDetailed`, `BITStatus`, and `SubsystemStatusResp`, independent of
callback registration. All image geometry
and storage fields (width, height, pitch, image/buffer size, bit depth, bands)
are zero. No reserved capability enum is repurposed.

Implemented Health-specific registrations are `MFA_Status`,
`MFA_StatusDetailed`, `BIT_Status`, and `SubsystemStatusResp` (the bounded
[provider software subsystem profile](subsystem-status.md)). The first nonempty
callback succeeds; empty returns
BadPointer on a usable channel; duplicate returns Fail. Registration on a
detached channel or from **any provider callback on the thread**, including
another manager's callback, fails. There is no replacement or unregister API.
The other four registrations (LFStatus, DiscreteStatus,
MFA_SecurityAuditRecord, NUC_TempData) return `NotSupported` on a live attached
channel, enabled or disabled. Provider-wide callback reentry, unavailable
Control and detached handles return `Fail` first. Neither form of rejection
retains/invokes the callable or affects acquisition.

### Required metadata status (GIGE-MEL-041)

| Registration | Annotation | Status | Reason |
| --- | --- | --- | --- |
| `MFA_Status`, `MFA_StatusDetailed`, `BIT_Status`, `SubsystemStatusResp` | Required | **Partially supported** | Software-provider profiles described here and in the linked documents |
| `DiscreteStatus` | Required | **Unresolved:** NotSupported, unadvertised | `BLOCKED_BY_UPSTREAM_CAPABILITY_ENUM`: no pinned enumerator; no discrete provider source beyond existing reports |
| `MFA_SecurityAuditRecord` | Required | **Unresolved:** NotSupported, unadvertised | `BLOCKED_BY_UPSTREAM_CAPABILITY_ENUM`, and no genuine provider security event source |
| `LFStatus` | Required if local functions | NotSupported | No local functions |
| `NUC_TempData` | Optional | NotSupported | No sensor source |

The pinned `ChannelMetadataCapabilityType` has no enumerator for
`DiscreteStatus`, `MFA_SecurityAuditRecord`, or `NUC_TempData`, and
`ChannelCapability` expects unadvertised registrations to return NotSupported
on the usable path. Reserved values are not repurposed. The lifecycle-first
rejection described above also applies to these three types. Nothing is
retained, invoked or recorded in diagnostics.

See the [GIGE-MEL-041 design](tasks/GIGE-MEL-041-design.md) for the contract
analysis, event-source investigation and prepared upstream issue, and the
[validation record](tasks/GIGE-MEL-041-validation.md).

Inherited keep-alive and correlated communications remain available even while
Health reporting is disabled. Health accepts no image buffers: both register
and unregister return NotSupported on an attached usable channel, without
retaining or modifying the supplied buffer. Callback-context and detached calls
retain their established Fail rejection precedence.

## Current state, not diagnostic-history inference

GIGE-MEL-044 extends this existing software acquisition state to the exclusive
source-backed StackedImage stream as well as Image. The table's ownership and
failure rules apply to either. Stack callback non-success is terminal without
implicit buffer release. Operate never asserts physical scanning or TSI quality;
see the [stack profile](stacked-image-provider.md).

The settled-state mapping is evaluated from one captured core snapshot:

| Observed condition | MFA_State |
| --- | --- |
| Configuration is not known valid | Degraded |
| Valid configuration, owned Image acquisition with observed terminal failure | Degraded |
| Valid configuration, owned Image acquisition without observed terminal failure | Operate |
| Initialized, valid configuration, no owned Image acquisition | Standby |
| Defensive uninitialized case (not normally publicly attachable) | Unknown |

During timing apply/readback, a previously valid configuration reports
`Unknown` and describes the in-flight transaction rather than idle readiness.
An existing recovery requirement or acquisition-path failure stays `Degraded`.
See the [full state and provenance matrix](tasks/GIGE-MEL-SURFACE-HEALTH-design.md#state-and-provenance-matrix)
for Stack, virtual tasking, prepared ownership and retirement.

All reports use `StateTransitionStatus::NotTransitioning`. State descriptions
explain these observations; the human-readable mode describes the experimental
Mono8 image-stream profile with software BIT and explicitly disclaims TaskSched,
scanning, hardware BIT,
calibration and ModeCmd. `MFA_Status` has no timestamp, command ID or typed mode
field. About identifies `ams-gra-gige-mel-provider (software provider)` version
0.1.0. Physical serial, hardware version and bootloader version are empty. The
logical device selector is **not** a physical serial. The component list is
empty because this profile does not report components, not because hardware
is asserted to have none.

**Standby** means idle with known valid configuration and able to accept an
explicit Image enable attempt. It does not prove a disconnected camera has
reconnected. **Operate** means logically owned acquisition without an observed
terminal fault; it does not promise a frame in each interval. **Degraded** means
configuration invalidity or a current owned acquisition fault, not a general
hardware-health verdict.

Terminal receive errors (including unexpected stopped), clock-contract failures,
and Image listener exceptions mark the owned acquisition failed. Listener
exceptions increment callback_failures, not stream_failures. Explicit Image
disable removes that acquisition and its current failure; repeated enable while
faulted remains rejected. Invalid configuration remains invalid until actual
valid readback establishes readiness. Valid readback after partial apply failure
is represented accurately even though that command failed.

During Image cleanup, the provider retains a strong acquisition owner through
worker shutdown and stream stop, clears `image_active` and the weak acquisition
publication together under the state mutex, then releases its stream owner
outside that mutex. A fresh Health snapshot after this unpublication reports
idle/Standby (when configuration is valid), even if backend stream destruction
is still finishing. This avoids a false running/Operate interval and prevents
ordinary external cleanup from transferring final stream destruction to Health
sampling under the state mutex. Enable's exception cleanup unpublishes both
fields while its local acquisition owner still exists. Neither Health nor C2
disable clears Image state because cleanup retains the owned-stream guard.

Neither nonzero historical counters nor last_error imply Degraded. Ordinary
command rejection, receive polling timeout, no-buffer drops, nonterminal rejected
frames and contained Health callback exceptions do not independently degrade
current acquisition. Counters and last_error survive Health disable/detach and
successful recovery. A failed create_stream/start attempt that retains no
acquisition remains **idle**, with the failure in diagnostic history. This is an
observation limit, not a reconnect probe or new fault-latching policy.

## Detailed-status schema 1

Every report starts with these 12 unique provider-defined names, in this
order. Prepared Image and timing-capable devices append extra fields. Strings contain no
invented units or timestamps. Integer values are
locale-independent unsigned decimal, without grouping or a sign.

| Name | Value / meaning |
| --- | --- |
| `gige_mel.health_schema` | Literal `1` |
| `gige_mel.backend_id` | Selected backend identifier, copied before publication starts |
| `gige_mel.device_id` | Configured logical device selector |
| `gige_mel.configuration_valid` | `true` or `false`: last committed acquisition-authorization latch, independently of ownership and native fences; not current timing readback during `applying` |
| `gige_mel.configuration_generation` | Current provider configuration generation; advances after attempted apply/readback, not schema rejection |
| `gige_mel.acquisition_state` | `idle`, `running`, or `faulted`: acquisition ownership and observed failure, independent of configuration validity |
| `gige_mel.delivered_frames` | Cumulative frames admitted to Image listener delivery (including a listener that subsequently throws) |
| `gige_mel.dropped_no_buffer` | Cumulative frames dropped because no registered consumer slot is free |
| `gige_mel.rejected_frames` | Cumulative frames rejected by layout/completion/generation/time validation |
| `gige_mel.callback_failures` | Cumulative contained consumer exceptions across Image and metadata callbacks, including Health |
| `gige_mel.stream_failures` | Cumulative Image worker terminal receive, terminal clock and worker exception failures; not Image listener exceptions or create/start failures before ownership |
| `gige_mel.last_error_history` | Existing latest historical diagnostic text, possibly empty or retained after success |

Prepared coordination also uses `preparing`, `retiring` and
`retirement_unresolved` for `acquisition_state`. The last value means no
further enable is allowed on this session, even after local receiver
retirement. It reports Degraded, not proof of a hardware stop. Appended fields
are `gige_mel.image_coordination` (`prepared_all_receivers` or `prepared_whole_group`),
`gige_mel.prepared_receivers_owned`, `gige_mel.image_subscriptions_owned`,
`gige_mel.image_subscriptions_faulted` and `gige_mel.image_route_clock_faults`.
Counts describe published local ownership and observations, not camera
telemetry. A terminal transport fault fences every owned subscription; a
dormant route clock fault can be observable with no faulted subscription.

In `prepared_whole_group` mode, `gige_mel.prepared_retirement_outcome` is
`none` until a retirement outcome is available, then `retired`,
`acquisition_unresolved`, `cleanup_unresolved`, `control_lost`, or `unresolved`
if no typed result could be established. `retired` requires successful native
retirement under the admitted contract, the adapter diagnostic check and local
unpublication, not merely worker join. A new start resets the last successful
outcome. Cleanup failure diagnostics remain appended to `last_error_history`
even if another diagnostic is reported. Repeated disable and Control replacement
do not clear the fence; retire the manager to close the open device.

### Multi-image timing fields

Only devices with the `IMultiImageTimingConfiguration` companion append these
fields (GIGE-MEL-MSTREAM-007), before the prepared fields if any:

| Name | Value / meaning |
| --- | --- |
| `gige_mel.image_timing_state` | `current` (valid actual timing), `applying` (a transaction may be partially applied), or `invalid` |
| `gige_mel.image_timing_recovery_required` | `true` if an earlier invalid readback revoked acquisition permission and no subsequent successful, exact transaction restored it; remains visible while applying |
| `gige_mel.image_timing_products` | Number of per-product entries in this report: admitted count, or `0` while applying |
| `gige_mel.image_timing.<id>.frame_rate_hz` | Actual integer Hz for logical product `<id>`; present only when `current` |
| `gige_mel.image_timing.<id>.exposure_ns` | Actual integration nanoseconds; present only when `current` |
| `gige_mel.image_timing_historical.<id>.*` | Latest complete valid observation when `invalid`, possibly from a rejected recovery; diagnostic history, not authorized configuration |

At most 32 products are reported. One immutable snapshot is captured with
validity and generation, so a report never mixes snapshots. These are the
provider's last authoritative readback, not a live camera probe.

Core configuration/ownership facts and diagnostic text are captured under the
runtime state mutex. The current acquisition's failure flag is sampled atomically
through a state-mutex-protected weak acquisition link. Counters are independent
atomic samples during capture, **not an instantaneous transaction across every
counter**. No global per-frame Health lock is added. Both messages in one
publication derive from this same capture, even if provider state changes between
callbacks. A callback exception affects later snapshots, not the already-captured
Detailed report in that publication.

## Publication, threading and shutdown

A new Health attachment is disabled. Registering while disabled publishes
nothing. The first successful enable creates one publisher thread and prompts
an initial sample; repeated enable is idempotent. Successful late registration
while enabled wakes it for a prompt current sample, never synchronously on the
registration thread. Re-enable preserves registrations and starts a fresh sample.

The nominal interval is **100 milliseconds**, using interruptible waiting after
dispatch. This is best effort, not real time. There is no history queue, catch-up
burst or exactly-once transition guarantee. Slow callbacks delay later reports;
intermediate states may be coalesced. Callbacks must return in bounded time.
Normal order is MFA_Status, MFA_StatusDetailed, BIT_Status, then SubsystemStatusResp
on the same publisher thread, all from one captured core state. Each is admitted
independently; concurrent disable/detach can suppress a callback not yet
admitted, so shutdown does not guarantee complete four-message batches.
Inherited communications callbacks remain synchronous on their submitting
threads and can run concurrently with the publisher.

Disable closes periodic admission, interrupts waiting and waits for the worker's
callbacks to finish. It does not stop Image, change configuration, release
buffers, or disable common communications. Detach additionally closes all
metadata admission and drains admitted callbacks, including communications.
Control destruction uses this same internal stop path for both workers.

No operation, runtime-state or callback mutex is held while entering consumer
code. The Health worker never takes Runtime::operations and performs **no
backend/device/stream I/O**, including configuration query/apply or stream
creation/reception. Lifecycle/configuration mutations from any provider callback
are rejected; ConfigSet/CameraCommand return InvalidState without recursive C2
status or backend application. Callback-safe reads, explicit Image buffer
release, keep-alive and communications retain their existing contracts.

Each Health consumer exception is independently contained, increments
callback_failures and records history. It does not fault Image or stop the
publisher; the other report can still run if admitted. There is no recursive
publication from an exception handler.

The worker uses independent state and weak owner links. Control and channel are
strongly pinned only during preparation/dispatch and released **before waiting**.
Dropping their last external references inside a callback is safe through its
completion; self-thread teardown detaches the thread handle and independent
worker state survives until exit. Prefer explicit orderly shutdown outside
callbacks. Avoid consumer-created strong capture cycles. The DSO must remain
loaded until every provider object/shared-pointer control block and active
callback/worker has finished; this feature does not change the DSO contract.

## Public client demonstration and negative control

The shared worker also publishes current `BIT_Status` from the same captured core
state and consistently retained completion. It does not infer current faults from
that completion. See [software BIT](software-bit.md) for the exact two categories,
retirement, observation times, command semantics and callback rules, and its
[validation record](software-bit-validation.md) for the new baseline control.

It also publishes `SubsystemStatusResp` last in the same batch: one software
subsystem/CSCI, current readiness from the same captured state, a committed
BIT-state revision in `BIT_report` paired with that batch's BIT payload, and a
prepared-report `statusSeqNum`. See [subsystem status](subsystem-status.md) and
its [validation record](subsystem-status-validation.md).

The native loader and separate installed consumer use only published MEL headers
to discover/attach Health, register both callbacks, enable, wait for Standby and
schema-1 idle diagnostics, disable and detach. Existing image capture and
ConfigSet/correlated CommandStatus demonstrations remain in place. The loader's
`--subsystem-only` / `--expect-no-subsystem` modes provide the matching
Subsystem demonstration and baseline control.

The loader also accepts `--health-only` and `--expect-no-health`. The former must
fail against starting main with `missing required HealthAndStatus discovery
capability`; the latter proves baseline absence and rejects attachment using
the feature's UUID. Run the same feature-built loader against an unchanged
baseline library in a disposable worktree; do not patch baseline behavior.

## Deferred PR #3 review notes

These remain separate follow-ups, not prerequisites or incidental corrections:

- Fallback text for empty backend command-rejection diagnostics.
- Explicit leading UTF-8 BOM policy for ConfigSet.