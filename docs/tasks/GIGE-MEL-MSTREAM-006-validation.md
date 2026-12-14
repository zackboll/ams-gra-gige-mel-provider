# GIGE-MEL-MSTREAM-006 — Validation

Starting commit `72d0894260d2424f9264be054cb0d089080f4675`, tree
`bf8122c931fdef0ceb58069a1999af69444c9e29`. See the
[design and SDK admission blocker](GIGE-MEL-MSTREAM-006-design.md).

## SDK-free provider and direct ownership

`provider_prepared_acquisition` runs both prepared policies without changing the
independent receiver assertions. The group fixture records, for a successful
generation: prepare 1, prepare 0 (discovery order), Start, explicit retirement
of that token, Stop attempt, confirmed Stop, finalize 0, finalize 1, restore 0,
restore 1. Nonfinal disable/re-enable changes only the subscribed products.
The provider never calls individual `stop()` in group mode. Retained source and
MEL buffers survive retirement, and a discarded wrapper cannot stop a peer.
The fixture tests repeat/stale tokens, explicit close, missing companion,
second receiver setup rollback, malformed success, auxiliary and first/second
worker failures, dormant faults, callback drain, Standby and last Control
release on a callback worker. Uncertain Stop never produces retired Health;
repeated disable and Control replacement do not clear the fence. Typed cleanup
failure and confirmed loss are also checked at the direct backend boundary.

## Controlled Aravis wire qualification

The strict two-transport, three-product plan is refused before native selector,
destination or acquisition writes. The unchanged prepared MEL case still uses
products 100/300 (shared multipart backing) and 200, with virtual integration
start; it is evidence for **independent native retirement**, not strict MEL
delivery. Direct usage of the actual SDK against the stopped-only wire fixture
isolates the native finalizer, not a substitute ownership path in the adapter.

The auxiliary runner checks and emits attempted and applied writes (including
reply/drop and the fixture's pre-write acquisition state). Normalized wire
history (`D` = address; `P` = port; `S` = selector):

| Case | Ordered wire evidence |
| --- | --- |
| Admission refusal (strict, then inconsistent live join) | For each open, CCP acquire/release only. No `S`, `D`, `P`, Start or Stop. |
| Confirmed Stop, direct SDK | CCP acquire; S0, D0, P0, S1, D1, P1, S0; Start; acknowledged Stop; P0=0, P1=0; CCP release. Both clears apply only after Stop. The SDK does not restore the addresses. |
| Rejected Stop, direct SDK | Same setup and Start; rejected Stop; P0=0 and P1=0 **attempted while active, both rejected**; SDK CCP release. No successful teardown is inferred. |
| Lost Stop ACK, direct SDK | Same setup and Start; SDK sends Stop five times in one API call; the fixture applies each but suppresses the replies. API reports failure. Both SDK finalizer clears still apply at the fixture because the camera is in fact stopped. This is not stopped-state evidence available to the adapter. |
| Confirmed control loss, admitted prepared adapter path | Selector verification; both setups; S0; Start; fixture revokes CCP; SDK heartbeat reports loss; no explicit Stop or adapter-directed restoration. Both SDK finalizer clears are attempted and rejected; SDK attempts CCP release. |

No physical camera was contacted. Pinned SDK source, project production timing,
the camera policies of previously admitted profiles, and MEL declarations are
unchanged. Strict native MEL delivery remains unsupported.