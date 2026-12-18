# GIGE-MEL-QA-005 — GVCP qualification design

The line-252 contract is about evidence: a transmitted heartbeat whose ACK
cannot be confirmed must fence as `OutcomeUnresolved`. An error alone does not
prove this: a Busy admission refusal sends nothing and leaves `Owned` unchanged.
That is still the right response to a *real* outstanding exchange.

## Scheduler synchronization

The original worker took the operation mutex before setting up its first wait
and again when waking. A host deschedule in that window could consume the
caller's entire 2 ms admission allowance without a heartbeat being in progress.
An instrumented baseline forces exactly this ordering; see the
[validation record](GIGE-MEL-QA-005-validation.md). This demonstrates a defect in
scheduler isolation, not that every historical failure had that cause.

The scheduler now waits on a private mutex and stop-aware condition variable.
Acquisition and successful refresh publish the next absolute deadline under
the operation mutex, using an atomic snapshot for the timing side. Successful
refresh can only defer the deadline; an already armed wait may wake at the old
deadline without a notification, but cannot miss an earlier deadline. The worker
checks that the snapshot is current before admission and again after acquiring
the operation mutex. Ownership, close/stop, and lease are also checked under
that mutex. Actual scheduling of a due exchange still competes with ordinary
operations; a timed wait or startup bookkeeping does not. Leaving `Owned` is
terminal for that worker. There is no timing-to-operation lock nesting.

The stop-aware timed wait uses only a scheduler-local mutex. Shutdown can
request stop under the operation mutex because the timing side drops its lock
before trying to acquire the operation mutex. Both forms of heartbeat still
call `refresh` with the operation mutex held. A failed readback fences as
`OutcomeUnresolved`; neither timing synchronization nor a Busy refusal can
change that state classification.

Shutdown still closes admission and cancels first. Its subsequent stop request
wakes an armed wait, or is visible before the worker first waits; it joins with
the operation mutex released before deciding whether to release ownership and
retiring the socket. An exchange already admitted may finish or cancel; a stale
or stopped worker does not start another heartbeat after retirement. Neither
the default policy nor the bounded Busy admission semantics change.

## Test phases and cleanup

- Exact counts and manual state transitions use long matching lease/interval
  settings, normally 5 s / 4 s, without extending 50 ms command and release
  budgets in the heartbeat-fault or deadline tests. Negative ACKs retain their
  500 ms / 100 ms command/cleanup budgets. Delaying automatic scheduling keeps
  numbered fault slots tied to the intended operation; it does not relax the
  expected state, write effects, packet counts or IDs.
- Cancellation tests use a 750 ms command cap so observing the request and
  joining 12 contenders can precede explicit cancellation. The 1 ms caller
  deadline, 2 ms admission cap, 12 Busy/no-send results, and 300 ms shutdown
  bound are still checked. No admission retry was added. The existing
  exhaustion loop alone skips Busy results while consuming the actual
  65,535-ID wire sequence; the scheduler can still allocate IDs in this case.
- Real-time cases still require an actual pending-write deadline and device
  lease expiry, automatic refresh across multiple leases (short and default
  policy), and cancellation of a scheduled heartbeat. Use fixture receipt,
  expiry and response-drain events for ordering, and separately check elapsed
  bounds. This is Linux scheduling tolerance, not a hard real-time guarantee.
- Test probes are installed before acquisition. Bounded gates park startup or
  a due wake outside the operation mutex. A manual heartbeat is attempted once
  with the gate held. A second probe checks that a rescheduled deadline cannot
  use a stale wake. Gate storage outlives the owner and a scope guard releases
  before join during unwind. The pending writer's `jthread` requests stop on
  unwind; fixture destruction joins before closing its socket or destroying
  worker state. Constructor failure closes a socket whose worker wasn't started.
- The owner and fixture use distinct loopback bind addresses. Late replies to a
  retired client on `127.0.0.1` cannot enter a fixture that receives the same
  ephemeral port on another address. The fixture still rejects invalid commands
  and the transport's loopback restrictions and endpoint checks are unchanged.

No CTest registrations, native targets, matrix settings, deployment schema,
Float32 agreements, or deployment timing behavior change.