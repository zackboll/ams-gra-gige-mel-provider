# GIGE-MEL-SURFACE-OPTIONAL — Optional-operation rejection contracts

**Disposition.** Six metadata registrations had no lifecycle check: three on C2
(calibration and protection) and three on Image (candidate objects and NUC
temperature). They now use the same lifecycle-first rejection already
qualified for Health, Image optics and Stack LOS3D. The five unsupported C2
commands keep their GIGE-MEL-042 typed rejection unchanged. No calibration,
protection, erase, zeroization, NUC, LF status or candidate detection is
implemented, simulated or advertised, and the public interface is unchanged.

## Baseline and authority

Refreshed `origin/main` is the PR #104 merge
`452075e33399ff80089dcd83515b2d09d35363a9`, tree
`d8a0fd39a1e32fb85dfddce9288dc72f7c01a22f`. IR MEL is pinned at
`8d9224519f12b44e0b28815755c56a32a28d24a0` and Common MEL at
`f6908437d8fd2f7fb69896f9eb9cfd272d10c439` (see the
[manifest](../../third_party/manifest.json)). The authority for each row is the
pinned declaration in
[`C2Channel.h`](../../third_party/ir-mel/include/irmel/library/c2/C2Channel.h),
[`ImageChannel.h`](../../third_party/ir-mel/include/irmel/library/image/ImageChannel.h),
[`HealthStatusChannel.h`](../../third_party/ir-mel/include/irmel/library/health-status/HealthStatusChannel.h),
[`ChannelMetadataCapabilityType.h`](../../third_party/ir-mel/include/irmel/library/irmel-types/ChannelMetadataCapabilityType.h)
and the payload headers named below. Every registration comment says
`NotSupported` if not implemented, `Success` on registration and `Fail` for a
duplicate. The comments do not say how invalid lifecycle contexts rank
against capability absence. This provider ranks lifecycle first:
[Health](GIGE-MEL-SURFACE-HEALTH-design.md#unsupported-registration-precedence),
[Stack LOS3D](GIGE-MEL-SURFACE-MISSION-design.md) and
[Image optics](GIGE-MEL-SURFACE-OPTICS-design.md) already apply that policy.

Measured baseline (`scripts/check_mel_completeness.py`): 94 applicable, 32
generic, 8 delegated, 18 partial, 26 stubbed, 10 unimplemented; functional
40/94 (42.6%), surface 66/94 (70.2%). This matches the expected figures, so no
reconciliation was needed.

## Remaining macro and unconditional overloads

`GIGE_UNSUPPORTED_CALLBACK` expanded to an unconditional `NotSupported` body.
Refreshed main had exactly six uses (three C2, three Image) and none elsewhere
in `src`, `include`, `tests` or `examples`. No other deliberately unsupported
overload returns `NotSupported` before checking lifecycle. The remaining
`NotSupported` sites either gate a capability after the lifecycle checks
(BadPixelList, LOS, NavigationReportResp, frame buffers on non-frame channels,
Scheduling) or are unrelated value paths (`Control::init` aperture ID, Stack
listener result, Host buffer flags). The one exception is the legacy-only Image
`CameraCommandResp` registration. On fixed products, its `NotSupported` precedes
the lifecycle checks in `register_callback`. It is a partially supported,
capability-gated operation, not a deliberate stub, so it is outside this task
and left unchanged.

That ordering is a real, **unresolved** consistency issue. It is recorded as
the follow-up `GIGE-MEL-SURFACE-CAMERA-RESP-LIFECYCLE` in the
[backlog](../mel-completion-backlog.md)
and is not one of the six corrected registrations. The follow-up must make
unsupported fixed Image products reject reentry, unavailable Control and detach
with `Fail` before `NotSupported`. It must preserve the supported legacy
`CameraCommandResp` slot registration and its correlated C2/Image response
delivery.

## Declaration-level audit

"Enum" is the exact `ChannelMetadataCapabilityType` enumerator; "none" means
the pin has none and none is invented. "Before" is merged main and "after" is
this change. Test files are under `tests/`.

| Channel / exact operation | Annotation | Enum | Before | After; lifecycle and reentry | Evidence | Missing source or authority | Disposition |
| --- | --- | --- | --- | --- | --- | --- | --- |
| C2 `RequestFor<CalibrationConfiguration> send(CalibrationConfigurationCmd)` | `@Optional` (prose says "must be provided") | n/a (command) | `reject_unsupported`: ready `Unsupported`, one correlated `Rejected`/`CapabilityUnavailable` status | Unchanged. Reentry, closing Control and detach give `InvalidState` with no status | `provider_c2_unsupported_tests.inc`, `provider_status_admission`, `native_loader_c2_unsupported` | Calibration catalogue (Common `vector<SubsystemCalibration>`), subsystem/interface identities, discovery authority | Preserve; STUBBED |
| C2 `RequestFor<CalibrationStatus> send(CalibrationStatusCmd)` | `@Optional` | n/a | Same | Unchanged | Same | Active calibration IDs; completed results with time, result and failure provenance | Preserve; STUBBED |
| C2 `RequestFor<CameraProtectCmdResp> send(CameraProtectCmd)` | `@RequiredIfCameraProtect` | n/a | Same | Unchanged | Same | Device self-protection semantics, `responseTime` meaning, genuine `CmdResp` outcome and readback | Preserve; condition not met |
| C2 `RequestFor<EraseCommandType> send(EraseCommand)` | `@Optional` | n/a | Same; no erase | Unchanged | Same | Separately authorized device-specific Zeroize/CDE/Disable contract, target and confirmation | Preserve; outside scope |
| C2 `RequestFor<CommandStatus> send(SystemTrackDataResponse)` | `@Optional` | n/a | Same (SURFACE-MISSION) | Unchanged | Same | Track semantics (SURFACE-MISSION) | Preserve SURFACE-MISSION disposition |
| C2 `registerMetadataCallback(…CalibrationConfiguration…)` | `@Optional` | none | Macro: `NotSupported` in every context | `reject_unadvertised_metadata` | `provider_optional_metadata_lifecycle` | As for the command, plus a pinned enumerator | **Corrected**; STUBBED |
| C2 `registerMetadataCallback(…CameraProtectCmdResp…)` | `@RequiredIfCameraProtect` | `CameraProtectCmdResp` | Macro | `reject_unadvertised_metadata`; not advertised | Same | Genuine protection response | **Corrected**; STUBBED |
| C2 `registerMetadataCallback(…CalibrationStatus…)` | `@Optional` | none | Macro | `reject_unadvertised_metadata` | Same | As for the command, plus a pinned enumerator | **Corrected**; STUBBED |
| Image `registerMetadataCallback(…CandidateObjectMessage…)` | `@RequiredIfDetectCandidateObjects` | `CandidateObjectMessage` | Macro | `reject_unadvertised_metadata`; not advertised | Same (first direct test) | Detector detections: header TOV (UTC ns), CFAR, hot regions, inertial state, up to 900 objects, Image versus Track routing | **Corrected**; STUBBED |
| Image `registerMetadataCallback(…CandidateObjectPreProcMessage…)` | `@Optional` | `CandidateObjectPreProcMessage` | Macro | `reject_unadvertised_metadata`; not advertised | Same (first direct test) | Preprocessing product definition and source | **Corrected**; STUBBED |
| Image `registerMetadataCallback(…NUC_TempData…)` | `@Optional` | none | Macro | `reject_unadvertised_metadata` | Same (first direct test) | NUC `TempPoint`s: timestamp, `BandInfo`, pixel value, temperature (units unspecified), point type | **Corrected**; STUBBED |
| Health `registerMetadataCallback(…LFStatus…)` | `@Optional` | `LFStatus` | `unsupported_health_registration` (SURFACE-HEALTH) | Unchanged; verified | `health_unsupported_lifecycle`, `health_unsupported_control_retiring` | Local-function identities, aperture, status/fault producer | Verified; STUBBED |
| Health `registerMetadataCallback(…NUC_TempData…)` | `@Optional` | none | Same | Unchanged; verified | Same | As for Image NUC | Verified; STUBBED |

## Corrected registration contract

`ChannelCore::reject_unadvertised_metadata()` is a private, `const`, non-throwing
helper. It has the same body as the existing Health, Image-optics and Stack
LOS3D helpers:

1. Provider callback or navigation-sink context on this thread, for any runtime: `Fail`.
2. Control cannot be pinned (expired or retiring) or the channel is detached: `Fail`.
3. Otherwise: `NotSupported`.

The by-value callable is never inspected, moved, stored or invoked, so it is
destroyed with the parameter. No callback slot, callback mutex, operation mutex,
admission reservation, backend call, worker, subscription or state change is
involved. Because the operation mutex is not taken, a callback that reenters
while another thread holds that mutex draining it returns `Fail` immediately.
The regression proves this under a gated detach. Manager retirement alone
leaves a Control-owned attachment usable (`NotSupported`). An old detached
handle stays `Fail` and never acts on its replacement, which gets
`NotSupported`. Enable state is not consulted.

The three existing per-family helpers are not refactored onto the new one, to
avoid re-qualifying unrelated rows; their behavior is identical.
`unsupported_callbacks.hpp` and its two includes were removed after
verification that no use remained.

## Preserved C2 command contract

`C2ChannelImpl::reject_unsupported` is unchanged. Live admission returns the typed
`ErrorCode::Unsupported` future, never a default response. With a registered
`CommandStatus` callback, exactly one `Rejected`/`CapabilityUnavailable` status
carries the original command ID. It is reserved under the operation mutex and
dispatched after unlocking. Detach drains a reserved status, and a callback
exception cannot change the typed result or strand the reservation.
Reentry, closing Control and detach before admission return `InvalidState`
with no status and no backend work. A generic rejection status is not a
calibration, protection, erase or track result, and no typed metadata is
fabricated. The existing suite already covers this: correlation, side effects,
reentry and exceptions, concurrency, lifecycle, the supported-command
regression and the native-loader witness. No missing assertion was found, so
those tests are not extended.

## Prohibited positive behavior

This task does not execute or simulate any of the following: calibration,
calibration catalogues or completion, use of `BadPixelList` as calibration,
camera protection, erase or zeroization (or their authorization or confirmation),
LF status, NUC temperatures, candidate detections or preprocessing. It adds no
capability advertisement, enumerator, source SPI, deployment option or timestamp
change, and does not implement Track or Instrumentation.

## Classification vocabulary

1. **Fully implemented:** generic or delegated behavior with genuine results
   (for example, ConfigSet).
2. **Source-gated:** generic provider behavior that is reachable only when a
   qualified source declares it (LOS families, static BadPixelList, Stack,
   tasks).
3. **Intentional, correct rejection:** this task's rows. Truthful
   `NotSupported` or `Unsupported` with lifecycle-first precedence and no
   advertisement. Counted as *surface*, never *functional*. A required or
   conditional obligation can remain unmet.
4. **Unavailable channel or unresolved semantics:** Track and
   Instrumentation have no façade, so no callable operation exists
   (UNIMPLEMENTED).

## Minimum facts for a future positive implementation

An external integrator must supply all of the following before any of these
rows becomes positive. No speculative interface is added now.

| Fact | Calibration (configuration/status) | Camera protection | Erase/zeroize | NUC temperature | Candidate objects / preprocessing | LF status |
| --- | --- | --- | --- | --- | --- | --- |
| Applicability and capability | Which subsystems calibrate in the selected profile | Whether the MFA self-protects | Separately authorized device contract | Whether the MFA performs NUC | Whether the MFA detects (as distinct from Track) | Which local functions exist |
| Exact source identity | Calibration IDs/interfaces, firmware | Device/firmware | Device and target store | Sensor and band | Detector/algorithm version | LF IDs, aperture configuration |
| Payload semantics and units | `SubsystemCalibration` items; result and fail reason | `protectFlag`, `responseTime` | Meaning of each `EraseCommandType` | Temperature units, pixel value, `TempPointType` | Header TOV, CFAR, hot regions, inertial state | `LFStatusEnum`, `FaultEnum` |
| Authorized operations | Who may command calibration | Enable/disable policy | Authorization and confirmation (outside scope) | Read-only | Read-only | Read-only |
| Genuine outcomes and readback | Completed results with time | Actual `CmdResp` after device action | Verified erased state | Measured NUC points | Real detections | Observed state |
| Ownership, timing and retirement | Command correlation and drain | Same | Same | Sampling clock, Image association | Frame/stack association, bounded publication | Freshness and staleness |
| Discovery and advertisement | **No enumerator** for either metadata type; upstream authority needed | `CameraProtectCmdResp` | n/a (command only) | **No enumerator**; upstream authority needed | Existing enumerators | `LFStatus` |

Erase/zeroization and protection stay outside implementation scope until a
separately authorized device-specific contract exists.

## Completeness decision

No classification change. The six corrected registrations, the four
SURFACE-OPTIONAL commands and both verified Health rows remain STUBBED;
`SystemTrackDataResponse` keeps its SURFACE-MISSION entry. Totals are unchanged:
94 applicable, 32 generic, 8 delegated, 18 partial, 26 stubbed, 10
unimplemented; functional 40/94 (42.6%), surface 66/94 (70.2%). The new
regression gives the three Image rows their first direct contract test, so the
dashboard's "no cited contract test" list shrinks from 13 to 10. That is
evidence coverage, not a classification change.
