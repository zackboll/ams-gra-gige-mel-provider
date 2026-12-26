# GIGE-MEL-SURFACE-OPTICS — Static optical metadata design

## Baseline and decision

Refreshed `origin/main` at PR #103 merge `49b7f31523e0a5cff5612232d0f3620a5d1d5735`,
tree `70e857b963c490a718abe6d80ed3a0dc082a409d`. The measured baseline is 94
operations: 32 generic, 8 delegated, 18 partial, 26 stubbed, 10 unimplemented;
functional 40/94 (42.6%), surface 66/94 (70.2%).

**Path A.** Admit explicitly supplied static `BadPixelList` facts on fixed,
zero-offset Image products without timing reconfiguration. Preserve legacy
known-empty behavior. Leave distortion, Quaternion, LOS3D, NUC and calibration
commands/status unsupported. No physical or live optical interpretation is added.

## Pinned declaration audit

Authority: vendored IR MEL `8d9224519f12b44e0b28815755c56a32a28d24a0` and
Common MEL `f6908437d8fd2f7fb69896f9eb9cfd272d10c439`, especially
`ImageChannel.h`, `StackedImageChannel.h`, `C2Channel.h`, `Channel.h`,
`ChannelMetadataCapabilityType.h` and the corresponding value headers.
`@Required` and conditional annotations are quoted as obligations, not
evidence of conformance; the registration comments distinguish `NotSupported`,
`Success` and duplicate `Fail`. A metadata callback takes `Channel&` and a
pointer to const data. Pinned declarations do not grant ownership of that
pointer. Local policy borrows both arguments only through invocation.

| Operation | Pinned obligation and exact capability enumerator | Fields and established semantics | Provider disposition |
| --- | --- | --- | --- |
| Image BadPixelList | Required; `BadPixelList` | `uint32_t` array byte size, `uint32_t` count, owned `vector<BadPixel>`; each entry has `uint32_t` row and column and `BadPixelReason : uint32_t` (`Unknown` only). No time, calibration ID, origin, ROI association or serialization is defined. | Legacy explicit empty plus bounded static, per-product fixed raster snapshot; see below. Other geometry/configurations remain unknown. |
| Image OpticalDistortionMap | Optional; `OpticalDistortionMap` | Forward row/column-to-direction cosine grid and inverse direction cosine-to-row/column grid; see below. No time or product field. | Unadvertised; authoritative grid and raster semantics and a qualified source are missing. |
| Image LOS Report | Required; `LineOfSightReport` | Nanoseconds, sensor-relative `AzEl` (two doubles) for pointing and rates, double image rotation (radians), bool at-speed/in-tolerance, `uint32_t` validity flags and Common `Euler` platform attitude (three doubles). | Existing independent live legacy source: sensor FRD, angles/radians and rates/radians per second, source-relative time domain; optional fields must remain absent/invalid. Not synchronized to frames or inferred from FOV/navigation. |
| Image LOS Euler | Required; `LineOfSightEuler` | Nanoseconds at validity, Common `Euler` attitude and rates (double triplets), radians and radians/second. | Existing independent live legacy source, locally admitted sensor FRD intrinsic ZYX; per-subscription validation, no replay, retired with Image. |
| Image LOS Quaternion | Required if LOS Quaternion is supported; `LineOfSightQuaternion` | Validity nanoseconds, four doubles x/y/z/w in wander-North NED per header, three double FRD image-axis rates in radians/second. | Stub, not the same observation as Euler. Requires independent valid source with aperture/reference, conventions (including authoritative quaternion interpretation), time and retirement. |
| Image and Stack LOS3D | Both optional; `LOS3DKinematicsType` (not the payload spelling with underscore) | Nanoseconds, slant range/range error/rate/rate error doubles, six double symmetric angle/range covariance terms, Body/MFA/NED reference enum, azimuth/elevation and errors, absolute LLA reference point. No product association or validity/clock contract in the registration. | Both stubs. Requires source-defined target/reference, units, uncertainty and time, and explicit Image or Stack association. No conversion from other LOS types. |
| ImageListener.onImage | Required; no metadata enum | FrameHeader has nanosecond system/integration times; `uint32_t` raster sizes, storage bits, counts, identifiers and sensor-relative offsets; double FOV in radians and dither in pixel coordinates; format/flip/image type/flags, contributing sensor, inertial/nav vectors, and `uint8_t` band index. | Unchanged: admitted geometry, per-subscription FOV, attachment sensor information and qualified exposure/time mapping. No newly inferred nav/inertial or alignment values. Header is borrowed for the call; the application owns destination memory and explicitly releases the delivered Buffer before reuse. |
| C2 calibration configuration and status sends | Optional functions; no metadata enum for either | Each IR command contains `uint32_t` command/request IDs, returning a Common MEL `RequestFor<CalibrationConfiguration>` or `RequestFor<CalibrationStatus>`. Identity is not a map ID. | Typed Unsupported; the existing generic `CommandStatus` correlation path may report rejection. No calibration query, execution or calibration callback. |
| C2 CalibrationConfiguration and CalibrationStatus callbacks | Both optional; neither has a pinned metadata enumerator | Common calibration catalogue and completed calibration information (see below); configuration may be static, completed history is time-dependent. | Unadvertised, no payload/lifetime promised until a genuine device/source contract. A static defect list cannot serve these queries. |
| Image NUC temperature | Optional; no pinned metadata enumerator | `vector<TempPoint>` with per-point nanosecond timestamp, band, typed pixel value, `double` Kelvin temperature, optional `double` one-sigma temperature error and point-type enum. | Unadvertised, no temperature/NUC source, band association, time provenance or calibration execution. |

