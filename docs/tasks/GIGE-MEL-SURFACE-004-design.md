# GIGE-MEL-SURFACE-004 — Scheduling admission and retirement

## Baseline and authority

Initial incorporated main: `659a3f22f9e24ea249016b7b246b16ca5c7fa0b1`, tree
`95bbc0059883d2e314ebd3d55062dd06028e1a01` (merge of PR #94). The feature
starts from this merge; the configuration response machinery is not changed.
See the [validation record](GIGE-MEL-SURFACE-004-validation.md) for the final
candidate and the [045 audit](GIGE-MEL-045-design.md) for the original task seam.

Pinned IR MEL: `8d9224519f12b44e0b28815755c56a32a28d24a0`, tree
`bfc72a6a2e1929db9a90c0af78328085fb0ae3ec`. Pinned Common MEL:
`f6908437d8fd2f7fb69896f9eb9cfd272d10c439`, tree
`f1f146d79f03a2ca0a59412aaf3d2c6d7dfba40f`. No pin or declaration changes.

| Pinned declaration | Obligation and representation |
| --- | --- |
| `SchedulingChannel` and inherited `Channel` | Class `RequiredIfIRSTTrackTasking`; the destructor and list send are individually `Required`. Inherited channel lifetime, comms, capability, enable/disable and buffer declarations are required; enable/disable and buffer comments refer to frame delivery. They do not impose `enable()` on these commands. |
| `PrioritizedTrackListCmd` / `TrackListResponse` | Payload required if ScanVolume scheduling; result enum required if Track. List carries command ID, schedule time, time to live, count and tracks. Result is `None`, `Rejected`, `RejectedExpired` or `Accepted`, not an unsupported enum. Required send overload names the return type but not how to signal absent capability. |
| `IRSTScanTask`, `IRSTTrackTask`, `IRSTStareTask` | Each exec/payload has its own corresponding tasking predicate. Each returns `RequestFor<Return>`; exec docs explicitly list `Return::NotSupported` when not implemented and `Success` when scheduled. Stare/scan/track parameters and `TaskInfo` do not imply a shared physical validator. |
| `AbortTask` | Exec required if any of scan, stare or track tasking; same future/enum documentation. Payload explicitly says abort the currently executing task in TaskScheduling operational mode; it exposes no `TaskInfo`/ID getter. The provider's current work includes admitted work that has not yet progressed to executing. No targeted abort. |
| `ExecuteTaskAck`, `TaskExecutingRep` | Data and registration required if IRST Track Tasking. Ack carries command ID and request ID; this provider emits it on genuine admission only. Executing report needs current/previous `Task` and actual observations. `Task` has no documented stare entry/alias; `TaskCompStatus` is not an execution observation and cannot express every source outcome. |
| `SchedCreatedRep` | Data required if ScanVolume scheduling; registration required if IRST Track Tasking. Contains command ID, time and activities; not an admission ack. |
| `UpdateTrackListResponse` | Data required if ScanVolume scheduling, registration `RequiredIfTrack`; contains command ID and list result. No update is accepted by this provider. |
| `TaskEvents` / `ScanPerformanceReport` | Optional; event values/indexes/time are scan-oriented and not a general command/request-correlated completion record. Performance requires commanded and achieved ScanParam values. |
| `C2Channel.ModeCmd`, `MFA_State`, `MFA_Mode` | Required mode command returns `RequestFor<MFA_Mode>`; `Unused` for states without modes; `TaskSched`, `ScanVolumeSched` and growth `ScanBarSched` are operational modes. `TaskSched` is commented “All MFAs support this mode”; an honest fixture-only profile does not claim to meet that statement on a source-less camera. |
| Common `RequestFor<T>` / `ErrorOr<T>` and IR `Return` | `std::future<ErrorOr<std::shared_ptr<T>>>`; an error and a payload are distinct. Common MEL defines `InvalidState` and `Unsupported`; IR distinguishes `Success`, `Fail`, `NotSupported` and `NotImplemented`. The registration declarations explicitly use `NotSupported` for absent metadata. |

**Authority follow-up / CONTRACT_DECISION_REQUIRED for broader conformance:**
Ask which profiles must advertise Scheduling when class/member predicates
differ, how that relates to the `TaskSched` comment, and whether a missing list
capability must use a Common MEL error or `TrackListResponse::Rejected`. Until
resolved, retain the existing Common MEL list error and the `PARTIAL` assessment
for list send. Do not advertise an endpoint-only Scheduling channel without a
validated source. Also resolve clock and expiry semantics for lists, actual
schedule/event correlation, and whether a canonical stare task representation
will be added upstream. These do not prevent enforcing local lifecycle checks
or returning the explicit scan/track unsupported value today.

## Before/after admission and side effects

| Endpoint | Before | After (in order) | Outcome and ownership effects |
| --- | --- | --- | --- |
| Prioritized list | Always Common MEL `Unsupported` | Callback/navigation submission → unavailable Control → detached: `InvalidState`; otherwise Common MEL `Unsupported` | Ready `RequestFor<TrackListResponse>` with no payload. No list mutation or update callback. |
| Scan / track | Always Common MEL `Unsupported` | Same initial checks; otherwise `Return::NotSupported` | Ready `RequestFor<Return>` with explicit non-success payload. Neither mode, session, active task, buffers nor camera is touched. No ack. |
| Stare | Callback → Control pin → under operations detached/no session → action → parameters → duplicate ID → history capacity → source admit | Same; early attachment rejection plus locked recheck. No enable bit check. | Stare-specific requirements unchanged, including Immediate, virtual clock/origin, zero priority and finite qualified center/duration. A source error leaves accepted work and history unchanged. Successful admission atomically replaces active work, consumes request ID/history and reserves one correlated ack if subscribed. Ready success delivered after inline callback; not completion. |
| Abort | Callback → Control pin → under operations detached/no session → source cancel | Same; early attachment rejection plus locked recheck. No enable bit check. | Ready source-mapped error or `Success` only after source confirms cancellation. Idle/terminal work fails. No ack/history reset/session retirement even after successful abort. |
| Unsupported metadata registration | Always `NotSupported`; stores and invokes nothing | Reentry/unavailable Control/detached: `Fail`; otherwise `NotSupported` | Empty and nonempty callables are both unsupported on a live channel. No retention, dispatch or advertisement. |
| Ack registration | Reentry/detached → validate empty and first-wins slot | Pin live Control first; existing slot and detach checks unchanged | Registers outside task mode and when disabled; no replay or synthetic result. |
| C2 ModeCmd | Serialized mode validation and ownership transitions; reserves correlated status on live admitted C2 requests | Unchanged | Entry requires valid configuration, idle acquisition, usable source, and observed idle session; repeated entry reuses it. Standby observes and cancels admitted/executing work, then calls mandatory retirement. Source observation/cancel failure leaves mode/ownership fence intact. |

Negative-only paths need no enablement, TaskSched, current task, or acquisition
eligibility. They check attachment atomically after pinning Control, so they
do not wait for `operations` held while a source call or ack drain is in progress.
A result determined on a live handle is not retroactively changed by a racing
detach. Mutating paths recheck under `operations` and rely on the session as the
existing operational-mode/acquisition fence. Ack registration rechecks under
the callback mutex. Callbacks do not run under `operations`; callback context
rejection precedes all lifecycle/capability checks, including across managers.

For scan/track, an `ErrorOr` containing `Return::NotSupported` has a value;
**it is not `Return::Success`**. Consumers previously testing only `!result`
must inspect the enum for these live requests. Lifecycle failures remain
errors, not enum payloads. No other command response policy is changed.

## Retirement and integration boundary

The runtime uniquely owns a source session and bounded duplicate history.
Abort stops current work but leaves the session; Standby retires only after
successful observation and any necessary cancellation. Source rejection never
transfers current-task ownership. Source failure does not itself relinquish
the session; terminal observations can allow Standby retirement without
claiming a new cancellation. Mode/acquisition/configuration exclusions continue
while the session is owned.

Disable forces bounded session retirement, even when already disabled, but
leaves the channel attached; `enable` alone cannot restart it. Detach closes
attachment before forcing source retirement and drains reserved/in-flight
acks before returning. Control teardown detaches attached channels and retires
any residual session. An explicit `retire()` has no fallible return status: its
contract guarantees released ownership on return, including terminal failure
of the work itself. The runtime does not clear the fence before this return or
call explicit retirement again after resetting the session. No new retry,
rollback, or best-effort semantics are introduced.

The provider owns typed lifecycle and validation, callback reservation,
correlation, and retirement orchestration. An external camera supplies only real
capabilities, device validation/execution, source outcomes, and authoritative
cancellation, retirement and metadata observations. Reuse the existing optional
interfaces; physical scan/track, steering, schedules and new metadata require
separate source and upstream representation work. No mandatory camera method,
new scheduler, metadata worker, or production backend behavior is introduced.