# MEL implementation completeness

This dashboard measures the reusable **native IR MEL provider surface**, not
full MEL conformance, hardware coverage or project completion. The
[inventory](traceability/README.md#implementation-completeness-overlay) joins
the reviewed declaration census to implementation assessments by stable ID;
the [operation report](mel-traceability-evidence.md) retains sources, signatures,
availability, tests and their limits. See the [backlog](mel-completion-backlog.md)
for follow-ups and the [integration matrix](camera-integration-boundary.md) for
the division of work between library and camera integrator. The
[external integration guide](installed-profile-authoring.md) explains how to
reuse that surface with a specific camera; it does not change any classification.

## Denominator and metrics

Count one row per distinct provider-facing declaration at the pinned revisions:
three native factories; provider object lifetime and operations; and provider
invocation of the two service delivery callbacks. Count a registration and its
required publication together. Inherited `Channel` methods and `using`
re-exposures are counted once. Separately declared overloads (including repeated
signatures on distinct interfaces, e.g. Image and C2 CameraCommand, and distinct
derived destructor declarations) count separately: each interface is independently
callable even when implementation is shared. A method's subcontracts, payload
fields, error paths, number of products, internal sessions, and backend interface
methods do not create extra operations. They are assessed on the parent row.

Include optional and conditional operations on in-scope interfaces, whether or
not the current backend supports them, including Track and Instrumentation as
future source-gated channel families. Do not imply these channels must be
advertised by every device. Exclude the alternate registry/loader architecture,
consumer listener destructors and the Stack inline `onImage` override (not the
Stack delivery path). Report those excluded operations separately from excluded
function-pointer type seams. Common MEL and IR payloads, enums and value accessors
are supporting types, not implemented operations. The Common MEL pin does not
declare a separate provider Admin channel: Admin responsibility here is manager,
Control, identity and the associated common lifecycle and operational state.

**Functional** counts generic plus delegated implementations. **Surface** also
counts deliberate unsupported endpoints, not partial rows. The long-term target
is 100% surface in this scope; functional support varies by profile. A fixture
can prove a reusable mapping without qualifying its physical data source. A stub
with a correct unsupported result can still leave a required upstream obligation
unmet; its count does not certify the overall profile.

## Measured inventory

[SURFACE-OPTICS](tasks/GIGE-MEL-SURFACE-OPTICS-design.md#completeness-decision)
adds nonempty static defect lists for a bounded fixed profile. `BadPixelList`
remains partial: legacy nonempty, offset and mutable profiles are outside that
contract. Lifecycle-first rejection does not promote unsupported operations.

[SURFACE-NAV](tasks/GIGE-MEL-SURFACE-NAV-design.md#completeness-decision) moves
only the Image navigation receipt callback from partial to generic. The send
remains partial: device-wide sinks cannot target fixed products and no physical
source processing or frame association is qualified.

[SURFACE-MISSION](tasks/GIGE-MEL-SURFACE-MISSION-design.md#completeness-decision)
adds evidence for no-source Control admission and the existing Stack LOS3D
rejection. No classifications change: Track remains unimplemented, and the
reachable Stack LOS3D callback registration remains an unsupported stub.

[SURFACE-HEALTH](tasks/GIGE-MEL-SURFACE-HEALTH-design.md#completeness-decision)
strengthens provider-software timing/readiness and unsupported registration
evidence. Health remains 1 generic, 4 partial, 4 stubbed; no row is promoted and
the 94-operation denominator is unchanged.

[SURFACE-OPTIONAL](tasks/GIGE-MEL-SURFACE-OPTIONAL-design.md#completeness-decision)
applies lifecycle-first rejection to the C2 calibration/protection and Image
candidate-object/NUC registrations. All remain stubbed and unadvertised. The
three Image rows gain their first direct contract test, which shortens the
untested list below; totals and both metrics are unchanged.

<!-- BEGIN GENERATED MEL COMPLETENESS -->

| Pinned component | Revision | Tree |
| --- | --- | --- |
| ir-mel | [`8d9224519f12b44e0b28815755c56a32a28d24a0`](https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-ir-mel/tree/8d9224519f12b44e0b28815755c56a32a28d24a0) | `bfc72a6a2e1929db9a90c0af78328085fb0ae3ec` |
| common-mel | [`f6908437d8fd2f7fb69896f9eb9cfd272d10c439`](https://github.com/open-arsenal/ams-gra-hello-world-sk-interfaces-common-mel/tree/f6908437d8fd2f7fb69896f9eb9cfd272d10c439) | `f1f146d79f03a2ca0a59412aaf3d2c6d7dfba40f` |

| Family | Applicable | Generic | Delegated | Partial | Stubbed | Missing | N/A operations | Type seams (excluded) | Direct test evidence (number of applicable rows) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| Alternate factory | 0 | 0 | 0 | 0 | 0 | 0 | 21 | 7 | — |
| Buffer | 10 | 10 | 0 | 0 | 0 | 0 | 0 | 0 | SDK-free 10, controlled 1 |
| C2 | 16 | 2 | 2 | 4 | 8 | 0 | 0 | 0 | SDK-free 16, controlled 2 |
| Channel | 9 | 5 | 2 | 2 | 0 | 0 | 0 | 0 | SDK-free 9, controlled 4 |
| Control | 6 | 4 | 1 | 1 | 0 | 0 | 0 | 0 | SDK-free 6, controlled 4 |
| Factories | 4 | 4 | 0 | 0 | 0 | 0 | 0 | 0 | SDK-free 4, controlled 3 |
| Health | 9 | 1 | 0 | 4 | 4 | 0 | 0 | 0 | SDK-free 9 |
| Image | 15 | 3 | 2 | 4 | 6 | 0 | 1 | 0 | SDK-free 15, controlled 1, physical 1 |
| Instrumentation | 3 | 0 | 0 | 0 | 0 | 3 | 0 | 0 | — |
| Scheduling | 12 | 2 | 0 | 3 | 7 | 0 | 0 | 0 | SDK-free 12 |
| StackedImage | 3 | 1 | 1 | 0 | 1 | 0 | 2 | 0 | SDK-free 3 |
| Track | 7 | 0 | 0 | 0 | 0 | 7 | 0 | 0 | — |
| **Total** | 94 | 32 | 8 | 18 | 26 | 10 | 24 | 7 | SDK-free 84, controlled 15, physical 1 |

- **Functional:** 40/94 = **42.6%**.
- **Surface:** 66/94 = **70.2%**.

Applicable rows with no cited contract test (10):

- `InstrumentationChannel.InstrumentationLevelCmd`
- `InstrumentationChannel.cb-InstrumentationReport`
- `InstrumentationChannel.destroy`
- `TrackChannel.SystemTrackDataResponse`
- `TrackChannel.TrackDataUpdate`
- `TrackChannel.cb-CandidateObjectMessage`
- `TrackChannel.cb-CandidateObjectPreProcMessage`
- `TrackChannel.cb-IRSTTrackReport`
- `TrackChannel.cb-RequestSystemTrackData`
- `TrackChannel.destroy`

Applicable rows with only indirect evidence (0):

<!-- END GENERATED MEL COMPLETENESS -->

All applicable rows are source inspected. Test columns count rows with at
least one cited **direct** positive or negative assertion in that environment;
columns overlap and do not imply exhaustive verification. Historical physical
reference evidence is limited to observed Cognex Mono8 with virtual time. A
separate controlled Aravis factory uses test-generated device-domain time and
exact plain/multipart payload checks. Neither demonstrates production-time
delivery from the reference camera. See the
[evidence index](qualification-evidence.md) and
[DEPLOY-005 R1](tasks/GIGE-MEL-DEPLOY-005-R1-validation.md#corrected-source-qualification).

## Highest-impact findings

- Most reusable lifetime paths already exist. [SURFACE-002](tasks/GIGE-MEL-SURFACE-002-design.md)
  resolves local non-frame return precedence; the two buffer rows remain partial
  pending upstream scope/memory questions. [QA-LIFETIME](tasks/GIGE-MEL-QA-LIFETIME-design.md)
  adds direct wrapper/Manager lifetime, exact capacity and positive flag evidence
  without changing functional or surface classifications. The
  [backlog](mel-completion-backlog.md) also separates controlled factory and
  physical timestamp qualification from those contract fixes.
- The required Health discrete and audit registrations reject truthfully but
  cannot be advertised in the pinned enum. A real audit event source is also
  missing. BIT and subsystem results are software observations only.
- Legacy Image accepts navigation for receipt (and may forward to a sink); fixed
  products lack a defined association. Image LOS/defect reporting requires real
  provenance, and Stack/task support has recording evidence only.
- Track and Instrumentation are absent, not successful stubs. A non-advertised,
  failed attachment is not a substitute for an applicable callable operation.
  The [Instrumentation audit](tasks/GIGE-MEL-SURFACE-INSTR-design.md) resolves
  the current implementation choice, not the missing recording/report contract.
- Upgrade evidence first where test results only cover a rejection, a legacy
  route, or selected timing, optics, payload and retirement paths. See the
  [design record](tasks/GIGE-MEL-SURFACE-001-design.md) for authority questions and
  the unsupported-operation policy.