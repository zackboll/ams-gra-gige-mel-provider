# Experimental image-stream profile, version 0.1

## Multi-image timing configuration (GIGE-MEL-MSTREAM-007)

C2 ConfigSet accepts the provider-defined `gige-mel.multi-image-timing` v1
snapshot only for devices with the timing companion, while every Image, Stack
and task acquisition is retired and native ownership is resolved. Actual
readback, configuration validity and per-product timing are reported through
Health detailed status. The next explicit enable freezes the actual timing;
FrameHeader integration time follows it. Geometry, representation, identities
and payload are unchanged; there is no live configuration. Evidence: SDK-free
recording and one controlled Aravis wire profile. See the
[configuration schema](configuration.md#multi-image-timing-schema-version-1).
After invalid readback, only successful exact ConfigSet recovery restores
admission. Valid observations from rejected recovery remain historical. The
[R1 design](tasks/GIGE-MEL-MSTREAM-007-R1-design.md) defines the native authority
and layout verification boundaries.

## Explicit whole-group retirement (GIGE-MEL-MSTREAM-006)

The same standard Image subscriptions support an explicitly declared complete
batch whose native retirement belongs to the opened device. The provider
retires the exact start token, once, after draining publication and workers.
This is SDK-free recording-fixture evidence only: pinned Aravis rejects strict
stopped-only profiles because stream finalization writes a destination port
even on Stop uncertainty. Existing Image layouts, clock and camera policies
are unchanged. See the [design](tasks/GIGE-MEL-MSTREAM-006-design.md).

## Prepared Image receiver groups (GIGE-MEL-MSTREAM-005)

An explicitly admitted batch-only backend can expose the same standard Image
channels. First enable starts all required receivers once; later enables attach
logical subscriptions only. Disabled products are validated and drained without
using MEL buffers. Last disable or Standby retires all receivers; held buffers
still require release. A dormant clock fault persists until the batch ends;
terminal transport faults fence all publication without losing native ownership.
The [design](tasks/GIGE-MEL-MSTREAM-005-design.md) and
[controlled evidence](tasks/GIGE-MEL-MSTREAM-005-validation.md) do not establish
native whole-group retirement, production time or a physical camera profile.

## Selected Aravis timing observations (GIGE-MEL-TIME-001A)

An explicitly composed internal diagnostic records one batch of Aravis GVSP
payloads and their logical component observations without copying pixels.
The report is evidence only: the SDK's actual GVSP timestamp path is unverified,
and neither payload association nor matching native IDs qualifies a clock or
integration event. Singleton reporting and MEL timestamp rejection are unchanged.
See [schema and limits](aravis-integration.md#selected-multi-stream-timing-observation-time-001a).

## Bounded auxiliary Image payloads (GIGE-MEL-PAYLOAD-001)

One fixed native transport can deliver multiple admitted scalar images. The
controlled Aravis multipart sender delivers Float32 products 100 and 200 and
Mono16 product 300 under one standard Control with two receivers. Products
100 and 300 share a transport and a native backing payload; positive MEL
delivery requires the test clock. The controlled eBUS memory path shares one
bounded host copy slot and does not enable production fixed plans. No detector
contract or new MEL interface is established. See the
[design](tasks/GIGE-MEL-PAYLOAD-001-design.md) and
[validation](tasks/GIGE-MEL-PAYLOAD-001-validation.md).

## Pleora receiver ownership (GIGE-MEL-MSTREAM-004)

The Pleora selected-acquisition coordinator consumes the same `NativeImagePlan`
as Aravis. Its controlled SDK fixture tests independent native buffers and host
leases, a camera-wide command pair, destination ownership and the existing MEL
product routes. Real eBUS multi-stream reception is not qualified, so production
fixed-plan admission remains disabled. See the [design audit](tasks/GIGE-MEL-MSTREAM-004-design.md)
and [validation record](tasks/GIGE-MEL-MSTREAM-004-validation.md).

## Native Aravis receivers under one Control (GIGE-MEL-MSTREAM-003)

The controlled two-channel model qualifies native batch start and sequential
standard MEL enables using live join. One Aravis device starts and stops once;
each receiver has independent native storage, generation and product identity.
No new factory or provider path. Both paths are fixture-only, and positive MEL
delivery still requires the test clock. Batch-only profiles refuse individual
native receiver starts; MSTREAM-005 coordinates their MEL enables in one batch.
See [design and scope](tasks/GIGE-MEL-MSTREAM-003-design.md).

## Fixed Image products under one Control (GIGE-MEL-MSTREAM-002)

Each admitted Mono8, unpacked Mono12 or Mono16 product supplies one standard Image
capability and attachment. Products on the same transport share its source
receiver and synchronous worker; other transports can dispatch concurrently.
The SDK-free synthetic and recording fixtures qualify this path, not native
multi-stream SDK operation. Fixed views reject device-wide configuration and
advertise no ambiguous Image metadata. Each fixed Image without a device-wide
navigation sink implements [attachment-local navigation receipt and response](navigation-reception.md),
including before enable. This does not provide navigation-to-frame association.
Device-local identities, time and
FOV are not evidence of synchronization or physical optics. The default
singleton, including its UUID and label, remains unchanged. See the
[design](tasks/GIGE-MEL-MSTREAM-002-design.md) and
[consumer example](consumer-integration.md#capture-multiple-image-channels-under-one-control).

[GIGE-MEL-PIXEL-001](pixel-representation.md) freezes the full descriptor per
product. Mono16 uses the standard MEL Mono format, 16 stored bits and one band.
Aravis and Pleora have native fixture coverage, not physical or production-time
qualification. Uniform multicomponent layouts can be sized but not published.

[PIXEL-002](pixel-representation.md) adds explicitly agreed binary32 Image
products, byte-exact through the same MEL buffers and callbacks. Float32 is not
self-describing in MEL and is disabled without a per-product agreement. Native
evidence is limited to Aravis simulated GVSP, Pleora controlled SDK memory, and
GenTL read-only profile admission. No production timestamps or physical detector
auxiliary format are established.

[DEPLOY-003](tasks/GIGE-MEL-DEPLOY-003-design.md) lets an ordinary MEL consumer
supply those per-product agreements through a [version 3 deployment
file](deployment-configuration.md#schema-version-3) and the standard factories.
Both the common and native factories forward the list; `Control::init`
admission is unchanged and authoritative. This changes no MEL capability,
representation, adapter behavior or timing; it adds no detector profile.

[DEPLOY-005](tasks/GIGE-MEL-DEPLOY-005-design.md) is an isolated build-tree
qualification path for real Aravis payloads with explicitly test-generated
time. It changes no production capability or timestamp policy.

## Virtual stare tasking foundation (GIGE-MEL-045)

The common provider conditionally advertises Scheduling for qualified
`ITaskExecutionSource` declarations. Only the SDK-free recording fixture supplies
owned Operate/TaskSched admission, single-active/no-queue immediate replacement,
current-task cancellation and genuine ExecuteTaskAck correlation. Default
synthetic and production adapters remain unsupported. TaskExecutingRep has no
unambiguous pinned stare enum mapping and remains unsupported; completion is
source-observed, not fabricated as MEL metadata. Image/Stack and task sessions
are exclusive. Health Operate means virtual session ownership, not physical
operation. See [exact conventions](task-scheduling-provider.md),
[design](tasks/GIGE-MEL-045-design.md) and [validation](tasks/GIGE-MEL-045-validation.md).
SURFACE-004 checks callback context, Control and attachment before capability
rejection: live track lists return Common MEL `Unsupported`, scan/track carry
IR `Return::NotSupported`, and retired commands return Common MEL `InvalidState`.
No source call or new capability follows these rejections. See the
[admission matrix](tasks/GIGE-MEL-SURFACE-004-design.md).
This is not complete TaskSched/MEL conformance.

For method-by-method obligations, implementation and evidence, start at
[Requirements Traceability](mel-traceability.md) and the
[completeness dashboard](mel-completeness.md). This profile describes
behavior and limits alongside the milestone notes below, not a conformance
determination. Use [Current Status](status.md) for the audited merged snapshot
and [Qualification Evidence](qualification-evidence.md) for executed results.

## Isolated GenTL wire qualification tooling (GIGE-MEL-GENTL-003A)

The explicitly launched, uninstalled supervisor wire mode adds a pinned Aravis
simulated camera and independent Linux packet observer inside fresh user/network/
PID namespaces. It adds no MEL/backend capability. SDK-free synthetic passes are
separate from real-producer qualification; writes, unknown/repeated commands,
post-close traffic, crashes, timeouts and incomplete evidence cannot pass.
Neither Euresys nor Balluff read-only wire behavior is qualified. Balluff's
GENTL-003 crash remains unresolved. See [design](tasks/GIGE-MEL-GENTL-003A-design.md)
and [validation](tasks/GIGE-MEL-GENTL-003A-validation.md).

## Source-backed stacked-image foundation (GIGE-MEL-044)

The common provider implements the required `StackedImageChannel` class and
conditionally advertises functional stack delivery only for complete, validated
`IStackedImageSource` declarations. The test-only recording supplies pre-formed
contiguous frame-major/row-major Mono8 test volumes; no ordinary frames are
concatenated. Default synthetic and production adapters remain unsupported and
unadvertised. Image and Stack acquisition are exclusive, Standby retires either,
and software Health reflects actual acquisition ownership. Explicit buffer release
is mandatory on all callback outcomes. See the [stack profile](stacked-image-provider.md),
[design](tasks/GIGE-MEL-044-design.md) and [validation](tasks/GIGE-MEL-044-validation.md).
This is fixture-qualified publication, not TSI/sensor/time or full MEL conformance.
[SURFACE-MISSION](tasks/GIGE-MEL-SURFACE-MISSION-design.md) retains that source
boundary and leaves Track unavailable. Stack LOS3D is unadvertised and returns
`NotSupported` on a live attachment, or `Fail` for callback reentry, unavailable
Control or a retired handle. No kinematics or pointing data is synthesized.

## GenTL producer qualification tooling (GIGE-MEL-GENTL-003)

The uninstalled offline supervisor adds no backend or MEL capability. It runs
only producer load/interface diagnostics in bounded network-isolated children.
Balluff Impact Acquire 3.7.2.4495 (GenTL 1.6) initialized/closed in three children,
then crashed in `TLUpdateInterfaceList` in the isolated no-camera environment.
Euresys Gigelink 26.10 was not obtained in GENTL-003 (authenticated download required).
No real-producer GenApi, read-only wire behavior or physical-camera operation is
qualified. Existing backend/profile qualification remains fixture-only; all
ownership, XML limits and admission policies are unchanged. See
[design](tasks/GIGE-MEL-GENTL-003-design.md) and
[validation](tasks/GIGE-MEL-GENTL-003-validation.md).

## Source-backed Image LOS foundation (GIGE-MEL-043)

The common provider conditionally implements `LineOfSightEuler` and
`LineOfSightReport` through an optional, backend-independent owned-value source.
Support is independently declared before Control discovery; attached capability
queries agree. Only the explicitly selected SDK-free recording fixture supplies
qualified values. Default synthetic and production adapters remain unsupported
and unadvertised. Quaternion and LOS3D are unchanged.

The [LOS profile](image-los-metadata.md) specifies the project-local frame and
source-relative epoch, exact double/nanosecond mapping, zero optional validity
claims, bounded latest-event policy, Image enable/disable lifecycle and callback
ownership. Unknown time/frame declarations and nonzero unnamed validity bits
fail closed. No pointing is derived from navigation, images or installation
assumptions; FrameHeader navigation/inertial state is unchanged. This is fixture
qualification of working callbacks, not physical LOS, UTC, image synchronization
or complete MEL conformance. See [design](tasks/GIGE-MEL-043-design.md) and
[validation](tasks/GIGE-MEL-043-validation.md).

## Internal GenTL backend foundation (GIGE-MEL-GENTL-002)

`GIGE_MEL_BUILD_GENTL_BACKEND` is a default-OFF option that requires the GENTL-001 header/consumer and
pinned Aravis 0.8.36. It builds an internal `gentl` `ICameraBackend`: explicit
producer path, exact composite IDs, read-only open by default, Aravis `ArvGc`
GenApi over `GCReadPort`/`GCWritePort`, and the unchanged camera profiles.

`apply()` and `create_stream()` return `unsupported`. The backend is not
installed, not in the selection catalog, not reachable from the MEL factories,
and adds no MEL capability or timestamp.

Only the controlled fixture with a **simulated** register model is qualified. No
real producer or camera has been operated through it. See the
[design](tasks/GIGE-MEL-GENTL-002-design.md) and
[validation](tasks/GIGE-MEL-GENTL-002-validation.md) records.

## Unsupported C2 command status (GIGE-MEL-042)

No capability, factory, ABI, backend or advertisement changes.

The five unsupported C2 commands keep their exact upstream signatures and still
return a ready `ErrorCode::Unsupported` future of their upstream response type:

* `CalibrationConfigurationCmd`
* `CalibrationStatusCmd`
* `CameraProtectCmd`
* `EraseCommand`
* `SystemTrackDataResponse` (its `RequestFor<CommandStatus>` future carries the
  error, not a successful status)

Once admitted, each request now also publishes one terminal `CommandStatus`
through the existing C2 callback contract. The status has the exact
`commandID`, `CommandState::Rejected`, `CannotComply::CapabilityUnavailable`,
and the future's description. Admission precedence is shared with
ConfigSet/BIT/ModeCmd: a provider callback context, a closing Control or a
detached channel gives `InvalidState` and no status. Rejection performs no
backend I/O and changes no provider state except existing callback-failure
accounting.

The registered callback is reserved while the request is still admitted under
the operation mutex and invoked after every lock is released (the GIGE-MEL-042-R1
correction). A concurrent detach therefore either precedes admission, giving
`InvalidState` and no status, or waits for that one rejection to be delivered.
The deterministic `provider_status_admission` CTest proves both orderings. It
uses an uninstalled, test-only seam build; the installed library is unchanged.

This is a **provider-defined consistency enhancement**, not newly established
MEL conformance. Calibration, camera protection, erase and system-track input
remain unimplemented and unadvertised. Their metadata registrations return
`NotSupported` on a live attachment and `Fail` for callback reentry,
unavailable Control or detach (GIGE-MEL-SURFACE-OPTIONAL; the same precedence
applies to the Image candidate-object and NUC registrations). The GIGE-MEL-041
Health classification below is unchanged.

See the [design](tasks/GIGE-MEL-042-design.md) and the
[validation record](tasks/GIGE-MEL-042-validation.md).

## GenTL consumer feasibility (GIGE-MEL-GENTL-001)

An uninstalled, default-OFF (`GIGE_MEL_BUILD_GENTL_PROBE`) GenTL consumer
foundation and diagnostic probe exist for evaluation only. They require the
externally provisioned, checksum-verified EMVA GenTL 1.6 header, are never linked
into the provider, selection or factories, and add no backend, MEL capability or
timestamp. Only fixture behavior and read-only Cognex discovery are qualified; see
the [design](tasks/GIGE-MEL-GENTL-001-design.md) and
[validation](tasks/GIGE-MEL-GENTL-001-validation.md) records.

## Required Health metadata classification (GIGE-MEL-041)

No capability, factory, ABI or Health behavior changes.

**Supported (partial):** `MFA_Status`, `MFA_StatusDetailed`, `BIT_Status` and
`SubsystemStatusResp` (software-provider profiles).

**Unresolved, required:**

* `DiscreteStatus` and `MFA_SecurityAuditRecord` stay `NotSupported` and
  unadvertised: the pinned `ChannelMetadataCapabilityType` has no enumerator to
  advertise them, and reserved values are not repurposed.
* `MFA_SecurityAuditRecord` additionally lacks any genuine provider security
  event source. Ordinary command rejections and diagnostics are not
  reclassified as security events.

**Not applicable:** `LFStatus` (no local functions) and the optional
`NUC_TempData` (no sensor source) remain `NotSupported`.

See the [design](tasks/GIGE-MEL-041-design.md) and the
[validation record](tasks/GIGE-MEL-041-validation.md). This is not Health or MEL
conformance.

## Experimental single-owner session (GIGE-MEL-039)

An uninstalled [loopback-only owner](gvcp-single-owner.md) coordinates control,
heartbeat, register/memory traffic and retirement through one 038 client. No MEL,
profile or production backend capability changes. Fixture endpoint identity is
not physical-camera identity; SDK integration and cross-session fencing remain
unqualified.

R1 ownership classification treats negative device ACKs as unresolved, not proof
of control loss. Only successful ownership readback or the defined local lease
expiry establishes loss; uncertain sessions never retry, reacquire or release.

## Independent controlled transport experiment (GIGE-MEL-038)

A separate [loopback-only controlled GVCP prototype](controlled-gvcp-transport.md)
tests one-transmission transactions, absolute deadlines, cancellation and write
uncertainty without SDKs. It is uninstalled and not connected to production
devices or navigation. Native ownership compatibility remains an integration gate;
all existing MEL, profile ABI v1 and camera behavior is unchanged.

## Internal register transport (GIGE-MEL-037)

An optional [SDK-independent register/memory transaction service](device-register-transport.md)
is available on explicitly opened Aravis/Pleora devices. No MEL or profile module
v1 capability, navigation protocol, sink or timestamp behavior changes. SDK-internal
retry and hard-deadline limitations remain explicit open qualification gates.

## Cognex profile (GIGE-MEL-036)

The optional [independent CIC-5000R module](../camera_profiles/cognex_cic_5000r/README.md)
checks exact COGNEX/CIC-5000R/V3.7-1 identity and admits only actual Mono8 and
1/2/4/5/8/10 Hz requests/acquisition. It never enables rate control or normalizes
trigger/format/automation. Native readback and partial-write recovery remain
truthful. This adds no MEL surface or physical/timestamp qualification.

## Explicit matched-C++ profile modules (GIGE-MEL-035)

INTEGRATE-001 adds the [installed profile SPI and static authoring target](installed-profile-authoring.md).
The factory, native admission and production timestamp rules are unchanged.

An opt-in Linux x86-64 loader now validates separately compiled camera-profile
shared libraries through a versioned C-linkage discovery entry point, then uses
the existing C++ profile interface under an explicitly matched compiler/stdlib/
ABI/interface contract. This is not a stable cross-toolchain C ABI or a runtime
backend plugin API. The installed common provider and exported MEL factories
remain independent and unchanged. No new MEL capability or camera/clock
qualification is claimed.

Module profiles and independently surviving states each retain a host-owned
shared RAII module pin. Plugin objects and shared_ptr deleters retire before the
last pin attempts dlclose. Existing native stream/lease contracts are unchanged;
retired native/copy frame storage remains valid without plugin code. There is no
force unload, hot replacement, implicit search/discovery or fallback. See
[profile authoring](camera-profile-authoring.md),
[runtime loading](runtime-selection.md#explicit-module-loading), and the
[pre-implementation boundary audit](tasks/GIGE-MEL-035-design.md).


GIGE-MEL-034 introduces an internal, SDK-independent source-level camera-profile
interface with owned per-device policy state and explicit injection into Aravis
and Pleora. Selection now executes independently registered implementations,
not just profile IDs. The default monochrome algorithms and historical diagnostic
ID are preserved. No MEL capability, channel, factory, buffer ownership or
production timestamp qualification changes. See [profile authoring and lifetime](camera-profile-authoring.md)
and the [pre-implementation dependency audit](tasks/GIGE-MEL-034-design.md).

This document is the contract implemented by the bootstrap. It describes a
useful development subset against the pinned IR/Common MEL 4.0 declarations.
It is **not full MEL conformance**. Required functionality outside this subset
remains explicitly unsupported; see [the operation inventory](mel-traceability.md).

GIGE-MEL-024 extracts the existing camera-profile policy into an internal,
SDK-free module. GIGE-MEL-025 adds a typed feature service and shared snapshot,
configuration-write and readback orchestration, with default recording-service
tests. These changes preserve advertised MEL capabilities, factory selection,
camera behavior and timestamp admission. See
[camera-profile portability](camera-profile-portability.md) for the implemented
boundary, implemented selection and source-level dispatch, and remaining hardware
qualification and future stable cross-toolchain binary-plugin work.

## Provider and discovery

GIGE-MEL-033 adds [internal runtime backend/profile binding](runtime-selection.md),
not a MEL factory or capability. A caller explicitly selects an available backend,
exact device ID and the default canonical `mono_free_running_v1` profile, then uses
the unchanged `make_api_manager(settings, backend)` seam. Selection performs no
camera I/O and does not alter profile diagnostics, native ownership or lifecycle.

GIGE-MEL-027 consolidates Pleora on PR #26 only, transferring native GenApi and
test-only MEL coverage without changing production timestamp admission or any
advertised capability. See [disposition and remaining gates](pleora-consolidation.md).

The optional [Pleora adapter](pleora-integration.md) reuses this project's shared
camera profile and adds internal native acquisition with bounded host-copy
leases. It is OFF by default and uninstalled.
Timestamps remain invalid and no MEL capability changes. Explicit default-off
watermarked evaluation delegates Connect permission to the SDK; real Cognex
Mono8 reception succeeds. Development entitlement and production qualification
remain unresolved; see the integration record for the scope of hardware tests.

The standard factory accepts reserved `synthetic` and exact
[named deployment instances](deployment-configuration.md); unknown names return
null. The common installed provider is SDK-free; the optional installed native
factory can bind enabled Aravis or Pleora backends and explicitly configured v2
modules. Version 3 adds exact per-product agreement admission for selected
Float32 products; this does not qualify production native delivery. See the
[deployment guide](native-deployment.md). The
Aravis [GIGE-MEL-009](aravis-integration.md)
source acquisition returns frames with an invalid `FrameTimestamp{}`, which the
provider rejects under the rules below; no Aravis MEL profile is supported.
GIGE-MEL-010 only observes raw SDK timestamps. Its positive Aravis-pixel MEL
publication uses a test-only virtual clock outside the provider and the
adapter, so this profile and the timestamp admission rules are unchanged.
GIGE-MEL-012 translates a confirmed Aravis `control-lost` signal into terminal
backend failure through the existing worker's `stream_failures`/diagnostic path;
the test-only virtual clock establishes positive MEL publication before loss.
It changes no timestamp admission rule or MEL surface and makes no physical
disconnection or full-conformance claim. See the
[control-loss contract](aravis-integration.md#confirmed-camera-control-loss-gige-mel-012).
`getAPI_Manager(instance)` creates an independent manager. `getControl` reuses
the live Control for that manager; a mismatched instance, foreign manager, or
null manager is rejected. `getBuffer` creates an uninitialized buffer associated
with the manager's identity.

`Control::init("")` and `init("mono8-bootstrap")` accept the same bootstrap
aperture, which opens the bound device (`synthetic-0` in the legacy manager). Other aperture profile
names return NotSupported. Only a fully constructed discovery snapshot is
published. If discovery construction fails, the prior snapshot is unchanged
(empty before the first success). Retrying on the same Control reuses the
already initialized device; repeated successful initialization preserves the
snapshot. Initialize on a control thread before sharing the discovery capability
reference; do not race discovery reads with initialization.

The default singleton returns three discovery entries: `IRSTImage`, `CommandAndControl`, and
`HealthAndStatus`. The partial Health surface and its state/sampling semantics
are specified in [Health status](health-status.md). Timing in flight is not
settled idle readiness. Unsupported Health registration follows lifecycle-first
rejection and never advertises a missing capability; no device health source is
inferred from provider software BIT.
Use the advertised UUID and channel type in `Config`; invented IDs are rejected.
There may be one attached channel per Image UUID and one of each other type. Image attachment
requires a non-null listener. IDs are local to the manager and are not globally
unique multi-camera identity assignments.

`Control::getCapabilities()` is an immutable initialization snapshot. After a
camera configuration change, use **`channel->getCapabilities()`** for current
width, height, row pitch, and buffer requirements. The bootstrap reports API
version 4 and library version 1 in the numeric VersionInfo fields; the detailed
description identifies project version 0.1.0 and its partial profile. This is
a local numeric convention, not a claim of a standardized version packing.
The same project version (from CMake) also appears in MFA_Status About text and
as the Health subsystem CSCI `Version(source 0, major 0, minor 1, engineering 0)`;
none of these is a pinned dependency revision.

## Image layout and synthetic camera

GIGE-MEL-022 adds the explicitly selected internal
[unpacked Mono12 profile](mono12-image-profile.md). The table below describes
the unchanged **default Mono8** profile. Mono12 uses significant bitDepth 12,
storage bitsPerPixel 16, rowPitch width×2 and image/buffer bytes width×height×2,
MEL Mono, one band, LSB-aligned little-endian words. Backend profile selection
does not extend CameraCommand or the standard factory. Aravis requires explicit
native `DeviceStreamChannelEndianness=Little`; its production timestamps are
still invalid. No physical Mono12/timestamp qualification is claimed.

| Property | Behavior |
| --- | --- |
| Initial image | 64×48 pixels, offsets (0,0) |
| Sensor bounds | 640×480 pixels; positive ROI dimensions, unit increments |
| Pixel format | Mono8, one band, one byte per pixel |
| Registered image layout | Tightly packed row-major bytes; row pitch equals width |
| Backend payload | May have row padding; provider copies each image row into the packed destination |
| Initial rate/exposure | 30 Hz and 1 ms |
| Accepted rate | Integer 1–120 Hz |
| Exposure | Positive nanoseconds, no longer than one frame period |
| Native pool | Four frame slots by default, retained until backend leases are destroyed |
| Registered MEL slots | At least one to enable; maximum 16 by default |
| Pixel pattern | `(x + y + native_frame_id) & 255`, with x/y local to the ROI |
| Native IDs | Monotonic within the synthetic device lifetime; MEL exposes low 32 bits |
| Subframe metadata | ID 0, total 1; staring snapshot, no image flip |
| Synthetic optics | Linear angular pitch of 0.001 radians/pixel on each axis; FOV equals ROI dimension times pitch |
| Navigation/calibration | Empty navigation state, no advertised calibrated LOS, NUC, distortion map, or spectral characterization |

The synthetic optics are a defined virtual model, not real sensor calibration.
An injected hardware adapter must supply an appropriate characterized profile;
it must not inherit the virtual optics as if they describe a physical camera.

### Frozen Image field of view

`IProductImageFieldOfViewSource` resolves both angles using the admitted logical
product ID and complete effective configuration. If it returns an empty
success, use width and height times the respective session angular pitches,
a configured approximation. If the product source is absent, use the legacy
`IImageFieldOfViewSource` if present, otherwise pitch. After layout and buffer
admission, Image enable resolves FOV before joining or opening a receiver.
Angles must be finite and strictly positive, including linear products. An
error, exception or invalid result fails enable without fallback or publication.
Failure leaves any healthy sibling untouched. The worker uses only the frozen
scalars for that subscription; an idempotent enable does not resolve them again,
but disable/re-enable does. StackedImage is independent.

The positive [profile example](camera-profile-examples.md#inherited-virtual-optics)
uses fictional optical models. Controlled SDK-free, Aravis and Pleora tests
exercise independent product angles even with identical layouts. Aravis and
Pleora forward only companions on the selected state; no physical optics or
production Pleora fixed-plan qualification is established. See the
[design](tasks/GIGE-MEL-FOV-002-design.md) and [validation](tasks/GIGE-MEL-FOV-002-validation.md).
Production timestamps, LOS, navigation association and calibration operations
are unchanged. No new MEL command, callback type or capability is advertised.

Frames are rejected when their layout, completion status, configuration
snapshot/generation, stream generation, or timestamp contract does not match.
An invalid first frame cannot establish the accepted stream generation. A clock
generation change or backward time within a stream stops acquisition and records
a diagnostic. Disable, resolve the mapping, and start a new stream to recover.

## Synthetic known-empty BadPixelList (GIGE-MEL-016)

The deterministic synthetic generator introduces no defective pixels. Its device
explicitly sets the SDK/MEL-independent `CameraCapabilities::known_empty_defect_map`
evidence bit; the default is false. Neither backend identity nor successful frame
receipt establishes this evidence. Aravis and physical cameras have **no qualified
defect-map source**; the independent fixture remains unsupported by default.

Only a qualified Image advertises the pinned `BadPixelList` metadata enum. C2 and
Health do not advertise it. The first valid registration synchronously publishes
exactly one upstream `BadPixelList` snapshot **before registration returns**:
`size = 0` bytes, `badPixelCount = 0`, and an empty `std::vector<BadPixel>`.
No buffers, acquisition enable, backend I/O, worker or queue are needed. ROI,
exposure and frame-rate changes preserve this source invariant and do not repeat
publication; disable/enable does not repeat it either. Reattachment starts a fresh
registration state. The message pointer is valid only during callback dispatch.

Null callbacks return BadPointer; duplicates, detached channels and provider
callback reentry return Fail. Unsupported sources return NotSupported without a
report or positive capability. Registration pins Control and channel, commits and
admits the callback under the operation lock, then dispatches outside all provider
locks using existing exception containment and detach draining. A consumer throw
does not undo successful registration or stop another worker. Detach waits for an
admitted callback, including one not yet entered, and no callback occurs after
detach completes. This is limited required Image functionality, **not** sensor
calibration, pixel correction, NUC, a defect mask or complete MEL conformance.

### Fixed-product static defect lists

An external device can opt into `IStaticDefectListSource` for fixed Image
topologies of at most 32 products with no timing-configuration companion.
Each declaration must name the expected logical product and exactly match its
admitted configuration and representation. Both offsets must be zero.
Coordinates are zero-based published raster row/column, down/right. The
source attests that the facts apply to this opened device and fixed raster;
the provider does not crop, bin, flip, or remap coordinates. Distinct products
sharing a receiver are validated and admitted independently. Unknown and
malformed lists are unadvertised, not presumed empty, and do not block Image
acquisition. Legacy devices still use only the explicit known-empty bit.

The provider captures ordered, unique entries (at most 65,536 per product)
at admission, checks coordinates and reason, and delivers one call-owned
snapshot using the same callback reservation/retirement as the legacy path.
For this native profile the size counts `sizeof(BadPixel)` per vector element;
it is not a wire size. The only supported reason is pinned `Unknown` (a known
bad pixel with no specified cause). See the
[declaration audit and local profile](tasks/GIGE-MEL-SURFACE-OPTICS-design.md).

## Time conventions

The synthetic frame timestamp is a host steady-clock value in nanoseconds,
representing virtual integration start. It has no UTC or TAI epoch and no PTP
accuracy claim. `FrameHeader::integrationTime` is the actual configuration
snapshot's exposure. Command response timestamps use the same host steady-clock
domain to describe response time, rather than echoing a caller timestamp.

The backend declares the actual domain; `ProviderSettings::timestamp_domain`
(or the native deployment setting of the same name) selects the domain the
provider requires. It does not convert the value. Only valid integration-start
timestamps in that domain are admitted. The MEL header carries no general
clock-domain/validity mask, so the consumer must agree on the clock and epoch.
Device-relative time is locally admissible with qualified event and continuity
and a consumer agreement; this does not establish UTC or cross-sensor time.
The [Cognex reference audit](tasks/GIGE-MEL-REF-TIME-design.md) found no such
qualified native source, and production Aravis still publishes no Images.

## Registered host memory and release

Create buffers through this manager's `getBuffer`, initialize them with stable
caller allocations, and register them on the disabled Image or source-admitted
StackedImage channel. The memory
belongs to the consumer throughout; a shared Buffer object does not own or pin
the allocation supplied through `init`.

C2, Health and Scheduling have no frame delivery pool. For both inherited
buffer calls, apply the first matching rule:

| Condition | Result |
| --- | --- |
| Provider callback reentry, Control unavailable, or channel detached | `Return::Fail`, even for a null argument |
| Otherwise, attached C2, Health or Scheduling, enabled or disabled | `Return::NotSupported`, without inspecting or retaining the argument |
| Otherwise, enabled Image or Stack | `Return::Fail` |
| Disabled Image or Stack | Normal Host pool admission or removal; an outstanding delivery prevents removal |

This is local provider precedence, not an upstream requirement for non-frame
channels. C2/Scheduling formerly returned `BadPointer` for unregistration
while disabled and `Fail` for both calls while enabled. A non-frame rejection
does not change another channel's registration or release a held delivery.
The consumer still owes explicit `Buffer::release()` before reuse, even after
the frame channel stops or detaches. See the
[before/after matrix](tasks/GIGE-MEL-SURFACE-002-design.md#beforeafter-matrix).

Null, zero-size, too-small, overflowing-address-range, foreign-manager, duplicate,
and overlapping registrations are rejected. Only exactly the Host flag is
supported. GPU/RDMA flags are rejected at registration. Flags default to Host;
void flag mutators only take effect while the buffer is unregistered and idle.
Initialization cannot replace the address while registered, filling, or held.

The slot lifecycle is:

```mermaid
stateDiagram-v2
    [*] --> Available: initialized and registered
    Available --> Filling: provider acquires slot
    Filling --> Delivered: copy complete and callback admitted
    Filling --> Available: publication cancelled
    Delivered --> Available: consumer calls release
```

The Image listener receives the registered buffer and a per-frame header.
Consumers may retain either object, but the header reference itself is valid
only during the callback: copy it when retaining metadata. Call `Buffer::release`
exactly once when done reading the image; after success the bytes may change
immediately. Multiple readers must coordinate that one release. An immediate
second release fails; the interface has no per-delivery release token, so a stale
handle must never release a slot that has since been delivered again.

When all MEL slots are held, the provider drops newly received frames and
increments `dropped_no_buffer`; it never grows an unbounded queue or overwrites
a held slot. Releasing a slot permits later frames to resume.

`disable()` and valid C2 commanded Standby preserve registered slots and outstanding bytes. Unregistering a
held slot fails. Re-enabling requires all registered slots to be released and
large enough for the current layout. Detach stops acquisition and unbinds slots;
held bytes remain readable and `release` remains valid after detach, provided
the consumer still owns the raw allocation and keeps provider code loaded.

This is a backend-to-MEL copy path. A downstream consumer may borrow the
registered bytes without another copy; this does not imply end-to-end zero-copy
camera acquisition.

## Camera command semantics

C2 also implements versioned `ConfigSetCommand` and terminal `CommandStatus` for
C2 ConfigSet and CameraCommand. The exact provider-defined schema, working payload,
future/reason mapping, partial-failure rules and callback scope are specified in
[configuration and status](configuration.md). Besides the BIT_Command and ModeCmd
subsets, the only other status scope is the terminal rejection of the five
unsupported C2 commands (GIGE-MEL-042). No command history, update/delete
protocol, or duplicate-ID cache is implemented.

Both C2 and Image commands enter the same serialized runtime. Every
`CameraCommand` is a **complete snapshot**, with explicit dimensions, offsets,
rate, integration time, `ImageType::Staring`, and zero TDI stages. Zero dimensions,
rate, or exposure do not mean "leave unchanged." The scanning direction field
has no effect in staring mode; scan/TDI requests are rejected. `systemTime` is
caller correlation/context only; scheduled execution is not implemented.

Image acquisition must be disabled before configuration. A command while the
Image channel is enabled, after detach, or from a provider callback returns a
ready future containing `ErrorCode::InvalidState`.

Unsatisfiable fields produce a correlated `CameraCommandResp` with
`commandSuccess=false`; valid requests with exact readback produce true. A
backend transport/state/resource failure produces an error result. After every
attempted backend apply, configuration is queried again: actual readback is
retained even after a partial failure. Failed readback prevents re-enable. The
synthetic adapter validates atomically, so rejected synthetic requests preserve
the previous configuration.

Configuration futures are ready when returned, after any inline callbacks.
Eligible callbacks are reserved during result preparation under the operation
mutex and detach drains each recipient's reservation. Registered Image
`CameraCommandResp` metadata is emitted for completed response objects submitted
through **either** C2 or Image. Error-only results do not fabricate a response.
`CameraCommandResp::size` remains zero because no portable wire encoding is
defined here; it is not set to the C++ `sizeof` of the object.

The supported reconfiguration sequence is:

1. Disable the Image channel and wait for the call to return.
2. Finish using and release outstanding image buffers.
3. Send a complete camera command and inspect the future and `commandSuccess`.
4. Query the Image channel's current capabilities.
5. If necessary, unregister old buffers, create/initialize sufficiently large
   allocations, and register their buffers.
6. Enable acquisition again.

Automatic live stop/apply/reallocate/restart, fractional rates, gain, trigger,
pixel-format selection, and camera feature trees are future work. MEL's current
CameraCommand has no fields for several of those settings; a future provider
schema extension must define their control path explicitly.

## Callbacks, threads, and shutdown

Image callbacks run synchronously on one provider receive worker per active transport.
Communications, camera-response and C2 command-status metadata callbacks run synchronously on the
submitting thread before `send` returns. They are invoked outside the runtime
operation and state locks. The same consumer may receive metadata and image
callbacks concurrently and must synchronize its own state.

The first non-empty callback registration succeeds; an empty callback returns
BadPointer and a duplicate returns Fail. Unsupported callback types return
NotSupported and are absent from metadata capabilities. There is no invented
unregister-callback overload.

Inside an Image callback or synchronous metadata callback, releasing the
delivered buffer, reading capabilities, reading project statistics, keep-alive,
and communications requests with their correlated replies remain supported.
Lifecycle and configuration mutations are rejected from **any provider callback
on the current thread**, including callbacks of another provider instance and
nested callbacks. This includes enable/disable, buffer registration and
unregistration, supported metadata callback registration, navigation submission,
camera configuration, Control initialization, channel attachment/detachment, and
Control lookup/creation.
The existing API failure forms apply: Fail, InvalidState for camera requests,
or an empty shared pointer for pointer-returning operations. Unsupported surfaces
remain unsupported.

Queue lifecycle and configuration work onto a separate control thread and return
from the callback. A callback must not synchronously wait for queued work that
could itself depend on callback completion. Callbacks must return in bounded
time; a blocking callback can delay external stop.

Normal external disable drains that Image publication and joins the worker only
if it is the last subscription. No callback for the retired generation remains
running when it returns. External detach also closes metadata admission and drains all admitted
metadata callbacks before returning, including callbacks enclosing nested calls
to other providers. Destroying the Control detaches its channels. Defensive
ownership guards handle the last external Control reference disappearing during
an Image callback without self-join or a join/operation-lock deadlock, but
applications should perform destruction outside callbacks and retain a control
handle until orderly shutdown is complete.

An Image callback exception stops the stream, records a failure, and preserves
any delivered buffer until explicit release. A metadata callback exception is
counted and contained; its ready command future remains available. Re-enabling
a faulted still-enabled stream fails; explicitly disable and resolve/release the
outstanding state first. The provider does not silently restart a failed camera.

Unexpected backend receive termination, including `ErrorCode::stopped` without
provider cancellation, records a stream fault and ends reception. Cancellation
observed when the worker handles the failed receive is the ordering point:
already-observed cancellation is normal shutdown; a fault processed first remains
a fault even if disable follows. Receive timeouts without cancellation are
transient and do not count as terminal stream failures.

A faulted acquisition retains logical ownership: repeated `enable()` fails
without creating another stream, and camera configuration remains rejected until
explicit `disable()` joins and cleans up the old stream. Delivered buffers and
their bytes remain consumer-owned through both fault and disable; every
outstanding registered buffer still requires explicit `Buffer::release()` before
re-enabling. A later enable can create a fresh acquisition only if the backend,
configuration validity, and registered buffer capacities permit it. Cleanup and
successful recovery do not reset cumulative failure counters or automatically
clear the last diagnostic.

The dynamic library must remain loaded until all provider-created objects and
their shared-pointer control blocks are destroyed. The example keeps its loader
handle alive longer than the entire provider object graph.

Avoid ownership cycles in consumer callbacks: a Control owns its attached
channels, which retain their listeners and registered callbacks. Prefer weak
captures when a callback needs a Control or Channel, or explicitly detach before
dropping the owning graph. Resetting one shared pointer cannot destroy objects
still retained by a consumer-created cycle.

## Unsupported surfaces and diagnostics

Control does not advertise or attach Instrumentation, and no channel advertises
`InstrumentationReport`. The project statistics API and Health detailed status
remain available under their own software-observation contracts. The
[Instrumentation audit](tasks/GIGE-MEL-SURFACE-INSTR-design.md) explains why
neither is a source of pinned MEL Instrumentation reports.

The [partial required navigation receipt profile](navigation-reception.md)
validates consumer-supplied Aligning/FreeInertial/GPS/Blended reports, retains
one latest accepted report per Image attachment and requires strictly increasing
positive nanosecond systemTime. Disable/enable does not reset the session.
Ready NavigationReportResp futures and Image-only callbacks echo that exact time
with commandID/reqId zero (unassigned). Rejections do not change stored state or
emit callbacks. This is structural validation, not navigation quality or image
association: FrameHeader sensorNavState/sensorInertialState remain empty, with
no time conversion or LOS transformation. Optional
[backend-independent forwarding](navigation-backend-forwarding.md) submits all
fields to an implemented backend navigation sink before committing acceptance.
Absent sinks preserve receipt-only behavior; sink errors, including unsupported,
return typed failures without callback or retained-report update. No production
navigation transport is implemented. It is **PARTIAL required
navigation support**, not full navigation integration or MEL conformance.
An internal [optional profile navigation handler](navigation-backend-forwarding.md#optional-camera-profile-navigation-handler-gige-mel-047)
(GIGE-MEL-047) lets a selected camera profile prepare an owned operation behind
such a sink. It is exercised only with an SDK-free recording backend; no
production adapter exposes it, and MEL behavior and advertisement are unchanged.

[ModeCmd's bounded standby subset](mode-command.md) synchronously accepts
`Standby/Unused/default-ScanParam` with initialized Control and known-valid actual
configuration. Idle requests retain the idempotent no-I/O/no-Health-or-BIT-change
acknowledgement. Active requests reuse Image disable's cancellation, worker join,
stream stop and ownership unpublication before ready Unused/Accepted. Faulted
but still-owned acquisition receives the same explicit cleanup; cumulative
diagnostics/history and existing BIT retirement policy survive. Image stays
disabled and attached, preserving registrations and outstanding consumer-held
bytes until explicit Buffer release; it can then be re-enabled. Operations
serialize with lifecycle/configuration; no state/callback mutex spans a join or
backend stop. Configuration/generation, navigation receipt and BadPixelList
registration are unchanged. No commanded state variable, worker, queue, timer,
calibration or NUC state is added by ModeCmd. Standby also retires an enabled
qualified LOS subscription through Image's auxiliary shutdown. Health retains its observed-state model.
Except for the opt-in virtual `Operate/TaskSched` path described
above, other requests are rejected without stopping acquisition. This is logical
provider state, not physical camera standby/power/health or full ModeCmd/task
scheduling. The pinned metadata enum separately lacks DiscreteStatus and
MFA_SecurityAuditRecord entries; these remain unimplemented and unadvertised
(classified as blocked by GIGE-MEL-041).

The [bounded provider-software BIT profile](software-bit.md) supports one
synchronous C2 observed-state test (numeric ID 1), C2 catalogue/status registration,
correlated CommandStatus and Health BIT_Status. Latest completion and two current
software fault categories are manager-local, not hardware diagnosis. Host UTC
wall-clock epoch nanoseconds for these reports do not change image timestamps.

The [bounded provider software subsystem profile](subsystem-status.md) adds
Health `SubsystemStatusResp`: one software subsystem (ID 1, unassigned
criticality 0) with one CSCI `ams-gra-gige-mel-provider` at
`Version(0, 0, 1, 0)`, current readiness from the Health capture, a committed
BIT-state revision (`BIT_report`) and a prepared-report sequence
(`statusSeqNum`). `connectionEstablished` reports the in-process software
association, not camera reachability.

Image, C2, partial Health, source-qualified StackedImage and fixture-qualified
Scheduling are attachable. Track, Instrumentation and the alternate
direct-channel factory/registry path remain
unimplemented. C2 commands other than CameraCommand, ConfigSetCommand and the
documented BIT_Command and ModeCmd subsets, and metadata other than communications,
Image camera/navigation receipt responses, qualified source-backed LOS Euler/Report
and qualified known-empty BadPixelList
and C2 configuration/BIT/ModeCmd CommandStatus, C2 BIT_Configuration/BIT_Status or Health
MFA_Status/MFA_StatusDetailed/BIT_Status/SubsystemStatusResp
return unsupported. The five unsupported C2 commands additionally publish a
correlated Rejected/CapabilityUnavailable CommandStatus; that does not make
them supported or advertised.
Some of these are upstream **required** methods, not optional capabilities; this
is why the implementation is called a bootstrap rather than conformant MEL.

`gige_mel::provider_statistics(manager)` exposes delivered frames, no-buffer
drops, rejected frames, callback failures, stream failures, and the latest
diagnostic. These cumulative session counters do not add fields to the MEL
instrumentation report. A detailed last error may remain after a later success;
it is diagnostic history, not a current health-state declaration.

The backend contract has timeout and disconnected categories. MEL's pinned
ErrorCode enum has no Timeout: synchronous backend timeout/state failures map to
InvalidState, resource exhaustion to InsufficientLocalResources, and I/O or
disconnect failures to InsufficientRemoteResources. Unsupported maps to
Unsupported. Worker receive timeouts are ordinary polling, not MEL failures.

## Evidence tooling (GIGE-MEL-013)

The uninstalled collector/offline verifier adds no MEL capability or timestamp
admission. It wraps existing inspect/capture/time-probe diagnostics and records
unqualified observations, not camera qualification. All selected-physical-camera
timing gates remain open. The diagnostic's explicit, default-off discovery-NIC
option changes only that diagnostic process, not the production backend policy.

## First physical camera (GIGE-MEL-018)

Tested combination: Aravis 0.8.36 with a Cognex CIC-5000R (firmware
`106349-08;U;CIC-5000R;V3.7-1;0`, serial 21874533), full-frame 2592×1944 Mono8,
2 Hz, 35 ms, over the host's existing wired NIC. The adapter accepts the legacy
`AcquisitionFrameRateAbs` name when `AcquisitionFrameRate` is not implemented,
and reports Integer-typed identity nodes. The camera's power-on state
(`AcquisitionFrameRateEnable` false) remains **unsupported**. Tests used a
documented, volatile, owner-approved arrangement that was restored afterwards.
This profile is unchanged: Aravis frames still carry `FrameTimestamp{}` and are
rejected. Positive MEL delivery of the camera's pixels used only the test-only
virtual clock in an opt-in hardware test. No timing item, optics calibration or
BadPixelList source is qualified. See the [camera record](cognex-cic-5000r.md).
GIGE-MEL-018R2 requalified the camera on a 1 Gb/s link. With the production
adapter, 2, 5 and 10 Hz were sustained with every frame complete. The camera
cannot represent 14 Hz exactly (it reads back 14.000112 Hz), so 14 Hz is
unsupported under the unchanged integer-Hz contract.

GIGE-MEL-019 adds an internal adapter behaviour, not a MEL capability. GigE
Vision streams request a 4 MiB socket receive buffer. The adapter measures the
kernel's actual grant once per stream and warns once if the grant is short or
cannot be observed. The MEL surface, the profile and the timestamp rules are
unchanged. Tested combination: the same camera at 10 Hz (production) and 14 Hz
(raw SDK only), 1 Gb/s, 1500-byte packets, with `net.core.rmem_max` at both
212992 and a temporary 33554432 ([GVSP receive buffer](gvsp-receive-buffer.md)).

GIGE-MEL-020 changes no capability. A temporary camera inter-packet delay
(`GevSCPD` 250/500/750 ticks = 2/4/6 µs) was measured on the same camera
under heavy load, with the result INCONCLUSIVE. The adapter neither reads nor
writes `GevSCPD`, and nothing advertises it
([GVSP packet spacing](gvsp-packet-spacing.md)).
