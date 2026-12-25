# GIGE-MEL-SURFACE-HEALTH — Provider observations and device diagnostic boundary

**Path B.** Correct Health registration precedence and timing-in-progress
readiness reporting. Keep the software BIT and subsystem infrastructure; do not
add a device diagnostic SPI or a new worker. A recording fixture could prove
delivery of invented data, but not that the values mean what an upstream consumer
expects. The current pins do not specify how to merge provider and device health,
represent unavailable/stale/failed observations distinctly, or advertise all
required delivery endpoints. The first future increment should be read-only.

## Authority and declaration audit

Baseline: refreshed `origin/main` at PR #102 merge
`3703419ce265b40018ec0b6b7850660498be12b1`, tree
`60253b87ae0ebd76f8329ee618b64e338e07185c`. IR MEL is pinned at
`8d9224519f12b44e0b28815755c56a32a28d24a0` and Common MEL at
`f6908437d8fd2f7fb69896f9eb9cfd272d10c439`; see the
[manifest](../../third_party/manifest.json). These are the declarations in
[`HealthStatusChannel.h`](../../third_party/ir-mel/include/irmel/library/health-status/HealthStatusChannel.h)
and the three related declarations in
[`C2Channel.h`](../../third_party/ir-mel/include/irmel/library/c2/C2Channel.h)
(blank lines and comments omitted):

```cpp
// HealthStatusChannel, public virtual Channel
~HealthStatusChannel() override = default;
virtual Return registerMetadataCallback(std::function<void(Channel& channel, const LFStatus* const)> callback) = 0;
virtual Return registerMetadataCallback(std::function<void(Channel& channel, const ams::iface::mel::MFA_Status* const)> callback) = 0;
virtual Return registerMetadataCallback(std::function<void(Channel& channel, const ams::iface::mel::BIT_Status* const)> callback) = 0;
virtual Return registerMetadataCallback(std::function<void(Channel& channel, const SubsystemStatusResp* const)> callback) = 0;
virtual Return registerMetadataCallback(std::function<void(Channel& channel, const ams::iface::mel::DiscreteStatus* const)> callback) = 0;
virtual Return registerMetadataCallback(
    std::function<void(Channel& channel, const ams::iface::mel::MFA_SecurityAuditRecord* const)> callback) = 0;
virtual Return registerMetadataCallback(std::function<void(Channel& channel, const ams::iface::mel::MFA_StatusDetailed* const)> callback) = 0;
virtual Return registerMetadataCallback(std::function<void(Channel& channel, const NUC_TempData* const)> callback) = 0;
// C2Channel
virtual ams::iface::mel::RequestFor<Return> send(BIT_Command bit_Command) = 0;
virtual Return registerMetadataCallback(std::function<void(Channel& channel, const ams::iface::mel::BIT_Configuration* const)> callback) = 0;
virtual Return registerMetadataCallback(std::function<void(Channel& channel, const ams::iface::mel::BIT_Status* const)> callback) = 0;
```

| Operation | Obligation / exact metadata enumerator | Current provider behavior | Missing semantics, provenance and integration responsibility |
| --- | --- | --- | --- |
| Health destructor | Required / none | Retires publisher; Control detaches/drains before destruction; generic | No camera dependency or source requirement for this operation. |
| LFStatus | `@RequiredIfLFSupport` / `LFStatus` (unadvertised) | Unsupported; no local functions | Integration must identify the MFA's real local functions and their status/lifetime. This is a legitimately absent conditional capability. |
| MFA_Status | Required / `MFAStatus` | Periodic/prompted provider operational state, software About; partial | Actual device identity, current condition and component inventory, if mapped by an approved deployment contract. |
| BIT_Status (Health) | Required / `BITStatus` | Periodic/prompted current software faults and last completed software test, never initiates; partial | Genuine fault identities, severity, timing, lifetimes and physical BIT results from the device/source. |
| SubsystemStatusResp | Required / `SubsystemStatusResp` | One in-process software CSCI, sequenced, with paired BIT revision; partial | Qualified subsystem identity and actual reachability/condition; not inferred from the software association. |
| DiscreteStatus | Required / **absent** | Unsupported, unadvertised, required but unfulfilled | Agreed unique discrete names/values, validity, source, lifetime and an upstream discovery disposition; no fabricated states. |
| MFA_SecurityAuditRecord | Required / **absent** | Unsupported, unadvertised, required but unfulfilled | Authorized event producer, authentic event/subsystem identity, approved artifacts, event time, outcome/severity and delivery policy. An event stream, not a snapshot or diagnostic-history conversion. |
| MFA_StatusDetailed | Required / `MFAStatusDetailed` | Schema-1 provider diagnostics; partial | Exact source, units, validity and freshness for any device-specific detail; no relabeling provider counters as device facts. |
| NUC_TempData | Optional, intended for NUC-capable MFAs / **absent** | Unsupported, unadvertised; legitimately absent for this profile | Actual NUC calibration/temperature source and independently agreed discovery and measurement contract. |
| C2 BIT_Command | Required / no send enumerator | Software initiation ID 1 only; separate result and correlated terminal command status; partial | Real hardware catalogue and execution/retirement contract below; other requests remain rejected. |
| C2 BIT_Configuration | Required / `BITConfiguration` | Synchronous catalogue replay; partial | No hardware tests in this catalogue; future identities must come from a qualified source. |
| C2 BIT_Status | Required / `BITStatus` | Synchronous registration replay and post-execution publication; partial | No device fault or hardware execution status without a qualified source. |

