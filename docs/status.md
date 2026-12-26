# Current capability and evidence status

This summary is maintained with the documented source tree; it does not
automatically track later revisions. See the
[Qualification Evidence](qualification-evidence.md) index for historical runs,
the [documentation index](index.md), the detailed
[implementation profile](implementation-profile.md), and the
  [MEL requirements traceability inventory](mel-traceability.md). The
  [completeness dashboard](mel-completeness.md) is the measured operation summary,
  not a device qualification or overall completion percentage.

**Experimental, partial MEL implementation; not full MEL 4.0 conformance or
production camera/timestamp qualification.** Implemented C++ channel classes and
unsupported stubs are not equivalent to functional, advertised capabilities.

## How to read the evidence

- **Implemented:** merged source provides the behavior under its stated admission
  and lifecycle contracts.
- **Evidence:** see the [classification and outcome definitions](qualification-evidence.md#how-to-read-the-index).
  SDK-free, native fixture, simulated network and physical observations are
  separate from production qualification.
- **Unsupported / planned:** unavailable or gated work. No capability may be
  inferred from a class declaration, design record or successful fixture run.

The [bounded auxiliary fixture](tasks/GIGE-MEL-PAYLOAD-001-validation.md) adds
controlled Aravis multipart wire evidence and eBUS attached-memory evidence.
Three logical images can share two Aravis receivers under one MEL Control with
the test clock. Physical payload interpretation, integration time and eBUS
multipart wire admission remain unqualified.

[Prepared receiver coordination](tasks/GIGE-MEL-MSTREAM-005-design.md) also
supports the controlled batch-only Aravis plan: both receivers start before
publication, sequential logical enables do not join natively, and final
logical disable retires the batch. See [loopback and regression evidence](tasks/GIGE-MEL-MSTREAM-005-validation.md).
Independent native retirement and live selection remain required; the scope
does not extend to physical cameras, whole-group native retirement or production
Pleora fixed plans. [Explicit whole-group retirement](tasks/GIGE-MEL-MSTREAM-006-design.md)
is exercised separately by the SDK-free provider fixture. Aravis 0.8.36 refuses
the stopped-only plan: its native finalizer attempts a destination-port write
even when Stop is unconfirmed. See [controlled negative evidence](tasks/GIGE-MEL-MSTREAM-006-validation.md).

[Multi-image timing configuration](tasks/GIGE-MEL-MSTREAM-007-design.md) accepts
a complete per-product rate/exposure snapshot through the standard C2 ConfigSet
for devices whose selected profile explicitly declares timing scopes. Actual
readback is authoritative and reported through Health; partial failures are
retained, invalid readback blocks acquisition, and each new run freezes the
actual timing. Evidence is an SDK-free recording (mixed device/transport/product
scopes) and one controlled Aravis wire profile with device-wide timing. No
physical camera, production profile or Pleora fixed-plan timing is qualified.

The optional external dual-spectrum detector is **not supported**. Its
[profile evidence audit](tasks/GIGE-MEL-PROFILE-001-design.md) is
`BLOCKED_SENSOR_INTERFACE_EVIDENCE`; the controlled auxiliary fixture does not
identify the detector or establish its payload, sequencing or timing contract.
The public roadmap does not depend on this integration or auxiliary raw pixels.

[Native deployment](native-deployment.md) explicitly installs a separate factory
DSO and optional independently built Cognex profile. Named v2 selection supports
the configured module only for a compatible compiled adapter. This is offline
deployment evidence, not a change to physical support or MEL capabilities.
Merged [DEPLOY-005/R1](tasks/GIGE-MEL-DEPLOY-005-R1-validation.md#corrected-source-qualification)
separately verifies plain and multipart Image delivery through the uninstalled
controlled Aravis factory with test-generated integration-start time. The
production factory still fails closed without qualified integration-start time.

## Backend and camera-profile matrix

| Backend / profile | Implemented path and availability | Evidence and important limits |
| --- | --- | --- |
| Synthetic / default | SDK-free default; legacy `synthetic` and configured names via `getAPI_Manager`; deterministic Mono8. Explicit SDK-free fixtures also support Mono12, Mono16 and agreed Float32 with registered-host-buffer MEL delivery. | [SDK-free provider evidence](qualification-evidence.md#sdk-free-provider-and-profiles). Virtual integration-start clock and virtual optics only; no hardware/UTC claim. |
| Aravis / `mono_free_running_v1` | Default-OFF, internal/uninstalled Aravis **0.8.36** adapter: discovery, exact open, configuration/readback, bounded source acquisition, leases and terminal control-loss handling. Compiled catalog and opt-in native factory only. | [Fake and loopback](qualification-evidence.md#aravis-fake-and-simulated-gige) plus [physical Cognex observations](qualification-evidence.md#cognex-cic-5000r-physical-observations). Production `FrameTimestamp{}` is invalid; positive MEL pixels use a test-only virtual clock. |
| Pleora / `mono_free_running_v1` | Default-OFF, internal/uninstalled eBUS **Pv 6.5.3.7155** adapter with GenApi 3.4.1 runtime / 3.4.1.1 headers: exact MAC open, shared feature policy, bounded native reception and host-copy leases. Compiled catalog and opt-in native factory only. | [Native fixtures and watermarked evaluation](qualification-evidence.md#pleora-ebus). Default policy does not enable evaluation. SDK entitlement/production licensing unresolved; invalid timestamps preclude production MEL delivery. |
| Aravis or Pleora / `cognex_cic_5000r_v1` | Independently built matched-C++ module; exact COGNEX/CIC-5000R/V3.7-1 identity; Mono8 and conservative **1/2/4/5/8/10 Hz** admission | [Module guide](../camera_profiles/cognex_cic_5000r/README.md), [QE-COGNEX-MODULE](qualification-evidence.md#sdk-free-provider-and-profiles). Earlier physical observations informed policy; no physical qualification of the module, Mono12 or clocks. |
| GenTL / injected existing profiles | Default-OFF, internal/uninstalled **read-only** backend foundation using EMVA GenTL 1.6 and Aravis 0.8.36 GenApi. Enumerate, exact open/close, profile admission and readback; no `apply`, streaming or catalog registration | [QE-GENTL-BACKEND](qualification-evidence.md#gentl-producers-and-consumer) is controlled simulated-register fixture evidence only. Reuse of the Cognex module does not change its Aravis/Pleora compatibility metadata. |

The [explicit two-stream synthetic fixture](tasks/GIGE-MEL-MSTREAM-002-design.md)
has one device acquisition owner and independently received Mono8 and Mono12
products with fixed geometry and rates, each exposed as a standard MEL Image
channel under one Control. The test-only recording adds two products on one
transport. Neither changes factory selection or qualifies native SDK multi-stream
reception, auxiliary payload interpretation or physical optics/timestamps.

The [controlled Aravis multi-stream path](tasks/GIGE-MEL-MSTREAM-003-design.md)
uses two actual GVSP receivers on one simulated GigE device. Its live-join
profile also supports sequential MEL Image enable with the fixture clock; it
does not change supported hardware profiles or authorize a production timestamp.

The [Pleora multi-stream evidence](tasks/GIGE-MEL-MSTREAM-004-validation.md)
is limited to controlled lifecycle operations and real SDK-allocated pixel
buffers. The Pleora production factory still refuses fixed native plans; no
native eBUS multi-stream reception or live receiver retirement is advertised.

The [reusable monochrome defaults](camera-profile-authoring.md#reusing-the-monochrome-defaults)
are available via the [matched installed profile SPI](installed-profile-authoring.md).
Cognex inherits capabilities and actual readback
while retaining model-specific admission. [QE-SDKFREE-PROFILE-POLICY](qualification-evidence.md#sdk-free-provider-and-profiles)
records the audited source and the new SDK-free C2 distinction: the same 6 Hz
command is accepted by the default profile and rejected by Cognex without a
native write; a Cognex 5 Hz command recovers from a fixture's actual 16 Hz.
No provider or adapter capability, hardware support matrix, or deployment gate
changed.

The internal catalog's canonical default profile is `mono_free_running_v1`;
`aravis-mono8-free-running-v1` remains a historical diagnostic identifier.
Synthetic uses its own fixed policy, not an arbitrary loaded camera profile.
The alternate rate-limited example/test profile demonstrates independent policy
and lifetime behavior; it is not a supported physical-camera profile.

### Physical evidence is deliberately narrower than production support

The [Cognex record](cognex-cic-5000r.md) identifies serial 21874533, firmware
`106349-08;U;CIC-5000R;V3.7-1;0`, and full-frame 2592×1944 Mono8 observations.
Aravis 0.8.36 sustained 2, 5 and 10 Hz on the observed 1 Gb/s link; heavy-load
loss was also observed. The power-on rate-control-disabled configuration is
unsupported, and 14 Hz is not exactly representable under the integer-Hz
contract. Pleora's [R1 watermarked hardware evaluation](pleora-integration.md#r1-watermarked-hardware-qualification-2026-11-12)
has its own limited scope, not a paired benchmark or licensed production result.
Neither record qualifies integration-start timestamps, optics/calibration,
UTC/PTP, navigation, production reliability or full MEL conformance.

## MEL behavior summary

| Surface | Current implemented behavior | Boundary / evidence |
| --- | --- | --- |
| Loading and buffers | Exact upstream manager/control/buffer factories; independent sessions; copy-first registered host memory and explicit consumer release | [Named deployment](deployment-configuration.md) and legacy `synthetic`; unknown names return null. Held bytes survive stop/close until release. Native installation is DEPLOY-002; [schema v3](deployment-configuration.md#schema-version-3) Float32 agreements are DEPLOY-003. |
| Control discovery | Publishes only a complete snapshot. If discovery construction fails, the prior snapshot is unchanged and retry can use the already initialized device. | [SDK-free discovery regression](qualification-evidence.md#sdk-free-provider-and-profiles); no change in channel availability or hardware qualification. Do not race reads with initialization. |
| Image | Mono8, little-endian unpacked Mono12/Mono16, and explicitly agreed Float32; camera command/readback and bounded publication | Representation is per logical product, not a CameraCommand format switch. Native Float32 evidence is limited to simulated Aravis GVSP and controlled eBUS memory; GenTL is read-only. Deployment v3 supplies agreements to both factories; native factory evidence is controlled-fixture admission only. [Image representation and deployment agreement](pixel-representation.md). |
| Image FOV | Product-aware profile optics takes precedence; explicit model absence permits configured pitch. Legacy-only and no-source behavior are unchanged. Values freeze per Image enable generation. | [Virtual callback and forwarding evidence](tasks/GIGE-MEL-FOV-002-validation.md) in SDK-free and controlled Aravis/Pleora fixtures. No physical calibration, pointing, time, or navigation association claim. |
| C2 | CameraCommand, complete ConfigSet v1, communications and bounded BIT/ModeCmd subsets | [Configuration](configuration.md), [BIT](software-bit.md), [ModeCmd subset](mode-command.md). Not full operational C2/tasking. |
| Health | Software MFA_Status, MFA_StatusDetailed, BIT_Status and SubsystemStatusResp | Observed provider-software state, not camera health or hardware BIT. [Health](health-status.md), [subsystem profile](subsystem-status.md). |
| BadPixelList | Legacy explicit known-empty evidence and SDK-free static nonempty/known-empty delivery on eligible fixed products | No qualified physical defect-map source, correction or calibration. [Profile](implementation-profile.md#fixed-product-static-defect-lists). |
| Navigation | Structural validation and acknowledgement on legacy and sink-free fixed Image attachments; optional typed device-wide sink on legacy Image only. | No ambiguous fixed-product forwarding, production transport, detector processing, frame association or navigation-quality claim. [Reception](navigation-reception.md), [forwarding](navigation-backend-forwarding.md). |
| Image LOS | Conditional Euler/Report support from a validated optional source, declared before discovery | Only an explicitly selected SDK-free recording fixture supplies qualified observations. Default synthetic and production adapters remain unsupported/unadvertised; no inferred pointing or physical time alignment. [LOS contract](image-los-metadata.md). |
| StackedImage | Conditional delivery of source-provided, pre-formed contiguous Mono8 volumes; explicit release and acquisition exclusion | Recording fixture only, not ordinary-frame concatenation. Default synthetic/production adapters unsupported/unadvertised; no sensor TSI/time qualification. [Stack contract](stacked-image-provider.md), [fixture validation](tasks/GIGE-MEL-044-validation.md). |
| Scheduling | Virtual stare admission, current abort and correlated admission acknowledgements | [Recording fixture only](task-scheduling-provider.md); no physical tasking or MEL completion reports. |

### Unsupported and planned work

- Track, Instrumentation and the alternate direct-channel
  factory/registry path are unimplemented.
- Calibration, protection, erase and tracking commands remain unsupported.
  Five unsupported C2 commands also issue correlated rejected CommandStatus;
  rejection reporting does not advertise support. Calibration, protection,
  candidate-object and NUC metadata registrations reject lifecycle first
  ([SURFACE-OPTIONAL](tasks/GIGE-MEL-SURFACE-OPTIONAL-design.md)).
- Health DiscreteStatus and MFA_SecurityAuditRecord remain unsupported and
  unadvertised, with pinned-enum/event-source blockers recorded in the
  [Health gap classification](tasks/GIGE-MEL-041-design.md).
- Hardware integration-start time mapping, physical Mono12/Mono16 qualification,
  licensed production Pleora use and GenTL streaming/selection remain gates,
  not delivered capabilities. Direct registered-storage acquisition and a stable
  cross-toolchain backend/profile ABI are not implemented.
- The [controlled GVCP](controlled-gvcp-transport.md) and
  [single-owner](gvcp-single-owner.md) work is loopback-only experimentation,
  not production SDK ownership integration or navigation transport. The internal
  [register/memory service](device-register-transport.md) adds no MEL capability
  and does not extend profile module v1.
- GenTL probe/supervisor/wire tooling adds no camera capability. In the merged
  [GENTL-003 results](tasks/GIGE-MEL-GENTL-003-validation.md), Balluff 3.7.2
  initializes then crashes during isolated interface update. Euresys 26.10 was
  unavailable at that time; the later [GENTL-003B record](tasks/GIGE-MEL-GENTL-003B-validation.md)
  reports successful native initialization but no exposed interface in the
  isolated loopback topology, so no device was opened. The
  [GENTL-003A wire harness](tasks/GIGE-MEL-GENTL-003A-validation.md) self-tests
  are not real-producer passes. Neither producer's read-only camera behavior is
  qualified by these records.

For method-by-method required/conditional/optional distinctions, use
[Requirements Traceability](mel-traceability.md). The
[roadmap](mel-surface-roadmap.md) preserves sequencing and milestone history.
Historical test conclusions remain in their original records.