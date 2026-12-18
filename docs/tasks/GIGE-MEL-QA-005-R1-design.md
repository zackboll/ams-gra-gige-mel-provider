# GIGE-MEL-QA-005-R1 — Idle heartbeat observation

## Review finding and scope

PR #89's independent P2 finding concerns the test, not the heartbeat
scheduler. The reviewed fixture condition variable reported traffic and lease
loss. Its predicate also required a clock deadline, which was not a fixture
event. A final heartbeat could complete before the deadline and the scheduler
could park just after it. Neither crossing the deadline nor arriving at the
gate notified the fixture waiter. Lease loss could then satisfy the predicate
too late for release. `control_lost` in that ordering is correct.

R1 changes no production source, policy, lease, budget, dependency, deployment
configuration or CTest registration. Pending-write expiry remains separate.

## Single completion event

The test waits directly for the stop-aware scheduler gate's bounded arrival
notification. The gate mutex publishes timestamps written before parking.
The gate arms only after the original continuity window. In this idle case
there is no manual refresh or competing operation: the next `cycle_start`
after privilege and identity readback, together with `Owned`, proves the
final exchange succeeded on the owner side. A failed exchange fences the
owner. Independently check the fixture's receipt, minimum refresh count,
controller identity and zero losses. Shut down with the worker parked;
require exactly one release, no extra commands and full retirement.

The forced-order cases use the same observer. After ordinary continuity has
run, the probe records the last completed exchange and sets an observation
boundary one interval later. A stop-aware absolute timed wait models the gap
**after** the successful exchange; it does not synchronize the test thread.
Gate arrival requires no new fixture traffic. Both policies run the regression
in `gvcp_single_owner` or via the `idle-continuity-regression` argument.

The gate, timestamps and fixture outlive the owner. Scope unwinding releases
the gate before joining the scheduler; the pre-gate timer is stop-aware and
bounded. The fixture joins its worker before closing its socket. Verify no
commands after retirement and check descriptors, thread IDs and the live
fixture count after destruction.

This tests explicit notification ordering using real leases and exchanges. It
cannot promise release if the host deschedules the observer beyond the lease.