The pin's `ChannelCapability` bounds metadata to named capability values and
expects `NotSupported` for registration without the corresponding entry. No
reserved or unrelated enum can advertise the three missing types. As in
[GIGE-MEL-041](GIGE-MEL-041-design.md), this does not resolve the two required
obligations. Questions to take upstream (not submitted):

1. How should a consumer discover these required callbacks when no exact
   enumerator exists? Is registration intended to work independently of discovery?
2. Is `NotSupported` the expected deployment disposition for a required callback
   when the MFA has no relevant source?
3. Who produces genuine audit events, what authorizes their disclosure and clock
   provenance, and what are replay, retention and retirement expectations?

### Unsupported registration precedence

IR `Return::NotSupported` denotes an unsupported operation, not a channel
lifecycle status; `NotImplemented` would imply the capability is supported.
The registration comments mention `Fail` for duplicate registration but do not
order invalid invocation contexts. Follow the provider's
[non-frame buffer](GIGE-MEL-SURFACE-002-design.md) and
[Stack LOS3D](GIGE-MEL-SURFACE-MISSION-design.md) policy: provider-wide callback
reentry, unavailable Control, or detach returns `Fail`; otherwise return
`NotSupported` for all four types, with the same result for empty or nonempty
callables and regardless of enable. The local check pins live Control and samples
atomic attachment state. No slot, worker, dispatch, device I/O, operation lock,
configuration/acquisition change, or metadata advertisement is needed. No change
to other channels' unsupported macros.

## State and provenance matrix

All public rows describe the **provider software**. `Standby` is ready to
attempt the enabled operation, `Operate` is logically allowed/owned, `Degraded`
is an observed impediment, and `Unknown` does not claim readiness. These are
local mappings to the existing Common MEL literals, not changes to their enums.
`StateTransitionStatus::NotTransitioning` remains a statement about commanded
MFA state transitions, not about configuration transactions or receivers.

`C` is the committed configuration-valid latch and `F` is the aggregate
acquisition-path failure predicate (owned terminal failure or explicit
unresolved prepared retirement/cleanup fence). For an initialized provider,
current faults are `configuration_invalid` for `!C` and `acquisition_failed`
for `F`; a completion evaluates `C` and `!F`, respectively. Faults can coexist.
The table gives isolated conditions with committed validity unless noted;
invalidity and failure take precedence over a transient phase in the state/mode.

| Captured provider condition | MFA_State / description meaning | Detailed schema 1 | Current faults / completion items | CSCI mode / failure |
| --- | --- | --- | --- | --- |
| Initialized idle, valid configuration | Standby / idle, explicit enable may be attempted | `idle`, valid | None / Pass, Pass | Idle / Available |
| Active Image ownership | Operate / logical ownership | `running`, valid | None / Pass, Pass | Imaging / Available |
| Active source-backed Stack ownership | Operate / same logical ownership, not physical scanning | `running`, valid | None / Pass, Pass | Imaging / Available |
| Virtual task-admission ownership | Operate / virtual task session only | `idle` for **acquisition** | None / Pass, Pass | Operational / Available |
| Invalid/unknown configuration after readback | Degraded / actual configuration not known valid | `configuration_valid=false`; ownership separate | Configuration / Fail, Pass | Unknown / Major |
| Timing apply or readback, previously valid | Unknown / transaction in progress, no current actual timing | `applying`, zero products, no timing values; committed validity unchanged | No new fault; C2 execution serializes behind transaction | Unknown / Available |
| Timing recovery required | Degraded / exact recovery required, including if now applying | Invalid timing or `applying`; recovery flag true, history only when not applying | Configuration / Fail, Pass until exact recovery | Unknown / Major |
| Prepared startup | Unknown / staged group not yet published | `preparing`, no published group | None / Pass, Pass | Unknown / Available |
| Prepared local retirement, no observed fault | Operate / **retiring**, not delivering readiness; local group still owned | `retiring` | None / Pass, Pass | Imaging / Available (ownership classification) |
| Unresolved prepared cleanup | Degraded / fence, retire manager session | `retirement_unresolved`; no local ownership implied | Acquisition path / Pass, Fail | Unknown / Major |
| Terminal acquisition failure | Degraded / explicitly disable and retire acquisition | `faulted` (or `retiring` during cleanup) | Acquisition path / Pass, Fail | Unknown / Major |
| After successful explicit retirement, valid configuration | Standby / idle; history not a new fault | `idle`, history retained | Current fault retires on observation; prior completion unchanged | Idle / Available |
| Unavailable Control or retired attachment | No newly admitted report; admitted callbacks may drain | Not published | No synthetic completion or fault | Not published |

