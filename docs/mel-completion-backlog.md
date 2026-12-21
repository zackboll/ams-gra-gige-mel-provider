# Prioritized MEL implementation backlog

The [dashboard](mel-completeness.md) and [joined inventory](traceability/README.md#implementation-completeness-overlay)
give the exact row assignments. "Independent" means reviewable as a standalone
change against main; a semantic or hardware gate still applies where stated.

## A — Surface completion (highest)

### GIGE-MEL-SURFACE-002 — Non-frame buffer contract

Local provider behavior is implemented and covered by the
[buffer contract and validation](tasks/GIGE-MEL-SURFACE-002-design.md).
Image/Stack Host behavior is unchanged. C2, Health and Scheduling reject
without touching the buffer. Both operation rows remain partial pending the
authority follow-up below; no camera integration work is needed for rejection.

### GIGE-MEL-SURFACE-BUFFER-AUTHORITY — Inherited scope and memory types

Confirm with upstream/profile owner how the required image-stream wording
applies to non-frame families and whether any deployment requires GPU/RDMA or
other external memory. Retain the local contract without claiming upstream
conformance. Do not add non-frame registration without a defined delivery/use
and ownership model, or broaden memory support without a separately qualified
lifetime and representation contract. Reuse the local rejection for future
non-frame Track/Instrumentation façades; no current attachment is implied.

### GIGE-MEL-SURFACE-003 — Correlated configuration responses

**Implemented.** Both CameraCommand overloads and ConfigSet reserve applicable
subscribed responses before allowing detach, preserving typed errors, actual
readback, and the separate BIT publication policy. See the
[contract](configuration.md#configuration-response-ordering) and
[design and ordering regression](tasks/GIGE-MEL-SURFACE-003-design.md).

### GIGE-MEL-SURFACE-004 — Scheduling admission, unsupported and retirement

**Local provider contract implemented.** See the [admission and retirement
matrix](tasks/GIGE-MEL-SURFACE-004-design.md) and [validation](tasks/GIGE-MEL-SURFACE-004-validation.md).
Live unsupported requests do not touch the source; closed or reentrant calls
reject first. Current abort, immediate replacement, TaskSched ownership and
admission ack are unchanged. No new positive task or metadata capability.

### GIGE-MEL-SURFACE-TASK-AUTHORITY — Scheduling profile and source contracts

Resolve class/member applicability (including the `TaskSched` enum comment),
whether capability absence for a track list should use `TrackListResponse::Rejected`
or a Common MEL error, and the authoritative stare `Task` mapping. Define track
list expiration, real schedule/report correlation, event clocks and identifiers,
measured scan data and device-specific capabilities before advertising them.
Do not infer targeted abort IDs, invent execution events, or deploy positive
behavior without a qualified source.

### GIGE-MEL-SURFACE-HEALTH — Required Health/BIT disposition and real sources

Separate wire-independent status/diagnostic mapping from source integration.
Resolve missing discrete/security enumerators or obtain an explicit deployment
disposition; keep required-unfulfilled and unadvertised until then. Define
hardware BIT catalogue, state, fault and genuine event inputs while preserving
software reports. Independent for semantic/evidence work; implementation of
positive device delivery depends on approved inputs. Acceptance: distinguish
unknown, observed and unsupported, test correlation, replay, no-I/O rejection,
coherent snapshots and retirement; qualify actual hardware results only with an
authorized source and a pinned camera/SDK.

### GIGE-MEL-SURFACE-NAV — Navigation receipt and association

Cover Image navigation send and response; define fixed-product/session
association and the contract for receipt vs forwarding vs physical processing.
Independent for SDK-free receipt work once the target association is agreed;
external protocol/ack requires an integration source. Acceptance: tests for
finite values, time ordering, session reset, sibling association, typed sink
failure and no fabricated sensor state or frame time.

### GIGE-MEL-SURFACE-OPTICS — Source-backed geometry and metadata

Cover Image defect/ODM/LOS, Stack LOS3D and associated geometry; keep disabled
registrations as stubs until provenance exists. Independent fixture work once
units/coordinates, installation, state and timestamp association are specified;
actual calibration/LOS depends on an external source. Acceptance: source-gated
discovery, correct exact values and absence handling, rejection/retirement tests;
only claim physical camera optics/pointing after calibration evidence.

### GIGE-MEL-SURFACE-MISSION — Track and Stack scope and attachment

Decide the required Stack/no-source boundary and generic mission attachment
semantics. Track's seven declarations remain missing; start with a separate
scope/closure review, then a Track façade with real no-source behavior and
callbacks only for a defined source. Preserve source-formed Stack delivery;
exercise Stack metadata and source-gated attachment separately from Track. Can
proceed independently of physical qualification for semantics and recording
tests; valid Track/TSI behavior depends on source and target Skill workflow.
Acceptance: no false channel advertisement, owned source retirement, correct
candidate routing and correlation; no invented tracker, stack or pointing data.

### GIGE-MEL-SURFACE-INSTR — Instrumentation scope and minimum implementation

**Audited; Path C.** The [pinned contract audit](tasks/GIGE-MEL-SURFACE-INSTR-design.md)
found a typed report with no measurement payload or defined access to recorded
data. The three operations remain unimplemented. Discovery and attachment
stay unavailable; the [no-source regression](tasks/GIGE-MEL-SURFACE-INSTR-validation.md)
checks this without counting an inaccessible stub.

Next obtain one authoritative Normal command/response/callback example: what
is recorded, how the consumer obtains or interprets it, and when delivery
occurs. Then resolve recording lifetime, report field meanings and source
admission before adding a reusable channel. This is independent of Track and
REF-TIME; a detector source alone does not establish the MEL semantics.

### GIGE-MEL-SURFACE-OPTIONAL — Keep optional rejections correct

Maintain calibration, protection, erase, LF and NUC rejection coverage now.
Positive work gated on a selected user/device, exact contract, authorization
where needed, and metadata enum resolution where applicable. Each source can
be its own independent task. Acceptance: no retained unsupported callback,
synthetic success, fake health, or state mutation; if enabled, verify genuine
source outcomes/readback and scope qualification to that device.

## B — External integration (highest)

### GIGE-MEL-INTEGRATE-001 — Installed profile authoring contract

**Complete (local integrated qualification).** The matched-C++ GenICam profile
SPI, reusable monochrome policy and standalone example build from the relocated
SDK-free development package without provider sources. Explicit selection through
the ordinary native factory, configuration/readback, identity mismatch and
retirement are covered by the [validation record](tasks/GIGE-MEL-INTEGRATE-001-validation.md).
The [R3 integrated ledger](tasks/GIGE-MEL-INTEGRATE-001-R3-validation.md#integrated-qualification-ledger)
records the R1 package isolation and R2/R3 compiled archive controls, including
retained failures and their qualified replacements.
Source-level backend embedding remains supported. No stable ABI, physical-camera
qualification, production Image delivery or MEL completeness increase is claimed.

## C — Reference camera (high)

### GIGE-MEL-REF-TIME — Reference integration-start mapping and factory delivery

**`TIMESTAMP_PROVENANCE_BLOCKED` — top physical task remains open.** The
[design and bounded observation plan](tasks/GIGE-MEL-REF-TIME-design.md) and
[validation record](tasks/GIGE-MEL-REF-TIME-validation.md) establish the offline
boundary for CIC-5000R / V3.7-1 with Aravis 0.8.36. Neither firmware-specific
integration-start semantics nor a trustworthy per-frame SDK timestamp path
is established. Production stays fail-closed; `PHYSICAL_QUALIFICATION_PENDING`.
Obtain model/firmware-specific event, frame association and clock lifecycle facts,
and independent reference measurements if needed and authorized. Verify the
actual timestamp path and reset/wrap/invalidation before implementing a mapping.
Only then qualify installed ordinary-factory delivery, held buffers,
stop/restart and retirement on the physical camera without test-generated time.

## D — Integrator documentation (high)

### GIGE-MEL-DOC-INTEGRATOR — Configuration-to-adapter guide

**Complete (local acceptance).** The [external integration guide](installed-profile-authoring.md) covers
configuration-only binding, matched external profiles and when backend
embedding is necessary. See the [design](tasks/GIGE-MEL-DOC-INTEGRATOR-design.md)
and [validation](tasks/GIGE-MEL-DOC-INTEGRATOR-validation.md) for acceptance and
scope. This does not address production time mapping or physical qualification.

## E — QA maintenance

### GIGE-MEL-QA-LIFETIME — Focused manager and Buffer assertions

**Complete (focused SDK-free qualification).** Direct tests distinguish Manager
and Control retirement, final device close, Buffer wrapper destruction and
consumer allocation retirement. They cover exact capacity, held delivery release
and distinct unbound flag append. No service-owned MEL destination allocation
is supported or introduced. See the [design](tasks/GIGE-MEL-QA-LIFETIME-design.md)
and [validation](tasks/GIGE-MEL-QA-LIFETIME-validation.md); implementation totals
are unchanged. Next planned functional task: GIGE-MEL-SURFACE-NAV.

### GIGE-MEL-QA-ARAVIS-ODD-FRAME — Fake stream rejection reliability

Investigate the unresolved `aravis_stream_contract` line 1316 failure in the
[SURFACE-002 validation record](tasks/GIGE-MEL-SURFACE-002-validation.md#retained-attempts-and-open-findings).
Distinguish Fake frame delivery, the SDK pop/decode outcome and the observed
rejection at the receive deadline. Capture the actual receive result and fixture
progress in a focused comparison before deciding whether a fixture or adapter
change is justified. The passing hosted-equivalent suite does not explain the
original intermittent failure. Keep the assertion and timeout intact until
there is evidence for a correction. This QA task is separate from MEL buffer
scope and does not change any completeness row.