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

Path B in the [Health design](tasks/GIGE-MEL-SURFACE-HEALTH-design.md) corrects
lifecycle-first unsupported registration and timing-in-progress readiness.
No classification changes. Remaining work: resolve missing discrete/security
enumerators or obtain explicit deployment disposition; until then both are
required-unfulfilled and unadvertised. Agree identity, freshness, bounded
retirement and unavailable/stale/failure representation for a read-only
diagnostic source before implementing it. Hardware BIT catalogue, commands and
genuine events need separate contracts and authorized SDK/device qualification.

### GIGE-MEL-SURFACE-NAV — Navigation receipt complete for sink-free fixed Images

Generic [receipt and response](navigation-reception.md) now work per logical
Image attachment, independent of receiver sharing. The receipt callback is
implemented generically; the required send remains partial. The device-wide
sink cannot target fixed products. Remaining work: independently establish a
product-aware source contract before forwarding, qualify real protocol and
acceptance, and separately establish any navigation-to-frame association.

### GIGE-MEL-SURFACE-OPTICS — Source-backed geometry and metadata

[Path A](tasks/GIGE-MEL-SURFACE-OPTICS-design.md) adds static source-backed
defect lists for fixed zero-offset products without mutable timing. Legacy
known-empty is unchanged; absent or invalid calibration is not known empty.
Nonempty legacy/offset support, ODM, Quaternion, Image and Stack LOS3D, NUC
and C2 calibration remain open pending the source/authority requirements in
the audit. Fixture qualification is not physical calibration or pointing.

### GIGE-MEL-SURFACE-MISSION — Track and Stack scope and attachment

**Audited; Path C for Track.** Track's seven declarations remain unimplemented.
The [pinned design audit](tasks/GIGE-MEL-SURFACE-MISSION-design.md) records the
contradictory `SystemTrackDataResponse` annotation/prose, unresolved pointing
and candidate routing, and the minimum authority/source facts before proposing
an optional companion. Stack remains source-gated; unsupported LOS3D
registration now rejects invalid lifecycle contexts first. See the
[validation record](tasks/GIGE-MEL-SURFACE-MISSION-validation.md) for the
no-source, metadata and retirement regressions. No completeness increase.
Track and physical TSI work require a qualified source and target Skill workflow.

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

**Local rejection contract complete; positive behavior source-blocked.** The
[design audit](tasks/GIGE-MEL-SURFACE-OPTIONAL-design.md) gives the C2
calibration/protection and Image candidate-object/NUC registrations the same
lifecycle-first rejection as Health and optics, and removes the unconditional
macro. The unsupported C2 commands keep their typed rejection and correlated
status. See the [validation record](tasks/GIGE-MEL-SURFACE-OPTIONAL-validation.md).
No row is promoted.

Maintain calibration, protection, erase, LF and NUC rejection coverage now.
Positive work is gated on a selected user/device, exact contract, authorization
where needed, and metadata enum resolution where applicable (calibration
configuration/status and NUC have no pinned enumerator); see the
[minimum source facts](tasks/GIGE-MEL-SURFACE-OPTIONAL-design.md#minimum-facts-for-a-future-positive-implementation).
Each source can be its own independent task. Erase/zeroization and protection
need a separately authorized device contract. Acceptance: no retained
unsupported callback, synthetic success, fake health, or state mutation; if
enabled, verify genuine source outcomes/readback and scope qualification to
that device.

### GIGE-MEL-SURFACE-CAMERA-RESP-LIFECYCLE — Image CameraCommandResp lifecycle precedence

**Open; not part of SURFACE-OPTIONAL.** On fixed Image products the
legacy-only `CameraCommandResp` registration returns `NotSupported` before the
lifecycle checks in `register_callback`. Callback reentry, unavailable or
retiring Control and detached handles therefore get `NotSupported` instead of
the `Fail` used by every other unsupported registration
([audit](tasks/GIGE-MEL-SURFACE-OPTIONAL-design.md#remaining-macro-and-unconditional-overloads)).
Acceptance: lifecycle-first `Fail`/`NotSupported` on unsupported fixed products
without retaining the callable. Supported legacy registration (including
duplicate `Fail`) and correlated C2/Image `CameraCommandResp` delivery stay
unchanged. Include a baseline failure, negative controls and no-side-effect
evidence. No classification change is expected.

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
and [validation](tasks/GIGE-MEL-QA-LIFETIME-validation.md); that task did not
change implementation totals.

### GIGE-MEL-QA-ARAVIS-ODD-FRAME — Fake stream rejection reliability

The [R2 investigation](tasks/GIGE-MEL-SURFACE-MISSION-R2-validation.md)
reproduced the `aravis_stream_contract` assertion with **no decoded buffer**
after a successful start, including on pre-mission main under bounded host
load. The test now waits for genuine Fake output before exercising the unchanged
receive budgets and requires a decoded forced-odd frame plus the profile-specific
rejection. Controlled startup delay, missing delivery and odd acceptance
separately validate that boundary. The original [SURFACE-002 finding](tasks/GIGE-MEL-SURFACE-002-validation.md#retained-attempts-and-open-findings)
and R1 failure remain recorded; neither log captured the actual receive result.
The demonstrated fixture-readiness defect is corrected, not attributed to a
production defect or sanitizer finding. No MEL completeness change.

### GIGE-MEL-QA-PASS-REGEX — Exit-status-blind completion markers

**Complete; locally qualified.** [SURFACE-OPTIONAL-R1](tasks/GIGE-MEL-SURFACE-OPTIONAL-R1-validation.md#p2-exit-status-ignored-by-pass_regular_expression)
showed that CTest credits a test whose output matches `PASS_REGULAR_EXPRESSION`
even when the process then exits 1 or 66. That task moved only
`provider_optional_metadata_lifecycle` to the fail-closed
`tests/run_with_marker.cmake` launcher.

This task moves the remaining six registrations to the same launcher:

- `CMakeLists.txt`: `provider_multi_image_timing`,
  `provider_timing_health_observation`, `provider_deployment_image_agreements`
  and `native_deployment_image_agreements` (exit 0 and the exact marker line);
- `cmake/GigeMelGenTLBackend.cmake`: `gentl_backend_example_fixture` (exit 0)
  and `gentl_backend_example_profile_refusal` (exactly exit 3), each with one
  whole stdout line matching the former requirement.

No active `PASS_REGULAR_EXPRESSION` remains. The new SDK-free
`run_with_marker_contract` test covers the launcher and the effective
registrations. The instrumented matrix accepts only the exact wrapped native
form. See the [design](tasks/GIGE-MEL-QA-PASS-REGEX-design.md) and
[validation](tasks/GIGE-MEL-QA-PASS-REGEX-validation.md). No MEL completeness
change.

**R1.** Review of PR #106 found that the contract test's command line could
silently skip requested checks (`--inventory-only` or `--baseline` without
`--build`, ignored options), and that the test's own registration was not
validated. Every mode is now explicit, and an incomplete or incompatible
invocation exits 2 before any work. The CTest form verifies its own exact
registration against the build cache: Python and `-B`, the script, the tools,
the build directory and `TIMEOUT 60`. The design now states the 5 s provider
margin and the 10 s native and GenTL margins. See the
[R1 validation](tasks/GIGE-MEL-QA-PASS-REGEX-R1-validation.md). No
registration, production or completeness change.