Defensive uninitialized capture is `Unknown` / `Unknown` + `NA`, no software
association (not a normally attachable Health state). `connectionEstablished`
means only the initialized in-process association in every other emitted row.
The separate cumulative delivery count proves prior provider listener admission
(not continuous progress, successful consumer handling, or physical reachability).
Rates cannot be inferred from one sample. Error history is retained even after a
successful recovery. Timing `configuration_valid` remains the last committed
authorization latch, not proof of current readback during `applying`; keeping it
preserves schema-1 consumers and existing fault/BIT revision semantics. No new
diagnostic fields. An expected in-flight transaction is not a failure or recovery
requirement; `Available` is absence of the defined provider fault, not permission
to bypass transaction serialization. Physical reachability, device health, and
hardware BIT are **unknown**, not substitutes for any row of this matrix.

### Software BIT and publication invariants

The exact catalogue, UUID, numeric command ID, validation and replay are in the
[software BIT contract](../software-bit.md). Item 2's stable name is not an
assertion that ownership exists: absence of `F` passes even when idle; an explicit
unresolved cleanup fence fails it even after local receivers have been removed.
Neither item interrogates hardware. Host realtime Unix-epoch nanoseconds are
used for software completion and first-observed faults, never inferred device UTC.
Fault observation persists with its first timestamp until retirement; recurrence
after observed retirement gets a new observation timestamp. Command success
is successful execution of these predicates, not an overall BIT Pass.

`health_snapshot()` captures core state under `state_mutex`; independent atomic
counters are not a transactional tuple. The same sample constructs Status,
Detailed, canonical BIT and the optional paired subsystem payload. A subsystem
subscriber alone still triggers canonical BIT. Commit a new BIT revision only
for a newly completed execution or when the fault observation set changes;
both revision and successfully prepared subsystem sequence wrap modulo 2^32.
BIT preparation error preserves the previous commit and suppresses both BIT and
Subsystem for the sample. Subsystem preparation error preserves the BIT commit,
suppresses only Subsystem and consumes no sequence (source review, not a new
injection seam). Callbacks run outside state and operation locks, in Health order
Status, Detailed, BIT, Subsystem, with per-callback admission and exception
containment. An already captured batch can lag C2; its BIT reference is never
rebased at dispatch. C2 retains synchronous replay and BIT-before-correlated-
CommandStatus behavior, not the configuration-response ordering policy of
[SURFACE-003](GIGE-MEL-SURFACE-003-design.md).

## Future optional diagnostic source (not a public SPI)

Prefer an optional device companion independent of MEL and vendor types. Missing
companion changes nothing. First agree a bounded, typed read-only observation
contract: source and logical device/subsystem identity; observed field and allowed
values/units; `unsupported` vs `unavailable` vs `valid` (including explicit
fault); capture clock/domain, source identity, freshness/expiry and invalidation
across discontinuity or Control generation changes. A source failure or timeout
is not a device fault or a healthy observation. Reject invalid values, stale or
wrong-device data and unknown identity; never silently replace missing readings
with a previous current value. History must be explicitly marked if retained.

Use a bounded, read-only cache read or a separately cancellable producer whose
retirement can be bounded. A blocking SDK call on the Health worker is not a
retirement contract. Provider pins source/device for each admitted observation,
calls outside provider state/operation/dispatch locks, suppresses results from a
retired attachment/generation, and drains/cancels before destruction (including
disable, detach, Control-first and Manager-first). The adapter owns genuine
observations and source lifetime/SDK serialization; provider owns validation,
conversion to pinned values, separate provider/device provenance, publication,
capabilities, correlation and exceptions. Neither source may mask the other's
active fault. No preconstructed MEL reports or provider internals in the adapter
seam. Before publishing, agree faithful unknown/failed/stale representation,
identity scope and severity aggregation, then qualify no-source, valid, missing,
throwing, malformed, stale and retirement cases with a recording fixture and
qualify actual observations independently with the intended SDK/device.

Hardware BIT is a **separate contract**: require a supported catalogue and stable
identities, initiation/cancel acceptance and conflicts, synchronous or asynchronous
execution, active/completed lifetime and replay, actual device result and fault
provenance with qualified timestamps, rules for admission during acquisition or
configuration, bounded cancellation/retirement and explicit unavailable/failed
responses. No commands or successful hardware reports are introduced here.

## Completeness decision

Before and after: **94 applicable; 32 generic, 8 delegated, 18 partial, 26
stubbed, 10 unimplemented**. Functional **40/94 (42.6%)**; surface **66/94
(70.2%)**. Health stays **9: 1 generic, 4 partial, 4 stubbed**. The regression
evidence strengthens existing operations but neither resolves device-source
obligations nor supplies the missing enums. No change for Track (Path C),
Instrumentation (`BLOCKED_PENDING_UPSTREAM_SEMANTICS`) or Cognex
(`TIMESTAMP_PROVENANCE_BLOCKED`). See the [validation record](GIGE-MEL-SURFACE-HEALTH-validation.md).