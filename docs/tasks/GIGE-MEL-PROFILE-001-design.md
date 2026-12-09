# GIGE-MEL-PROFILE-001 — dual-spectrum camera evidence audit

**Disposition: `BLOCKED_SENSOR_INTERFACE_EVIDENCE`.** No physical camera
profile, module, registration, or runnable detector example is delivered. No
adapter, provider, MEL interface, or matched-C++ interface revision changes.
The fetched baseline is `e1722194bb920a6055be4c54c5089391eedb51f4`, including
PRs #68–#74 and the GVCP resource-retirement correction.

## Evidence matrix

Audit scope: task-supplied requirements, tracked sources and records on merged
`origin/main`, and public project issue/PR references. The repository's
[physical evidence](../qualification-evidence.md#cognex-cic-5000r-physical-observations)
identifies a different camera (Cognex CIC-5000R). The
[PR #74 design](GIGE-MEL-PAYLOAD-001-design.md) explicitly leaves detector
identification and payload interpretation open. No authorized restricted
evidence bundle or artifact location was supplied. No detector was discovered,
opened, queried, or operated to fill those gaps.

| Subject | Established fact and source | Missing physical evidence / decision |
| --- | --- | --- |
| Device identity and compatibility | No target identity in the task brief or audited records. The [Cognex module](../../camera_profiles/cognex_cic_5000r/README.md) is a module template only. | Manufacturer, model, supported firmware, GenICam XML identity/version and compatibility policy. Obtain an authorized ICD and matching XML/identity readback. |
| Transport and control | The task proposes two used GVSP channels. [MSTREAM-003](GIGE-MEL-MSTREAM-003-validation.md) demonstrates two receivers with a controlled Aravis sender. | Actual channel count and mapping, supported acquisition/trigger mode, and control authority required to inspect and operate. No target feature dump or GVCP/GVSP capture was available. |
| Processed A and B | The task assigns logical IDs 100 and 200 and intends Float32 with fixed dimensions; the [provider representation](../pixel-representation.md) supports little-endian scalar binary32 with explicit agreement. | For **each**: actual channel and component key, exact symbolic/numeric format or vendor namespace and IEEE-754 evidence, word order, dimensions/origin, row stride/padding, logical readable span, transport `PayloadSize` and receive extent, native exposure/rate, and frame/block identity. No target payload description or representative samples were available. |
| Auxiliary placement and identity | No target layout evidence. [PAYLOAD-001](GIGE-MEL-PAYLOAD-001-validation.md) qualifies bounded scalar multipart images with a project-controlled sender, not a detector. | Header/leader extension, multipart, chunk, GenDC, or other region? Establish the exact native key, offset and length in the defined backing, reserved regions and SDK retention/provenance. No target wire sample or auxiliary ICD was available. |
| Auxiliary sample organization | Scalar UInt16 is a conditional deployment goal, not an observation. The existing `mono16` descriptor is little-endian, one scalar, full-width UInt16. | Encoding and byte order; scalar vs. packed, interleaved or heterogeneous organization; independent geometry and stride; mapping to the processed image and native block. Neither a 16-bit word nor a shared block ID establishes these facts. |
| Sequencing | [Aravis](GIGE-MEL-MSTREAM-003-design.md) and [Pleora](GIGE-MEL-MSTREAM-004-design.md) coordinators exist with controlled evidence. | Stopped/live selection, multiple prepared destinations, camera-wide start/stop, live join, independent retirement, rejoin, and cleanup on failure are not established for this camera. |
| Timestamp and exposure | [Current adapters supply invalid production timestamps](../architecture.md#status), which MEL delivery rejects; existing positive native-fixture MEL delivery uses a virtual test clock. | No detector timing documentation: clock domain, unit, width, epoch, rollover/reset/discontinuity, timestamp event, actual exposure duration and per-component temporal association are unknown. |

### Proposed deployment mapping (not confirmed native facts)

| Proposed GVSP channel | Provider-local product | Intended representation |
| --- | --- | --- |
| 0 | 100 — Spectrum A | Float32 |
| 0 | 300 — raw auxiliary | UInt16 only if qualified as a scalar image |
| 1 | 200 — Spectrum B | Float32 |

No physical mapping is confirmed. Product IDs are not native component IDs.
The intended topology is one standard Control and three independently
attachable standard Image channels backed by **two** receivers. If the raw
contract cannot be represented, do not claim the three-product deployment or
silently publish only a subset of an admitted three-product plan.

## Fixed configuration policy

Categories below distinguish requested scope from confirmed camera behavior.
No field is currently established as **fixed and readable** or **supported and
writable** on the target. Reject unsupported requests; do not treat a requested
value as actual readback.

| Field | Classification | Evidence or constraint needed |
| --- | --- | --- |
| Image geometry / dimensions | Not yet established for readback; dimension changes unsupported by design | Fixed independent geometry for each qualified product, with readback or other qualified immutable declaration checked against the SDK frame facts. |
| ROI and offsets | Unsupported as changes; native origin not yet established | Confirm effective offsets, coordinates and any native crop state. Do not inherit ROI setters. |
| Pixel format | Not yet established; switching unsupported in the proposed fixed plan | Exact native enum/value, payload identity, layout and byte order per product. |
| Exposure / integration duration | Not yet established | Scope, actual units, bounds/access, mode dependencies and representability. No writes absent a qualified configuration contract. |
| Frame rate | Not yet established | Actual readback, scope, units, access, and quantization; do not silently round to integer Hz. |
| Acquisition mode | Not yet established | Required actual mode and command scope; no implicit mode changes. |
| Trigger mode | Not yet established | Required selector/trigger state and ownership; no default assumed. |
| Camera-specific controls | Not yet established | Identify only controls needed for the admitted contract. No guessed nodes or write sequence. |

The current fixed-plan Aravis and MEL paths reject device-wide configuration
commands. A future finding that exposure or rate is writable on the camera
does not make that control available through MEL; enabling it would require
reviewed fixed-plan configuration and readback support. Until then, verify
the effective settings rather than exposing setters.

## Integration decision once evidence exists

1. **Module and state.** Follow the [authoring contract](../camera-profile-authoring.md)
   and [tutorial](../camera-profile-tutorial.md). Use a dedicated module under
   `camera_profiles/<confirmed_camera_model>/` following the Cognex standalone
   build. Use an exact canonical ID, matched build identity and
   [interface revision 3](../../src/profiles/profile_module.hpp). The
   [loader](../../src/selection/profile_loader.cpp) and
   [offline session selection](../../src/selection/session_selection.hpp) do
   not admit a device. Trusted module load and factories must perform no camera
   I/O. No fallback. In `ICameraProfile::open`, admit only the exact identity,
   firmware/XML contract and required typed `IDeviceFeatures` facts; return an
   independently owned immutable `ICameraProfileState`, with neither SDK nor
   MEL types and no borrowed feature services. Distinguish a failed read from
   an absent feature. Compare fresh actual readback at preflight; never repair
   the camera state. Compose or derive from the
   [monochrome defaults](../../src/profiles/mono_free_running_profile.hpp)
   only where the assumptions match. A dedicated fixed-plan state can reuse
   shared unit/layout checks and the plain-image frame validator without
   inheriting singleton configuration or writable ROI policy.
2. **Plan and admission.** Freeze a `NativeImagePlan` with one
   `NativeImageTransport` per receiver and
   exact channel, stable source ID, category, capacity and required components.
   Declare each `NativeImageComponent` with its observed identity (or the
   singleton plain-image field), stable product ID, `PixelRepresentation`,
   independent geometry, source stride/span and qualified native region. Keep
   capacity, exact received extent and logical image bytes distinct. For fixed
   multipart, require exact received extent and component offsets/lengths; use
   [whole-container validation](../../src/profiles/frame_policy.cpp) and topology
   validation before exposing logical slices; reject invalid plans without
   partial discovery. Plain images use their separate whole-image admission
   path; the multipart extent fields are not plain-image assertions. Do not
   route by order, geometry or format. The
   [test profile](../../tests/support/native_image_test_profile.hpp)
   illustrates these interfaces only; no `AuxGvsp` fixture values are admitted
   as sensor facts or registered for production.
3. **Payload and SDK fit.** Pinned Aravis 0.8.36 is first. It exposes assembled
   payload and per-part views for the qualified multipart form; the SDK part
   component accessor gives the wire **Data Purpose ID** for that form, not
   Source ID or packet index. That identity and the current shared stream word
   order are valid only if proven for the detector. An arbitrary leader extension
   may be consumed without retention; a capture alone does not prove access.
   Never infer offset from packed primary size or unused buffer capacity. If a
   new category is needed, reject it and first document the minimal adapter
   change to extract **observed**, bounded component facts from retained SDK
   storage (or the missing SDK access if no such storage exists). Qualify it
   with a sanitized fixture before expanding admission. Keep SDK extraction in
   the adapter and camera interpretation in the profile. Reuse receiver-local
   shared-buffer leases, bounded pending siblings and generation-based retirement.
4. **Preserve raw organization.** Only publish `mono16` if the entire qualified
   region is a scalar UInt16 image in the existing representation. For interleaved,
   heterogeneous or ambiguous samples, keep the original organization in the
   restricted evidence and leave the product unsupported pending a qualified
   representation or firmware change. Do not deinterleave, discard a spectral
   band, flatten samples into invented geometry, swap bytes, or add routing
   copies. Future independently qualified raw image components can be additional
   logical products on the same transport without another receiver.
5. **Sequencing and discovery.** Use the existing coordinators. Distinguish
   read-only profile checks from SDK ownership and channel selection: Aravis
   fixed-plan verification saves/selects/restores the selector at open and
   start via `verify_native_image`; do not rely on the legacy singleton
   `preflight()` to check the fixed plan. The pinned default selector is local
   GenApi state but XML can bind it to device state. Prove it is local for
   read-only discovery, or keep that path unadmitted until a separately
   reviewed observation path is available. Do not use discovery to change
   camera configuration. Current Aravis
   multi-transport admission requires live selection and independent retirement
   even for batch-only startup. Batch-only with those permissions still rejects
   sequential MEL enables (each new transport is selected individually).
   An explicit provider-level prepared receiver set would need separate design
   and qualification; no implicit pre-arm or stop/restart. Do not take over an
   existing destination; require bounded cleanup and verified restoration.
6. **Clock and other backend gates.** Keep production timestamps invalid until
   a separate detector clock/exposure qualification establishes integration-start
   mapping per product, including uncertainty through resets and wrap. Neither
   host receive time nor a shared block ID proves an integration-start event.
   Pleora stays backend-independent but production fixed-plan admission remains
   rejected. Controlled eBUS SDK memory does not establish native wire reception,
   multipart backing, live join, independent retirement, or native destination
   restoration. Do not create a second camera profile for eBUS. GenTL remains
   read-only, not a streaming substitute.

See the [authorized-session checklist](GIGE-MEL-PROFILE-001-camera-integration-checklist.md)
for required observations and the proposed consumer composition, and the
[validation record](GIGE-MEL-PROFILE-001-validation.md) for regression scope.