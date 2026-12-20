# Adding a camera backend

See also: <!-- subpage --> [Backend portability qualification](backend-portability.md).

## Starting point

Use this guide when adding a **new SDK/transport adapter** to the existing
optional Aravis and Pleora paths. See [Aravis experiments](qualification-evidence.md#aravis-fake-and-simulated-gige),
[Pleora experiments](qualification-evidence.md#pleora-ebus), and the separate
[read-only GenTL foundation](qualification-evidence.md#gentl-producers-and-consumer).
For a new camera
model on Aravis or Pleora, start instead with
[camera-profile authoring](camera-profile-authoring.md), implement
[`ICameraProfile` and its owned state](../include/gige_mel/profile/camera_profile.hpp), and
use the [standalone installed-profile example](../examples/installed_camera_profile/README.md).
The [documentation index](index.md) and [current status](status.md) separate
implementation from fixture and physical evidence. Complete MEL requirements
are in the [requirements traceability](mel-traceability.md) and pinned upstream
declarations, not just the backend contract.

GIGE-MEL-023 adds an optional `INavigationSink` interface alongside
`ICameraDevice`, using project-owned navigation values. No sink means unchanged
receipt-only behavior; an implemented sink must explicitly accept submission or
return a failure. Calls are synchronous, bounded and serialized with device
operations; do not call provider or consumer code from a sink. See
[navigation backend forwarding](navigation-backend-forwarding.md) for data,
failure, lifetime and test contracts. No production navigation transport exists.

The [pixel representation contract](pixel-representation.md) separates
per-product descriptors from native identities and checked source/destination
layout. Selecting an image format is not a CameraConfiguration operation.

The project-owned source contract is [`include/gige_mel/backend.hpp`](../include/gige_mel/backend.hpp), in namespace `gige_mel::backend`. The SDK-free implementation is [`synthetic/synthetic_backend.cpp`](../src/backends/synthetic/synthetic_backend.cpp).

## Source layout

Give each backend a directory under `src/backends/`. Keep discovery, exact
selection, and open-device composition in `*_backend.cpp`, typed native feature
access in `*_features.cpp`, and stream execution, frame admission dispatch and
lease mechanics in `*_stream.cpp` when those roles warrant separate files.
Use private headers for the minimum state and operations shared across units.
For example, Aravis shares device/stream lifecycle state but does not expose its
concrete stream, native run or lease types. Pleora's `pleora_device.cpp` owns the
shared command and receiver transaction; `pleora_backend.cpp` translates native
operations and `pleora_stream.cpp` owns validation and host-copy delivery. Synthetic needs no
private feature service or factory header. See the [responsibility matrix](tasks/GIGE-MEL-048-design.md#baseline-review).

Return project-owned `Error` values from native failures without erasing the
SDK-specific diagnosis. The device must retain the selected profile and its
admitted state for all operations that need them. A source lease owns what is
needed to preserve its bytes, which is not necessarily the stream or profile.
Keep fixture setup under `tests/support/` and vendor dependencies confined to
optional internal targets. Shared source organization does not imply identical
device IDs, transport behavior, or hardware qualification.

The [Pleora fixed-plan audit](tasks/GIGE-MEL-MSTREAM-004-design.md) shows why
channel-indexed destination APIs do not imply channel-indexed parameter locks.
Keep device commands, selector operations and membership serialized, but pin
borrowed native buffers only under receiver-local synchronization. Do not expose
native fixed-plan admission until independent retirement is qualified, and never
use a staged or retained host pool as a reason to stop a healthy peer.

Keep these evidence categories distinct:

| Level | Where | What it establishes |
| --- | --- | --- |
| Synthetic-specific backend tests | [`tests/backend_tests.cpp`](../tests/backend_tests.cpp) (`backend_contract`) | The synthetic backend's own discovery, validation, pool, cancellation and lease behavior. Its numbers (pool of four, IDs from 1, 640 × 480) are not adapter requirements |
| Shared MEL-provider portability scenarios | [`tests/provider_backend_contract_tests.cpp`](../tests/provider_backend_contract_tests.cpp) (`provider_backend_portability`) | The same MEL-facing scenarios pass against the synthetic backend **and** an independent test-only fixture backend with different identities, limits, padded rows, frame IDs, clock and apply semantics. See [backend portability](backend-portability.md) |
| Optional SDK/native fixtures | [Aravis integration](aravis-integration.md), [Pleora integration](pleora-integration.md), [GenTL fixture record](tasks/GIGE-MEL-GENTL-002-validation.md) | Real SDK code with Fake/simulated devices or controlled native GenApi/buffers. Positive SDK-pixel MEL tests use virtual time, not a qualified hardware clock |
| Limited physical observations | [Cognex record](cognex-cic-5000r.md), [Pleora watermarked evaluation](pleora-integration.md#r1-watermarked-hardware-qualification-2026-11-12) | Results for the recorded camera/firmware/setup only; not production MEL, integration-start time, UTC/PTP or general reliability qualification |

A new adapter adds a `BackendCase` to the portability suite and writes its own
direct contract checks. It does not edit the shared scenarios to accommodate
itself.

The backend interface contains project-owned C++ values. It must not contain MEL classes, Aravis buffers, pylon grab results, eBUS handles, `GenApi::INodeMap`, vendor exception classes, or platform-specific SDK structures. Keep those inside the adapter implementation. Build the adapter with the provider; this interface is not a stable binary plugin ABI.

Aravis 0.8.36 and Pleora eBUS adapters are implemented, optional and uninstalled.
Both can be explicitly composed through the internal catalog when built; neither
is selected by the exported `getAPI_Manager` path, which remains synthetic-only.
The default-OFF GenTL backend is read-only, fixture-qualified and absent from
the catalog. See [current backend status](status.md#backend-and-camera-profile-matrix).
Other SDK names in examples or design records are not claims of implemented
adapters or supported CMake options.

## The three interfaces

| Interface | Current methods | Responsibility |
| --- | --- | --- |
| `ICameraBackend` | `id`, `enumerate`, `open` | Library/backend identity, discovery, stable device selection, SDK-global resource ownership |
| `ICameraDevice` | `capabilities`, `configuration`, `apply`, `create_stream`, `close` | One selected device, actual configuration, feature application/readback, and logical close |
| `IFrameStream` | `start`, `receive`, `request_stop`, `stop`, `statistics` | One acquisition stream, bounded image delivery, wakeable stop, and source statistics |

Use `Result<T>` for values or project-owned `Error`; use `Status` for operations without a value. The current `ErrorCode` values are `invalid_argument`, `invalid_state`, `not_found`, `busy`, `unsupported`, `resource_exhausted`, `timeout`, `stopped`, `disconnected`, and `io_error`.

Ordinary SDK failures must be translated into those values with useful diagnostic text. Do not leak a vendor exception across the interface. The bootstrap does not promise allocation-free error reporting: allocation while constructing a result, string, backend, or shared owner may still throw. Catch/translate exceptions at the owning provider boundary as appropriate. Nonthrowing stop/destructor/release paths must actually remain nonthrowing.

### Optional Image field of view

A device can additionally implement
[`IProductImageFieldOfViewSource`](../include/gige_mel/image_field_of_view.hpp)
or the legacy `IImageFieldOfViewSource`. The
installed header is SDK- and MEL-independent: this is a project-owned **C++
source compatibility boundary**, not a stable binary plugin ABI. It does not
change `ICameraDevice` or create a dependency on the profile loader. With a
profile, expose each interface only when the actual selected state has its
companion. Aravis and Pleora compose optional forwarding bases on the native
device itself, retaining owning aliases to the state and its module. Register
and diagnostic casts still reach the concrete native device. Do not retain
the borrowed configuration or services.

The provider calls the source synchronously during serialized Image enable,
after layout and buffer admission and before receiver join or creation. Use the
admitted logical product ID and complete effective configuration. Use only immutable model
data, without feature access, transport, waits, acquisition, provider reentry
or callbacks. The provider validates finite positive radians (no generic upper
angle limit), then freezes and publishes them for that subscription. If the
product source exists, its result takes precedence; only an empty success permits
configured session-pitch fallback without calling the legacy source. If it is
absent, use the legacy source if present, otherwise pitch. An error, exception
or invalid value fails enable without affecting a healthy sibling. Pitch is an
approximation, not qualified physical optics. StackedImage is independent; the
default synthetic backend has neither optional source. Native forwarding does
not change production timing or enable fixed-plan Pleora.

### Backend identity and selection

`DeviceInfo` has `backend_id`, `device_id`, and `display_name`. A device ID must remain stable under enumeration reorder. Do not use “camera index zero” as a persistent identity. Record enough additional deployment information outside this small initial structure to diagnose camera serial/model/firmware, interface, SDK version, and transport selection.

Opening an unknown device should return `not_found`; a device already exclusively owned should have a defined `busy` behavior. Decide whether one SDK-global context can support more than one device and keep that ownership in the adapter, rather than using uncoordinated global initialization/shutdown calls.

The synthetic factory is `make_synthetic_backend(SyntheticOptions)`. Its backend/device identifiers are `synthetic` and `synthetic-0`. Invalid options are reported by `open`; constructing the factory does not perform camera I/O.

### Selected acquisition

`stream_topology()` describes the selectable transports and their logical image
products without preparing receivers. Validate it before publication with
`validate_stream_topology()`. Each frame identifies both its source transport and
its product. A transport can carry several products; do not use a format, MEL
UUID, or discovery-vector index as its identity.

`start_acquisition()` prepares and commits a nonempty set of selected receivers
as one device operation. The backend retains camera-wide ownership; individual
stop never terminates another receiver. On partial startup failure retire staged
resources; if a native command's outcome is uncertain, fail closed. The default
adapter exposes the legacy view with the zero stream and product IDs and invokes
`create_stream()` and `IFrameStream::start()` for a singleton selection. Read-only
devices with no acquisition should declare an empty topology instead. The
explicit SDK-free `make_synthetic_multi_stream_backend()` and Aravis with an
opt-in native transport plan implement multiple receivers. See the
[design and sequencing audit](tasks/GIGE-MEL-MSTREAM-001-design.md).

The default provider requests one transport at a time and does not call start
again when another product on that transport subscribes. Refuse an unsupported
join without disturbing established receivers. An explicitly admitted device
may instead implement `IImageReceiverCoordination` and return
`PreparedAllReceivers` before discovery. The topology must contain 2–8 fixed
receivers, each with 1–4 products. The first logical enable passes the entire
topology in its declared order; subsequent enables and nonfinal disables make
no native membership changes. All receivers must drain while logically dormant
and support individual cancellation and retirement. Keep native pool limits in
the adapter. The companion also reports latched retirement/cleanup outcomes
without new native I/O; local stop is not proof of hardware stop. See the
[prepared ownership contract](tasks/GIGE-MEL-MSTREAM-005-design.md).

For stopped-only retirement, explicitly return `PreparedWholeGroup` and also
implement `IPreparedAcquisitionRetirement`. Use the same complete-batch start
and cancel semantics, but have individual stop/destruction only cancel that
wrapper. The device retains native ownership even with no wrappers left. Direct
callers join their receive threads and retire the exact successful start token
through the companion, or close the device. The companion confirms its own
native command outcome, not physical state inferred from local teardown. It
rejects stale tokens, does not replay cleanup, and returns typed unresolved
acquisition, cleanup or control-loss outcomes. Do not admit a stopped-only
profile unless uncertainty and close can avoid prohibited control effects.
See the [whole-group design](tasks/GIGE-MEL-MSTREAM-006-design.md).

Echo the supplied token (fresh per nonlegacy attempted start) and one
stable stream generation across all products of that transport run. Provenance,
clock history and representation can differ between products. Fixed source
stride, if declared, must match each lease; an optional readable span must be
covered. The destination pitch is packed, not native. Alternate leases for
products sharing a transport; the worker can drop any unsubscribed product.
See the [MEL admission and ownership design](tasks/GIGE-MEL-MSTREAM-002-design.md).

In Aravis's fixed native path, serialize selector changes, setup and retirement
with all other device operations. Discovery opens no receive destination. Batch
startup checks all plans and aggregate memory before committing one Start; it
can never return a partial set. Receiver-local retirement cancels and drains
only that receiver and its native endpoint. Its retained leases do not own the
camera or identity reservation. Final retirement issues Stop if authorized.
Treat selector/destination cleanup uncertainty separately from command outcome
and loss of control. See the [native lifecycle audit](tasks/GIGE-MEL-MSTREAM-003-design.md).

## Configuration contract

### Multi-image timing companion (GIGE-MEL-MSTREAM-007)

A fixed multi-transport device may implement the optional
`IMultiImageTimingConfiguration` alongside `ICameraDevice`. Declare immutable,
I/O-free per-product scopes (`fixed`, `device`, `transport`, `product`) for
rate and exposure separately, return a complete validated product-keyed
readback, and apply a complete snapshot only when stopped. Enforce your own
ownership, connection, access and ordering; refuse while any receiver or
unresolved command exists. Validate fully before the first write, recheck fresh
bounds before each setter, never roll back, and never report the request as
readback. The provider reads back after any apply, including an exception.
Freeze the last readback into later runs and refuse start on native drift.
Timing readback validates actual timing, not immutable layout. Verify layout
at admission and before receiver setup, and validate every frame against its
frozen layout. A repair may proceed with invalid writable observations if the
backend can establish safe sequencing, but fixed fields need a reliable actual
baseline. Return unresolved retirement status without I/O; the provider checks
it before accessing any pre-write timing baseline. An invalid readback removes
provider acquisition permission until a successful exact transaction; a valid
observation after a rejected recovery is retained only as history.
Absence of the companion preserves all existing rejection behavior. See the
[design](tasks/GIGE-MEL-MSTREAM-007-design.md).

The common provider uses the same transaction for typed CameraCommand and C2
ConfigSet schema v1. The [configuration profile](configuration.md) separates JSON
representation validation from backend-specific limits and documents readback,
partial application, error/status mapping and disabled-acquisition requirements.
Adapters need no JSON dependency and must not impose synthetic-only limits in
the common parser or facade.

The current `CameraConfiguration` is a complete typed snapshot:

| Field | Meaning in the initial profile |
| --- | --- |
| `width`, `height` | Image ROI dimensions in pixels |
| `offset_x`, `offset_y` | ROI origin within the sensor |
| `frame_rate_hz` | Integer acquisition rate in hertz |
| `exposure` | Integration duration as `std::chrono::nanoseconds` |

The current monochrome profile is staring, one band, free-running, with Mono8
or explicitly admitted unpacked little-endian Mono12, Mono16, or Float32. Float32
requires exact little-endian binary32 facts plus a separate MEL publication
agreement for the logical product. Do not infer Float32 from four bytes per
sample or inspect samples for numerical validity in the common path. Do not silently add Bayer
conversion, free-running/trigger switching, fractional-rate rounding,
auto-exposure, or arbitrary gain controls under the same semantics.

`CameraCapabilities` exposes sensor bounds, ROI increments, rate limits, minimum
exposure, a singleton `representation`, and evidence/support flags including
`external_trigger`, `external_buffer_acquisition` and `known_empty_defect_map`.
Do not interpret scalar envelopes as every admissible combination: profiles
enforce fresh coupled bounds and discrete-rate policy. Fractional configuration
rates and runtime format switching are not represented. Extend the model only
with a concrete reviewed use case and tests; do not invent uniform limits.

`apply` requires a stopped device/stream and returns the actual readback. Perform all possible validation before writes. For real hardware, writes to several features are not automatically atomic. If a later write fails, report the failure and preserve access to the real resulting configuration. The provider must decide whether to restore the previous settings or leave the device disabled; never return the requested snapshot as if it were verified readback.

The synthetic implementation validates the whole request before changing state. Its initial image is 64 × 48 within a 640 × 480 synthetic sensor, with 1 ms exposure at 30 Hz. Its supported integer rate range is 1–120 Hz, and exposure must fit the frame period. These synthetic limits are test fixtures, not limits promised for a real camera.

### Keep camera profiles separate from SDK mechanics

The real adapters now dispatch feature translation through an owned
`ICameraProfileState` under `ICameraDevice::apply`; see the required methods,
registration and lifetime contract in [camera-profile authoring](camera-profile-authoring.md):

| Shared intent | Typical profile decision | SDK adapter's job |
| --- | --- | --- |
| Width/height/offset | Feature names, limits/increments, order of updates, acquisition-stop requirement | Read/write typed native features and report actual values |
| Integration time | Which exposure feature exists; nanoseconds versus its native unit; allowed rounding | Convert with overflow checks, set, read back, and report the actual duration |
| Frame rate | Whether rate control is enabled; allowable rate; coupling to exposure and trigger mode | Perform native operations without hidden unrelated changes |
| Monochrome payload | Admit the observed Mono8, Mono12, Mono16 or qualified Mono32f representation, geometry and spans | Decode native facts and describe actual returned bytes; do not silently change pixel format |
| Camera status | Which events or polling values describe connection/acquisition faults | Translate vendor events into project errors/state |

SFNC is useful naming guidance, but SDK convenience methods can have broader effects than a single feature write. For example, Aravis documents its exposure API in microseconds and states that its frame-rate setter disables triggers. The adapter/profile must account for those behaviors; it cannot assume an exposure number is already nanoseconds or that a frame-rate update preserves trigger configuration. See the official [Aravis camera API][aravis-camera].

The internal `IDeviceFeatures` service and explicitly owned profile registry are
implemented; there is still no generic native feature-tree API or stable
cross-toolchain plugin ABI. Explicit matched-C++ profile modules are internal
and require matched build settings. Preserve typed values, availability/access, units, bounds/increments and
error provenance. Avoid a bare string-to-string control map.

## Frame lease contract

`FrameLease` is move-only. It contains a descriptor, a read-only host byte span, and an opaque shared owner. The span remains valid and unchanged until the lease is destroyed or moved from, including after stream stop or logical device close.

The owner must retain **everything needed to release the image safely**. Depending on the SDK, that may include a grab result, stream, camera session, callback state, or global SDK context. A shared owner of the bytes alone is insufficient if final release calls into an already-destroyed stream. Release/requeue must be nonthrowing. Avoid custom deleters that capture a raw pointer to an object with shorter lifetime.

The initial contract represents host-readable bytes. GPU pointers and RDMA registrations require an explicit extension with matching ownership and synchronization semantics; do not cast them to a host span.

### Required descriptor meaning

| Descriptor field | Adapter obligation |
| --- | --- |
| `width`, `height`, `row_stride_bytes` | Actual image layout, with padding represented in stride |
| `representation` | Actual encoding, storage/significant bits, alignment, byte order and component organization; must match the admitted product. See the [image format contract](pixel-representation.md). |
| `status` | Mark incomplete images truthfully; a received buffer is not necessarily a complete image |
| `native_frame_id` | Preserve the native ID in its available width; MEL conversion/wrap policy belongs in the shared runtime |
| `stream_generation` | Distinguish stream restarts and stale deliveries |
| `configuration_generation` | Identify the configuration under which pixels were acquired |
| `configuration` | Immutable effective camera snapshot for this frame |
| `timestamp` | Value plus clock domain, event, validity, and clock-generation context |

The byte span must cover the valid image layout. Do not claim chunk trailers, compressed payload data, transport headers, or unfilled allocation capacity are image pixels. The shared runtime validates the layout before copying; the adapter must still report it correctly.

For a [qualified multipart payload](tasks/GIGE-MEL-PAYLOAD-001-design.md),
check actual received length against allocated capacity, then check each
component's offset and length by subtraction. Check exact identity and
representation, ROI, stride, final-row extent, reserved regions, and full-range
disjointness before constructing any view. Return one view per `receive()` and
drain at most one payload's undispatched siblings before another native read.
Cancel and discard pending views during retirement; allow only an already
committed receive to finish. Charge capacity once for shared backing, not once
per lease. Never hold a device connection just to preserve delivered bytes.

`FrameTimestamp::value` uses nanoseconds. Convert device ticks using a documented frequency and checked arithmetic. `ClockDomain` distinguishes unspecified, host monotonic, device, and UTC; `TimestampEvent` distinguishes unspecified, integration start, and reception. These enums express known facts, not wishes. A synchronized camera must still have its epoch and event meaning established. Increment/track `clock_generation` when continuity is broken by reset or a comparable discontinuity.

The synthetic frame timestamp is valid host-monotonic integration-start time within the synthetic model. That is useful for deterministic interface/lifecycle testing but establishes neither UTC nor physical exposure timing.

## Acquisition and stop

The current stream contract permits **one receiving thread per stream**. `request_stop`, `stop`, and `statistics` may run concurrently with receive. The caller joins its receiving thread before destroying the stream object.

`receive(timeout)` must return within its bound subject to normal scheduler execution, or be interrupted promptly by stop/close. Do not hide an infinite native wait behind this method. Prefer native cancellation or finite wait slices, and test the actual SDK behavior. `request_stop()` is nonthrowing and wakes receive. `stop()` is nonthrowing and is safe for lifecycle cleanup.

Return `timeout` for a transient wait expiration; the provider continues receiving
without recording a terminal failure. Return `stopped` for terminal acquisition
termination, with a useful diagnostic. A backend `stopped` result alone does not
prove that the MEL consumer requested shutdown. The provider classifies the
failed receive using its cancellation flag at handling time: cancellation already
observed means normal shutdown; otherwise `stopped` is an acquisition fault, like
other terminal receive errors. Explicit disable and cleanup are required before
a fresh acquisition; there is no automatic reconnect or restart. Outstanding
MEL buffers still require consumer release, and recovery retains diagnostic
history. Test both orderings deterministically rather than assigning a fixed
outcome to an unordered simultaneous stop and fault.

A receive committed before a stop request can still return a lease. The provider gates publication using its own state and generation. Adapters must not rely on “we requested stop” to imply no late native callback or result can exist.

`ICameraDevice::close` is logical close: stop new I/O, wake receive, and preserve outstanding frame leases. Physical native resource destruction may have to wait for those leases. The adapter must document and test the last-lease path, including which thread can execute it.

For SDKs that deliver frames on an SDK-owned callback thread, keep the callback short. Retain/transfer ownership into a bounded internal queue and return. Do not invoke arbitrary MEL consumer code from the SDK's callback while its native locks are held. Aravis explicitly documents callback/thread-safety restrictions in its [thread-safety notes][aravis-thread].

## Bounded resources and statistics

The synthetic source pool defaults to four frames. Holding all four leases causes pool pressure; it does not cause unbounded image allocation. The MEL destination pool is a separate resource limit.

The initial `StreamStatistics` reports delivered frames, incomplete frames, timeout count, and pool-starvation events. Define the exact counting event for a new adapter. A timeout waiting for a trigger, an incomplete transport image, and a dropped complete image are different events. Add counters if the distinction matters rather than reporting one ambiguous “dropped” total.

A future adapter should expose enough diagnostics to identify source pool pressure, destination pool pressure, camera disconnection, and packet/payload failure separately. The upstream MEL `InstrumentationReport` is not a generic metrics map; diagnostics need an intentional mapping.

## Two memory paths

### Portable path: native source → registered MEL host destination

1. Acquire an SDK-owned or SDK-managed source buffer normally.
2. Return it as a backend lease with accurate metadata.
3. The provider copies/repackages only validated rows of the admitted representation into a free registered MEL buffer.
4. Release the source lease independently of the consumer's destination lease.

This is the required first implementation path. It avoids assuming every SDK accepts an arbitrary consumer allocation and lets source layouts differ from the published tight layout.

### Optional path: acquire directly into registered MEL storage

The current interface has no direct-buffer registration methods. The `external_buffer_acquisition` capability alone is not an implementation. Add an explicit negotiated contract when a qualified SDK/camera requires it.

Before enabling it, establish memory alignment, payload capacity, minimum announced buffers, image offset, stride, chunk policy, mutability/registration interval, cancellation, revoke ordering, and lifetime after stop/disconnect. Verify whether the SDK can reuse or revoke a buffer while a Skill holds it. If not, keep the necessary native resources alive until release. See [ADR 0002](adr/0002-copy-first-memory.md).

Retaining an SDK-native result can be zero-copy inside the adapter and still fail the MEL requirement that the image live in a registered consumer allocation. Keep that distinction explicit in performance claims.

## If the backend uses GenTL

A GenTL-based adapter would be a **GenTL consumer**, loading one or more vendor **GenTL producers** (`.cti` libraries). The project would still be a **MEL provider** toward the Skill. These are different roles on opposite sides of the adapter.

GenTL standardizes the transport-layer producer boundary; it does not remove camera feature/profile work, provide every SDK as a CTI, or make buffer lifetimes trivial. Announce/queue/revoke, event cancellation, device/module ownership, and producer unloading still require qualification. Feature interpretation typically involves GenApi and the camera's feature descriptions. Use the official [EMVA GenICam material][genicam] and [GenTL specification][gentl] for the pinned implementation version.

Do not force every backend through GenTL. An SDK with a well-supported native API can implement `ICameraBackend` directly. GenTL is one useful adapter implementation, not the provider's universal internal ABI.

## Existing adapters and shared profile policy

Aravis and Pleora dispatch through the owned camera-profile interface; the
default profile wraps the shared monochrome algorithms described below.
[Pleora integration](pleora-integration.md) documents its native feature service,
copy stream, licensing and hardware-evaluation limits. The internal
[GenTL foundation](tasks/GIGE-MEL-GENTL-002-design.md) reuses profile admission
and readback without configuration writes or acquisition.

The optional `src/backends/aravis/` adapter (GIGE-MEL-008, Aravis 0.8.36) is the
first code that follows this guide against a real SDK. It writes GenICam nodes
directly instead of using the `ArvCamera` convenience setters described above.
It consumes the SDK-free `gige_mel_camera_profiles` target from
`include/gige_mel/profile/mono_free_running.hpp/.cpp` (GIGE-MEL-024). Profile conversion,
constraints, ordering and frame-validation tests run in the default
`camera_profile_contract` suite. GIGE-MEL-025 adds `IDeviceFeatures` in
`include/gige_mel/profile/device_features.hpp` and shared snapshot/configuration orchestration in
`include/gige_mel/profile/mono_free_running_device.hpp/.cpp`. The default
`device_feature_contract` uses a recording service to verify aliases, optional
query errors, ordering, fresh constraints and truthful readback.

The Aravis implementation retains actual node access, native type/range checks,
error translation and SDK-specific sentinel handling. A backend implementing
the feature service must keep its operation lock and native device alive for
the complete shared call, validate current access and bounds at each setter, and
provide the explicit synchronous connection and before-write guards. Returned
values own their data; failed queries never become optional absence. A failed
setter may have affected the device, so shared orchestration preserves its
error and reads actual state without automatic rollback or retry. Native
acquisition-command attempt/uncertainty tracking remains in the adapter.

Its unchanged host pool defaults are in `acquisition_policy.hpp`, passed
explicitly to the shared pool planner. See
[the feature contract and portability sequence](camera-profile-portability.md). Its
direct tests (`aravis_adapter`) cover the unknown-device, exclusive-open,
validation, readback and close items from the checklist below, using Aravis's
in-process Fake device. GIGE-MEL-009 adds `IFrameStream`: SDK-buffer-backed
leases that survive stop and close, a bounded pool, receive timeout, stop and
close wakeup, restart and failure cleanup, and (GIGE-MEL-009-R1) an uncertain
acquisition-command outcome that blocks reuse until an explicit stop or close
resolves it, plus a fresh read-only acquisition preflight
(`aravis_stream_contract`). Its production timestamps remain deliberately
invalid, so the common provider rejects its frames. Confirmed control-loss
handling is implemented (see below), and limited physical Mono8 observations
are recorded in the [Cognex record](cognex-cic-5000r.md). Physical unplug behavior,
production timing and a portability `BackendCase` remain open; fixture and
physical capture evidence do not make this a production-supported MEL backend.
GIGE-MEL-010 (`aravis_timestamp_contract`) observes the raw SDK timestamps. It
also records the evidence a camera profile needs before it may return a valid
`FrameTimestamp`, in the
[camera-timing qualification checklist](aravis-integration.md#camera-timing-qualification-checklist).
Its virtual-clock MEL publication is a test fixture, not a time mapping. See
[Aravis integration](aravis-integration.md).

## Adapter acceptance checklist

### Confirmed control loss is not a frame timeout

GIGE-MEL-012 subscribes privately to Aravis `ArvDevice::control-lost`, emitted
by the GigE heartbeat thread. Its callback stores only a sticky atomic latch;
it never calls MEL, takes device locks, performs I/O or releases native objects.
The adapter returns `disconnected` with "Aravis reported camera control lost",
without claiming independently measured physical disconnection. All wrappers
share this terminal logical-device state; configuration reads/writes and new
acquisition are refused until explicit close and a **new** open. An SDK read
success cannot recover it. Ordinary packet starvation remains a timeout.

At lease admission, the last false atomic observation defines the concurrency
boundary; already committed leases cannot be retroactively revoked. Stop/close
retire local receivers without an explicit AcquisitionStop after known loss,
retain source bytes, and release the reservation only after native stream/device
finalization. Disconnecting a signal handler alone does not ensure its emission
has relinquished the instance reference; releasing the final reference on the
heartbeat thread can cause self-join. The pinned-specific closure/ref-count
handshake, SDK cleanup I/O, simulator evidence, explicit recovery and limitations
are documented in [Aravis integration](aravis-integration.md#confirmed-camera-control-loss-gige-mel-012).
No public backend/provider contract or provider worker change is needed.

Physical unplug detection, broader hardware qualification and real integration-start
timestamps remain open gates. The existing GIGE-MEL-009-R1 uncertain-command
recovery policy still applies when the SDK has **not** confirmed control loss.

Before an adapter is called supported:

- Record SDK version, supported platform/compiler, licensing/redistribution requirements, camera models/firmware, and feature profile.
- Make SDK dependency discovery optional; the synthetic/core build and tests must still work without that SDK installed.
- Add a `BackendCase` for the adapter and pass the shared MEL-provider portability scenarios ([backend portability](backend-portability.md)) with its own identities, capabilities, configurations and documented frame/time facts.
- Write adapter-specific direct contract tests for unknown device, exclusive/open behavior, full configuration validation, readback, receive timeout, stop wakeup, and close. The synthetic `backend_contract` suite is synthetic-specific and is not reusable as-is.
- Hold a source lease across additional frames, pool exhaustion, stream stop, and logical device close; verify immutable bytes and valid final release.
- Verify source-pool bounds and recovery after release, including release from another allowed thread.
- Verify frame completion status, stride/payload validation, native ID behavior, generation boundaries, and time conversion.
- Test disconnection during receive and control, native error translation, late callbacks, and teardown with queued/held results.
- Load the real MEL provider using the same native client used for synthetic, receive registered-buffer images, issue both C2 and Image camera commands, and stop/restart.
- Record actual hardware results separately from synthetic/unit test results. Do not infer network throughput, packet-loss recovery, PTP accuracy, or latency from a fake camera.

When an adapter appears to require a backend-specific condition in the MEL facade, first ask whether the missing distinction belongs in a typed capability, a normalized frame field, or the camera profile. A vendor `if` in the facade is usually evidence that the boundary needs work.

[aravis-camera]: https://aravisproject.github.io/docs/aravis-0.8/ArvCamera.html
[aravis-thread]: https://aravisproject.github.io/docs/aravis-0.8/thread-safety.html
[genicam]: https://www.emva.org/standards-technology/genicam/introduction-new/
[gentl]: https://www.emva.org/wp-content/uploads/GenICam_GenTL_1_6.pdf
