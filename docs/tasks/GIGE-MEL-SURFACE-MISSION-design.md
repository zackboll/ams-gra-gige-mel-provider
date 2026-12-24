# GIGE-MEL-SURFACE-MISSION — Track and Stack scope

**Decision: Path C for Track.** Leave Track unadvertised and unattached. Keep
Stack source-gated and correct the lifecycle precedence of its unsupported
LOS3D registration. Do not add a source interface, a config override, an
unreachable concrete Track object, or an alternate factory.

## Authority

Starting main is PR #101 merge `f647d1839d81e1bcddbc4a0b17ea3b35cc4c3dde`
(tree `6e44b507786aae8000b0becd163fa1c5378f4e5b`). Reviewed independent Git
objects at [IR MEL][ir] `8d9224519f12b44e0b28815755c56a32a28d24a0`
(tree `bfc72a6a2e1929db9a90c0af78328085fb0ae3ec`) and [Common MEL][common]
`f6908437d8fd2f7fb69896f9eb9cfd272d10c439` (tree
`f1f146d79f03a2ca0a59412aaf3d2c6d7dfba40f`). `TrackChannel.h` has blob
`d7cbb9bf704dcbc2436f0f51cf490b1ad9ec0ae0`; it and the Track-only payloads
are outside the vendored/install closure. The closure, pins, and installed
matched C++ profile inputs do not change.

## Track declarations

[TrackChannel][track] virtually inherits `Channel`. Its class is
`@RequiredIfTrack`, with prose requiring it in implementations supporting the
channel. `ChannelType::IRSTTrack` identifies that route; the enum's note says
candidate objects can come out of **Track or Image**. The enum is required as a
type, not a list of universally advertised channels. No ordinary Image-only
camera needs a Track attachment on the strength of the class/type alone. The
two system-data provisions below are not settled by that rule.

`CB<T>` denotes `std::function<void(Channel&, const T* const)>`. Each
`registerMetadataCallback(CB<T>)` returns IR `Return`. Each `send` takes its
argument by value and returns Common MEL `RequestFor<CommandStatus>`.

| Declaration and annotation | Applicability, generic work and remaining source/authority gap |
| --- | --- |
| `~TrackChannel() override = default` — `@Required` | Required lifetime on a supported Track attachment under the enclosing predicate. An Image-only profile has no Track instance to destroy. Provider can close admission, cancel the admitted source, join and drain before replacement; pin defines no Track-specific retirement protocol. |
| `send(SystemTrackDataResponse)` — `@Optional`, but prose says “must be provided … for all IR MEL implementations” | Unresolved: whether the tag, prose or enclosing class governs and on which channel. The payload is `@Optional` for tracking or OEM pointing and distinguishes command, request and track IDs, system time and range/angle validity. A source must define consumption and matching/expiry including unsolicited, duplicate or stale responses. Provider can transport a typed result and correlate where semantics are known; it cannot acknowledge data it did not consume. The distinct C2 overload has its own unsupported contract, not evidence of Track admission or semantics. |
| `send(TrackDataUpdate)` — `@RequiredIfTrackUpdate` | Required on the supported path when the MFA accepts updates, not for an Image-only MFA or inferred from output support. Unsolicited service input carries platform/capability/activity/track/entity identity, status, times, directional position/velocity and covariance, but not a `CommandID` field. Source owns acceptance, identity, ordering, validity and effect. The expected `CommandStatus` ID and authoritative response policy are unspecified; don't derive an ID from `trackId`. |
| `registerMetadataCallback(CB<CandidateObjectMessage>)` — `@RequiredIfDetectCandidateObjects` | No detection means no duty to publish. An MFA that detects needs a defined route: the same conditional registration exists on Image; the enum note does not settle exclusive or duplicate delivery. The payload (`@RequiredIfBuiltInTracker`) includes header, inertial state and a fixed candidate array, not a promise that all slots are valid. The source supplies count/identity, coordinate/time provenance and any Image association. Provider can admit and transport an owned message. Enumerator: `CandidateObjectMessage`. |
| `registerMetadataCallback(CB<IRSTTrackReport>)` — `@RequiredIfTrack` | Required for an MFA that tracks. The payload describes a response to an IRST task (activity, system time, measured/filtered NED, state/mode, age and other measurements). Establish task association, provenance, validity and lifecycle with the source and target Skill. Provider transports, not generates, the report. Enumerator: `IRSTTrackReport`. |
| `registerMetadataCallback(CB<RequestSystemTrackData>)` — `@Optional` | A non-tracking MFA can still request data for pointing. This is not a requirement where pointing doesn't use it. Whether that MFA advertises Track, uses C2, or both is unresolved. The source needs real requests, request/track identity, deadlines, response routing and handling of missing data. Provider can reserve and dispatch those requests. Enumerator: `RequestSystemTrackData`. |
| `registerMetadataCallback(CB<CandidateObjectPreProcMessage>)` — `@Optional` | Intended for MFAs using the preprocessed product. Also declared on Image. The payload (`@RequiredIfBuiltInTracker`) includes header, inertial state and a collection of preprocessed entries. The source owns their meaning, bounds and routing. Provider can carry, not synthesize, this product. Enumerator: `CandidateObjectPreProcMessage`. |

