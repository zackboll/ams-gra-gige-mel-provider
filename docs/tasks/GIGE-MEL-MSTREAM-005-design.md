# GIGE-MEL-MSTREAM-005 — Prepared multi-stream acquisition

Starting `origin/main`: `d66056f1aeadf81b71d9d0d403018127c5c732b0`, tree
`b759bad9d2750c5ac910a78d693720e4c332dff3` (merged PR #84). The prior local
feature tip had that same tree; existing worktrees and evidence were left intact.

## Admission and ownership

An opened device may implement `IImageReceiverCoordination` separately from
`ICameraDevice`. Absence or explicit `IndependentReceivers` retains the existing
legacy/synthetic/live-join path. `PreparedAllReceivers` opts in to the complete
fixed topology in discovery order: 2–8 receivers, at most four products per
receiver and 32 in total. Validate the declaration, topology, MEL layout and
Float32 agreements before publishing capabilities. The worker/route limits
bound provider state, not SDK allocation. Aravis still checks its four SDK
buffers per receiver, 64 MiB native frame, 256 MiB receiver and 384 MiB aggregate
device limits including retained native backing. The provider does not infer
coordination or accept a deployment override.

| Owner | Scope |
| --- | --- |
| `ImageSubscription` | One logical enable, listener, registered destinations, frozen product FOV and callback reservation. Faulted still means owned. |
| `ImageRoute` | Frozen product descriptor and clock history for the current transport run, whether subscribed or not. |
| `ImageTransport` | One backend receiver wrapper and one receive worker. |
| `PreparedImageGroup` | All admitted transports and one provider token per attempted generation, one shared startup and terminal-publication gate. |
| Open backend device | Native camera-wide Start/Stop, per-receiver native generations and destinations, command uncertainty and recovery. |

Aravis derives the opt-in only from its admitted fixed multi-transport plan:
no live join, but checked selection and independent retirement during
acquisition are both required. It uses the existing selected start transaction.
Prepared coordination is not a native **whole-group retirement** contract for
cameras that cannot select or retire independently while acquiring. No physical
detector plan, Pleora production fixed-plan enablement, clock qualification or
pinned MEL declaration changes are included.

## Lifecycle and lock order

`IDLE → PREPARING → ACTIVE → RETIRING → IDLE` describes local ownership.
`ACTIVE → FAULTED → RETIRING` handles a terminal receive error. Incomplete
startup rolls back without publishing a receiver group; cleanup that cannot be
verified leaves a separate manager-lifetime fence with no published receivers.

- `operations` serializes channel lifecycle, task/Stack exclusion and backend
  transactions. Initial enable validates storage, config/layout and FOV, then
  stages all routes and a fresh token before native start. Only the initiating
  product gets a subscription. Missing, extra or null wrappers fail the batch.
  Returned handles follow the backend's declared selection order; every frame
  is checked against the route/source and echoed generation.
- All worker threads wait on one latch. Publish the group and first subscription
  under `state_mutex`, release that lock, then open the latch. Failed startup
  closes publication, cancels all returned receivers, releases the latch,
  joins staged workers and stops the wrappers. Normal startup errors are
  retryable only if the adapter reports no unresolved outcome. Adapter cleanup
  diagnostics are appended without replacing the primary diagnosis.
- Joining uses the existing transport and product, with its own buffer/FOV and
  auxiliary admission. Check final admission under `state_mutex → routing`;
  no backend, callback or wait under either lock. Fixed products still do not
  advertise device-wide LOS. The legacy auxiliary worker path is unchanged.
- Workers never take `operations`. Prepared clock and subscription-fault
  observations follow `state_mutex → routing` for a coherent Health snapshot.
  Workers release those locks before reserving publication under the channel callback
  mutex. The atomic group phase is checked at that reservation; callbacks
  already admitted before a terminal fault or retirement drain normally.
  No routing or callback lock spans consumer entry, native stop, or join.
- Disable drains just that subscription, leaving source routing and clock
  history alive. Last disable, Standby and Control teardown close admission,
  cancel all receivers, drain/join, stop each wrapper once and unpublish. The
  final Aravis retirement owns the Stop. A worker never stops a prepared
  receiver on exit. The self-retiring Control path detaches its own thread
  handle only after its callback reservation and native lease are gone, joins
  peers, and cannot call receive again. Other lifecycle callers pin Control
  before waiting, so they cannot trigger a destructor on a worker they join.
- `state_mutex` covers ownership and lifecycle/Health snapshots, not SDK entry.
  Native adapter locks remain separate (Aravis device lock, short wrapper/run
  locks, no provider calls from the adapter). Adapter retirement status is a
  read of latched outcomes, not an I/O probe. No extra Stop is used as proof of
  success; explicit adapter close retains its existing uncertainty recovery.

## Dormancy and faults

A dormant receiver consumes the same bounded source leases. The adapter still
validates whole native payloads and keeps at most one multipart payload's
pending siblings. Provider descriptor/generation/timestamp validation happens
before routing. A valid dormant frame updates that product's clock baseline,
then is discarded without obtaining a destination, dispatching a listener,
counting a delivery or incrementing `dropped_no_buffer`. An invalid timestamp
cannot establish a baseline. A proven timestamp regression or epoch change is
sticky on the route until a new batch, and rejects re-enable even if it was
observed when the product had no channel attached.

A listener exception closes only that subscription, preserving its delivered
buffer until explicit release. Clock failure fences only the affected product;
its receiver still drains native data. Unexpected termination on any transport,
including a dormant one, closes publication and new subscription admission
across the group, cancels the workers, and retains ownership until disable,
Standby or teardown. There is no partial rebuild. Normal polling timeouts and
receives returning after cancellation do not cause terminal faults.

Health distinguishes starting, prepared ownership, subscription counts, route
and subscription faults, retirement, and unresolved native outcome after local
retirement. A cleanup fence is degraded, not idle or successful hardware stop.
It blocks new acquisition and task admission; retire the manager session to
close the device explicitly. Consumer-held MEL bytes survive all these states.

See [validation](GIGE-MEL-MSTREAM-005-validation.md) for executed scope and
limits. The matched-C++ profile build-identity hash includes `backend.hpp`;
rebuild the host and independent modules rather than bypassing the match.