Common MEL `CalibrationConfiguration` is `vector<SubsystemCalibration>`:
`UCI_ID` calibration identity, interface enum, named items, and vectors of
component and capability `UCI_ID`s. `CalibrationStatus` owns active `UCI_ID`s
and completed records (calibration `UCI_ID`, nanosecond time tag, `uint32_t`
result enum, failure text and named per-item results/failures). These are
subsystem associations, not Image product or configuration identities. A future
implementation needs source identity, applicability and time provenance, plus
authority for how consumers discover the missing calibration and NUC enums.

The LOS source and time/optional-field restrictions are local and documented
in [Image LOS](../image-los-metadata.md); they do not establish camera attitude,
absolute orientation or a shared clock with frame time. C2 configuration and
status are distinct Common MEL payloads, not the two text forms of a defect
map. The upstream C++ types remain unchanged.

### Why OpticalDistortionMap remains unimplemented

`OpticalDistortionMap.h` defines `uint32_t` width/height (forward),
rightSize/downSize (inverse), and pixelsPerOdm (pixels per distortion map
sample); double min/max right and down direction cosine extents; a
`vector<ForwardRightDown>` (three doubles, unitless direction cosines in FRD)
and `vector<RowCol>` (two doubles for inverse row/column). There is no separate
byte-count field or serialized layout. Dimensions alone do not define the
linear indexing of both vectors, sample origin/phase and endpoint conventions,
inverse axis progression, or the relationship of samples to the admitted
raster, ROI and reference optics. Obtain those semantics and a provenance-bearing
source/consumer agreement before validating or advertising a map. No grid,
interpolation, fallback identity map or warping is introduced. At a usable
Image attachment distortion/Quaternion/LOS3D return `NotSupported` even for
empty callbacks. Callback reentry, unavailable Control and retired attachment
take precedence (`Fail`); no callable, operation lock, work or publication.
Stack LOS3D keeps its established equivalent policy.

## Local static profile and ownership

The optional `IStaticDefectListSource` is a companion of an explicitly selected
opened `ICameraDevice`, not a new virtual on that device. The integrator is
responsible for the calibration provenance (device identity, calibration
revision, applicability and coordinate mapping). No provenance string or
unqualified calibration time is fabricated in the MEL payload. The typed
declaration gives exact product ID, effective configuration, representation,
explicit state and ordered pixel facts. Return stable immutable views from the
opened device; provider copies at init and does not retain the views. No
backend I/O, polling, external parser or map selection by receiver ID.

Only nonlegacy fixed topologies of at most 32 products without the optional
timing-configuration interface are eligible. A candidate must match the
admitted product, complete effective configuration and pixel representation;
both image offsets must be zero. For this local native profile row increases
downward and column rightward from the first published raster sample (zero,
zero). No coordinate conversion, binning or ROI mapping. Configuration is
fixed for the opened device lifetime including across Control replacement;
changes require a new initialized manager/device. This is the validity boundary,
not an acquisition run token. A product mismatch, excessive entries, unknown
state, invalid reason, duplicate coordinate, inconsistent state/count or
out-of-bounds coordinate disables that product's metadata only. Unknown and
absent declarations do not substitute a known-empty list. Legacy keeps the
distinct existing explicitly known-empty bit across its supported configurations;
it does not query the companion. The fixed path never uses that bit.

Retain no more than 65,536 entries per product. Derive count from the exact
array length and preserve the supplied order. For the native C++ profile,
`size` is the number of bytes occupied by the `BadPixel` vector elements
(`count * sizeof(BadPixel)` with an overflow bound), excluding the vector
object, capacity and enclosing list. Use the actual pinned element type, not
a field-width sum, packing choice or wire-size assertion. Either endpoint
needing a serialized protocol or other coordinate convention needs separate
authority and qualification. Source reason `unknown` maps exactly to MEL
`Unknown`; reject all other reason values (the pin defines none).

The provider advertises only admitted lists. On registration, copy the
immutable retained payload to a call-owned snapshot before installing the
slot; install at most one callback, reserve under the operation lock, dispatch
inline outside it even before enable, and follow the existing exception and
retirement policy. There is no replay on enable/disable and no periodic work.
A consumer needing the payload after return must copy it. An old reservation
cannot dispatch on a new attachment. Neither metadata success nor rejection
starts a receiver, changes configuration or releases application buffers.

## Completeness decision

`BadPixelList` remains **PARTIAL**. Nonempty delivery is reachable and tested
through a reusable source, but mutable legacy and offset rasters have no
nonempty path, and upstream has not established indexing conventions across
those profiles. This is not a general implementation of the required operation.
The lifecycle-only changes do not promote any unsupported rows. The denominator
and both completeness metrics are unchanged.