The four enumerators describe registration, not command admission. There are
no separate metadata enumerators for the sends. Registrations specify
`NotSupported` if unimplemented, `Success` for successful registration, and
`Fail` for duplicate registration. An actual unsupported endpoint must not
retain a callable or do source work. A future send can express an error
without constructing a status (`RequestFor<T>` is
`future<ErrorOr<shared_ptr<T>>>`; Common MEL has `ErrorCode::Unsupported`). A
payload carrying `Rejected` is distinct from that error. Do not guess which
is required on Track. No Track operation is callable today: Control returns a
null channel pointer, not a typed per-operation result.

## Control and inherited declarations

Required `Control` operations: `~Control()`, `init(const std::string& = "")`,
`getCapabilities() const`, `getVersionInfo() const`, `attachChannel(const
Config&)` and `detachChannel(std::shared_ptr<Channel>)`. The native path uses
the existing `getControl` factory. `Config` carries type, `UCI_ID`, listener,
platform and sensor location. `UCI_ID` equality means UUID **and** descriptive
label. There is no Control token in `Config`: identical descriptors from two
Managers configured with the same instance name cannot be told apart. Stack
rejects different full IDs (including equal UUID/different instance label),
and detach is always scoped to the actual `Channel` object owned by that
Control. Same advertised identity is reusable following completed retirement;
a retained old handle cannot detach its replacement. The alternate Track and
Stack `IRFactory::loadChannel*` helpers and `IRCreateFunctions` pointer types
are not new native entry points or proof of a source requirement.

[Channel][ir] has nine required declarations, shared by both families and
counted once. `using` declarations re-expose overloads without adding rows.

| Required inherited declaration | Supported Stack path and potential Track reuse |
| --- | --- |
| `virtual ~Channel() = default` | Provider retires the actual attachment; destruction is not an implicit release of delivered bytes. Reuse for a future Track source. |
| `sendKeepAliveRep()` → `RequestFor<Return>` | Generic live keepalive; not a source probe. |
| `send(ChannelCommsTestReq)` → `RequestFor<ChannelCommsTestRep>` | Generic correlated reply; no mission or image work. |
| `registerMetadataCallback(CB<ChannelCommsTestRep>)` → `Return` | One generic reply slot; `ChannelCommsTestRep` enumerator; existing reservation/retirement, not a mission capability. |
| `registerBuffer(std::shared_ptr<Buffer>)` → `Return` | Before enable or after disable for Stack host destinations. For future non-frame Track use SURFACE-002: lifecycle rejection first, then `NotSupported`, no buffer inspection, binding or pool. Required wording is explicitly about an image stream; broader conformance remains an authority question. |
| `unregisterBuffer(std::shared_ptr<Buffer>)` → `Return` | Stack requires stopped/released buffer; does not implicitly release. Same non-frame rejection as register for future Track. |
| `enable()` → `Return` | Stack needs admitted source, listener, buffers and exclusive acquisition. Base metadata-only enable is reusable without acquiring an Image/Stack receiver, but Track event admission is not defined by the frame-stream prose. |
| `disable()` → `Return` | Stack stops/wakes/joins; keeps held bytes and attachment. Future Track source needs an explicit pause/cancel/drain rule. |
| `getCapabilities() const` → `ChannelCapability` | Generic descriptor. Do not infer support from layout, enum presence or a default field. |

## Stack: required interface is not a source

`StackedImageChannel` and `~StackedImageChannel() override = default` are
`@Required`; the virtual `Channel` base and shared overloads above apply.
`registerMetadataCallback(CB<LOS3D_KinematicsType> const&)` is `@Optional`;
its enum is `LOS3DKinematicsType`. `StackedImageListener : public
ImageListener` and its `Return onImageStack(Channel&, const StackFrameHeader&,
shared_ptr<Buffer>)` are `@RequiredIfImageStack`; the inline default returns
`NotSupported`. The listener destructor is tagged `@Required` on that
conditional listener. Its inline `void onImage(const Channel&, const
FrameHeader&, shared_ptr<Buffer>)` is a no-op, not an alternative delivery
route or a buffer release. `StackFrameHeader` is `@RequiredIfImageStack`;
its packed-size units and TSI formation semantics remain unresolved upstream.
`ChannelType::StackedImage` and the presence of a `StackedImageListener`
allow selecting a qualified product, not manufacturing one.

The pinned requirements do **not** justify opening a no-source channel: no
source can satisfy the enabled frame contract, and the consumer-side
conditions cannot simply erase the required class/destructor wording. This
is the local source-gated experimental profile, not a universal conformance
claim. Keep genuine Stack formation separate from ordinary Image products,
receivers, components, bands and layouts. No conversion or aggregation of
Image input is a Stack source.

