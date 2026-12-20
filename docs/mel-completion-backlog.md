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

Three missing declarations. Decide upstream level/report semantics and whether
provider-side counters suffice; then own lifecycle and accepted report types in
the provider, with honest no-source rejection. Independent of Track and camera
work if a generic report contract can be established. Acceptance: measured,
repeatable SDK-free data and typed error/registration tests, no SDK values or
reserved enum reuse, and conditional advertisement only.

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
The [R1 ledger](tasks/GIGE-MEL-INTEGRATE-001-R1-validation.md#integrated-qualification-ledger)
preserves the original isolation failures and records their passing replacements.
Source-level backend embedding remains supported. No stable ABI, physical-camera
qualification, production Image delivery or MEL completeness increase is claimed.

## C — Reference camera (high)

### GIGE-MEL-REF-TIME — Reference integration-start mapping and factory delivery

**Top physical task.** First obtain authoritative event/domain/epoch facts for
purchased Cognex CIC-5000R / firmware V3.7-1 with selected Aravis 0.8.36, and
verify wrap/reset, monotonicity, invalidation and exposure timing independently.
Where available, use documented evidence plus an authorized reference/timing
measurement. Only then qualify normal installed exported factory Image delivery,
held buffers, stop/restart and fault retirement on the physical camera without
the qualification clock or module. Independent of A/B; requires access,
authorization and evidence of the timestamp source. Acceptance: exact build,
firmware, SDK and setup identities and reproducible thread/buffer/time results;
if time provenance cannot be proven, remain fail-closed and report the blocker.

## D — Integrator documentation (high)

### GIGE-MEL-DOC-INTEGRATOR — Configuration-to-adapter guide

**Top documentation task.** Start independently from the existing guides;
installed external-profile build instructions depend on INTEGRATE-001. Show
default camera configuration, a matched external profile, advanced backend
embedding, and correct unsupported/physical-qualification expectations.
Acceptance: clean-prefix SDK-free example and relocated package builds in CI,
with explicit notes for any controlled/native portions. No instructions depend
on detector-private materials or provider-private headers for the public path.

## E — QA maintenance

### GIGE-MEL-QA-LIFETIME — Focused manager and Buffer assertions

Independent SDK-free coverage for manager-first/final close ordering, Buffer
destruction with service-owned allocation, exact capacity and positive distinct
unbound flag append. Acceptance: direct assertions distinguish wrapper and
allocation lifetimes, track backend close exactly once, and detect early free,
incorrect capacity or flag loss. Keep all existing assertions/sanitizers; do not
launch repeated large campaigns absent an implementation or integration gap.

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