# GIGE-MEL-MSTREAM-007 — Multi-stream timing configuration and authoritative readback

This is the original design. [R1](GIGE-MEL-MSTREAM-007-R1-design.md) supersedes
its recovery authorization, native validation and retirement ordering. In
particular, a valid observation after a rejected recovery never authorizes a run.

Fetched `origin/main` (merged PR #86): `a813a1e8a4ca5432a483d3fa646b03e31d295b40`,
tree `5a550ec39a3916dd5a38ca0cd2746005d27cc030`. The prior local checkout had
that same tree. Existing worktrees and qualification artifacts were preserved.

**Disposition: implemented for explicitly declared timing scopes.** One
controlled Aravis fixture profile qualifies a device-wide native timing policy.
The SDK-free recording fixture qualifies mixed device, transport and product
scopes. No physical detector, production profile or production Pleora fixed
plan is admitted.

## Preflight audit

| Existing restriction | Disposition |
| --- | --- |
| `ChannelCore::configure_locked` rejects nonlegacy products | Retained for `gige-mel.camera-config` and CameraCommand. A separate transaction handles the new schema only when the device has the timing companion. |
| Aravis `apply()` rejects fixed native image plans | Retained. Timing uses a separate companion and never `apply()`. |
| Runtime topology is immutable; `ChannelCore` retains a pointer into it | Retained. Timing lives in a separate, atomically replaced, immutable `shared_ptr<const ImageTimingSnapshot>` keyed by `ImageProductId`. |
| `Control::getCapabilities()` returns a borrowed discovery vector | Retained. Geometry and representation are unchanged, so buffer sizes stay valid. |
| Native acquisition freezes product configuration into receiver runs | Extended: each new run applies the current snapshot to a private copy of each product. Active and retired runs keep their copy. |

The wire fixture previously exposed `AcquisitionFrameRate` and `ExposureTime`
as constant, unselected GenICam Float values. They are now device-wide
registers (integer Hz and integer nanoseconds), exposed in native Hz and µs
through Converter nodes, and writable only while the fixture is not acquiring.
They are not indexed by the stream-channel selector, so the controlled policy
is device-wide and makes no selector writes.

## Typed model

`include/gige_mel/backend.hpp` adds SDK/MEL-independent values:

| Type | Meaning |
| --- | --- |
| `ProductTiming` | Product ID, positive integer Hz, positive nanoseconds |
| `ImageTimingSnapshot` | One entry per admitted product (≤ 32), keyed by ID; order carries no meaning |
| `TimingControl` | `fixed`, `device`, `transport`, `product` scope of one field |
| `ProductTimingSupport` / `ImageTimingSupport` | Immutable per-product scopes for rate and exposure, independently |
| `IMultiImageTimingConfiguration` | Optional device companion: support, complete readback, complete apply |

`validate_image_timing_support` requires a multi-transport topology, exactly
one entry per product, known scopes, and consistent members of each shared
scope. `validate_image_timing` rejects missing, duplicate and unknown IDs,
nonpositive values, a conflicting value within a `device` or `transport` scope
and, given a fresh baseline, any change to a `fixed` field. It never chooses
one of several conflicting values. Absence of the companion preserves every
existing rejection. No method is added to `ICameraDevice`.

## Profile policy

`src/profiles/image_timing.hpp` adds optional `IProfileImageTiming` on the
selected profile state. It receives a borrowed `ImageTimingAccess`: typed
`IDeviceFeatures`, an optional checked per-transport selection, a connection
check and a before-write guard. The profile owns feature names, units, scope,
ordering and the fresh bounds checks before each setter. The common provider
guesses no features, infers no scope from receiver count, derives no exposure
from rate, and performs no arbitrary writes.

The example/test policy `examples/profile_module/fixture_timing_policy.hpp`
(device-wide) converts with the existing checked monochrome helpers, rejects an
exposure longer than the requested period, checks fresh read/write bounds before
any write, orders rate first only when the period lengthens, and rechecks fresh
bounds before each setter. It is a fixture policy, not a camera claim.

The matched-C++ loader forwards the companion alongside navigation and both FOV
companions; the forwarding wrapper keeps its own module pin. `image_timing.hpp`
is in the build-identity closure (`ProfileBuildIdentity.cmake`); modules must
be rebuilt. The descriptor, discovery symbol and interface revision are
unchanged.

## MEL entry point and schema

The existing C2 `ConfigSetCommand` accepts the provider-defined
[`gige-mel.multi-image-timing` version 1](../configuration.md#multi-image-timing-schema-version-1)
only when the device has the companion. The legacy `gige-mel.camera-config`
schema and CameraCommand are unchanged; an Image-origin CameraCommand stays
unsupported for nonlegacy products. No upstream declaration changes.

## Transaction

Under `Runtime::operations`, after the existing reentry/detach/closing checks:

1. Require initialization and the companion; reject an owned task session, any
   Image receiver or prepared group (including dormant receivers and owned
   faulted subscriptions), any Stack acquisition, a preparing group and a
   provider cleanup fence. The adapter's latched retirement status (no I/O)
   must also report resolved. A rejection here does not create a provider fence
   and cannot clear one.
2. Check generation exhaustion; validate identities and relationships, using
   the last valid actual snapshot (or a fresh read when invalid) to protect
   `fixed` fields.
3. Mark the timing state `applying` (under `state_mutex`, briefly), release the
   lock and call `apply_image_timing` with no provider lock held.
4. Always read back afterwards, including after an error or exception.
   Validate the readback. Under `state_mutex`, advance the generation, set
   validity and atomically publish the new snapshot pointer if valid.
5. Preserve the primary apply error and append any readback error.

Success requires apply success, complete valid readback and exact agreement with
the request. A valid but different readback (quantization or partial writes)
is retained as actual, and the command is rejected. Nothing is rolled back.

## Generations and recovery

| Quantity | Owner | Meaning |
| --- | --- | --- |
| Requested snapshot | Request only | Never published |
| Actual snapshot | `Runtime::actual_timing` | Last valid complete readback; historical when invalid |
| Validity | `Runtime::configuration_valid` | Gates every enable |
| Configuration generation | `Runtime::configuration_generation` | Advances after each attempted apply; checked for exhaustion |
| Run token | `Runtime::image_run_token` | Fresh per attempted acquisition, independent of the above |

Invalid readback prevents Image enable. The recovery path is a fresh, complete,
valid stopped-state ConfigSet. It cannot clear a native command, control-loss
or retirement fence: such states reject configuration before any write.

## Acquisition integration

`make_image_transport` (independent and prepared paths, including dormant
routes) and the initiating subscription overlay the current snapshot onto
private product copies before product FOV resolution and route construction.
Frame validation compares the full frozen configuration, so a descriptor with
old timing or an old token is rejected. `FrameHeader::integrationTime` comes
from the validated descriptor. Additional prepared subscriptions join the
already frozen group. No timestamp meaning changes.

Aravis freezes `admitted_timing` into a private copy of the plan entry for each
new `Run` (and multipart component descriptors). Before allocating anything,
each start rereads native timing and refuses if it differs from the last
authoritative readback, without adopting the new value. A transaction
invalidates `admitted_timing` until the next valid readback. Configuration
requires no active receiver and no unresolved command, makes no receiver,
destination or AcquisitionStart/Stop call, and uses the existing device lock,
feature service, before-write hook and checked selection. Retained leases from
earlier runs keep their own frozen descriptors and storage. The MSTREAM-006
stopped-only blocker is unchanged.

## Health

When the companion is present, detailed status appends
`gige_mel.image_timing_state` (`current`, `applying`, `invalid`),
`gige_mel.image_timing_products`, and per-product
`gige_mel.image_timing.<id>.frame_rate_hz` / `.exposure_ns`. When the state is
not `current`, retained values use the `gige_mel.image_timing_historical.<id>.`
prefix, or are absent during `applying`. The snapshot pointer is captured
under `state_mutex`, so a report never mixes two snapshots.

See the [validation record](GIGE-MEL-MSTREAM-007-validation.md).