### Current admission and retirement

* Init queries the optional `IStackedImageSource`, validates `StackSupport`,
  and publishes no Stack for missing, disabled or malformed declarations.
  Attach requires the discovered full ID, correct type, a `StackedImageListener`
  and no existing Stack attachment. No source is opened by attach.
* Enable revalidates the immutable descriptor and checks buffer, mode and
  acquisition fences before opening. The source supplies a pre-formed
  generation-bound lease; the provider copies, publishes and invokes only
  `onImageStack`. Existing Image/Stack exclusion is bidirectional. Failure to
  open leaves no provider claim; terminal receive/listener failure fences
  competitors until retirement. An in-progress join does not clear the fence.
* Stop is cooperative and idempotent. There is one retirement of each stream;
  owner, worker exit and source destruction may each request cancellation.
  The installed stream has no fallible retirement result; bounded stop/wake
  is a source obligation. It cannot report a successful retirement while
  still owning acquisition. A blocked callback can delay completion; no new
  timeout or forced release is introduced.
* Detach marks the handle, closes callback admission, joins the worker and
  drains applicable reservations using existing `ChannelCore` machinery.
  Delivery admitted before retirement completes against its original handle.
  Retired sources cannot publish to newer listeners. Application-owned bytes
  stay held through failure, Standby, detach and owner handoff until explicit
  `Buffer::release()`.
* Stack LOS3D is not advertised or synthesized. A live registration (empty
  or nonempty) returns `NotSupported`, with neither a retained slot nor I/O.
  Reentry, unavailable Control or detached handle returns `Fail` first as in
  SURFACE-004. No operation lock is needed: a Control pin plus the atomic
  detach check decides an immutable negative capability. A racing retirement
  after the check does not retroactively change the result. This is a local
  precedence correction, not a change to Image LOS or optics semantics.

See the [Stack provider contract](../stacked-image-provider.md),
[SURFACE-002](GIGE-MEL-SURFACE-002-design.md),
[SURFACE-003](GIGE-MEL-SURFACE-003-design.md),
[SURFACE-004](GIGE-MEL-SURFACE-004-design.md),
[QA-LIFETIME](GIGE-MEL-QA-LIFETIME-validation.md) and
[SURFACE-NAV](GIGE-MEL-SURFACE-NAV-validation.md) for the reused contracts.
Instrumentation and Cognex `TIMESTAMP_PROVENANCE_BLOCKED` are independent.

## Minimum facts to unblock Track

1. Obtain the target Skill's channel obligation matrix: the Track/pointing
   predicate, native attachment expectations, `SystemTrackDataResponse`
   tag/prose resolution, and which of Track, Image and C2 own shared products.
2. Select one real externally supplied output and its documented event trigger,
   payload provenance/validity, task and frame identity (if any), granularity,
   admission conditions and borrowing duration. For an input, first define
   consumption, correlation, terminal errors and ordering. Do not require a
   universal interface for all six operations to implement one qualified path.
3. Agree on explicit support, generation/attachment scoping, source start,
   stop, exception, cancellation and join obligations, concurrency with
   Image/Stack, and replacement after admission closure and drain.
4. Independently verify the measured upstream header closure and installed
   consumer compatibility before adding any Track interface to the SDK.

An external adapter supplies actual source contracts, not MEL channel
implementation: provider discovery, Config admission, uniqueness, result
translation, object identity and callback synchronization belong here. Any
future companion belongs alongside `ICameraDevice`, not in its mandatory
vtable. Reuse `ChannelCore` callback reservations with attachment-specific
owners and borrowed payload only during invocation. Dispatch outside locks,
contain exceptions, and reject lifecycle reentry. A Path B shell with no
legitimate source would falsely advertise support; a Path A source chosen
from data fields alone would encode speculative semantics. Neither is needed
for the qualified source-formed Stack path today. Private integrations stay
outside this repo, with the existing [installed authoring contract](../installed-profile-authoring.md)
and no stable binary ABI promise.

## Completeness decision

No class changes: 94 applicable operations, 32 generic, 8 delegated, 18
partial, 26 stubbed and 10 unimplemented (Track 7, Instrumentation 3).
Functional stays 40/94 (42.6%); surface stays 66/94 (70.2%). Attachment
rejection is evidence on Control, not Track. Stack LOS3D is still a reachable
unsupported stub. The correction neither adds metadata nor changes Stack
formation, delivery, retirement or supported buffers.

[ir]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/tree/8d9224519f12b44e0b28815755c56a32a28d24a0
[common]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-common-mel/tree/f6908437d8fd2f7fb69896f9eb9cfd272d10c439
[track]: https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/blob/8d9224519f12b44e0b28815755c56a32a28d24a0/include/irmel/library/track/TrackChannel.h
