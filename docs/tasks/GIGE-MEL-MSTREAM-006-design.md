# GIGE-MEL-MSTREAM-006 — Explicit whole-group retirement

Fetched `origin/main` (merged PR #85): `72d0894260d2424f9264be054cb0d089080f4675`,
tree `bf8122c931fdef0ceb58069a1999af69444c9e29`. The prior local checkout had
the same tree. Existing worktrees and qualification artifacts were preserved.

**Disposition: strict Aravis admission blocked by pinned SDK finalization.** The
backend contract and provider path are exercised with an SDK-free device. No
strict Aravis acquisition, physical-camera profile, or timestamp mapping is
admitted. See [validation](GIGE-MEL-MSTREAM-006-validation.md).

## Coordination and ownership

| Policy | Native Start | Retirement |
| --- | --- | --- |
| `IndependentReceivers` (including absence of a declaration) | Select individual transports; live join where qualified | Individual stop does not terminate peers |
| `PreparedAllReceivers` | Complete fixed receiver set before Start | Independent native retirement; final receiver owns Stop (MSTREAM-005) |
| `PreparedWholeGroup` | Complete fixed receiver set before Start; no live join | Explicit device operation owns Stop and every native endpoint |

`PreparedWholeGroup` requires both immutable `IImageReceiverCoordination` and
`IPreparedAcquisitionRetirement` on the open device. The caller supplies a fresh,
nonzero `start_acquisition` token, echoed in frame descriptors. This is distinct
from each receiver's native stream generation. A successful return transfers
retirement responsibility even if the vector is malformed. A failed start owns
its own rollback; a caller must not guess which native generation to retire.

The companion serializes exact-token retirement with start, configuration and
close. When idle it returns the last retired token's latched outcome without
replaying commands. A mismatched, unknown, zero or stale token is rejected; an
old token cannot affect a new group. `request_stop()` cancels receive locally;
`stop()` and destruction in group mode can abandon that wrapper's receive,
but must not alter camera state or retire peers. Device ownership outlives all
wrappers until explicit group retirement or device close. Caller-owned threads
still need to be joined. Leases retain pixels, not the native command owner.

The provider reuses the prepared group startup latch, per-receiver workers, and
existing routing and frame validation. The first enable stages and commits all
receivers; subsequent enables/disables change only logical subscriptions. Last
disable, Standby and Control teardown close publication, cancel all receives,
drain callbacks and join workers (including the existing self-detach rule), then
call the companion once with the exact token. Wrapper disposal is not a second
retirement. Failed auxiliary startup, invalid returned handles and thread
creation failures use the same transaction without allowing a callback. The
runtime operation lock serializes lifecycle; state and routing locks never span
worker join, native commands or callbacks.

Typed outcomes separate successful retirement, unresolved command outcome,
unresolved endpoint cleanup and confirmed control loss. The existing diagnostic
`prepared_retirement_status()` remains a no-I/O check after wrapper retirement
or failed startup. A failed explicit outcome or diagnostic fences Image, Stack
and incompatible tasking for the manager, even when all local ownership is
gone. Repeated disable or Control replacement cannot clear it. The backend's
explicit close policy remains the recovery boundary.

## Native sequencing and pinned-SDK boundary

`NativeImagePlan` declares permissions, not a guarantee that an adapter can
honor them. Live join in Aravis needs live selection and independent retirement,
including rollback of an unsuccessful join. The existing independent and
prepared plans retain those permissions. Neither stream count nor format is a
policy input. There is no deployment override and no production policy change.

A strict-capable implementation would reuse the selected-start transaction and
device command owner: verify the complete selection and stopped facts, budget
all pools, prepare/verify destinations, restore the selector and issue one
Start. Before attempted Start, release only staged resources. On uncertain Start
attempt, allow at most one authorized compensating Stop at the adapter API
boundary, with no automatic Start retry. Retirement closes and drains all
receives, executes Stop while authorized, establishes its outcome, then retires
the native objects and verifies restoration of endpoints and selector. Aravis's
existing `retire_locked()` already issues the camera-wide command before its
final stream destruction, but that ordering alone is insufficient.

Reviewed the official Aravis 0.8.36 release archive (SHA-256
`246deaa0042a387ff1bc00332d0fb80537ce14abde2c28d1a54c91f17adc51bf`):
[`arvgvstream.c`](https://github.com/AravisProject/aravis/blob/97ff5e330919d7a44b871df4eda669feeafdf342/src/arvgvstream.c)
and [`arvgvdevice.c`](https://github.com/AravisProject/aravis/blob/97ff5e330919d7a44b871df4eda669feeafdf342/src/arvgvdevice.c).
`arv_gv_stream_finalize` joins the native thread, then unconditionally calls
`arv_device_write_register` at `0xd00 + 0x40 * captured_channel` with zero. The
write does not depend on the selector, the adapter loss latch, or acknowledgement
of camera Stop. It calls the GVCP write path even without control. The finalizer
logs/discards the error; no status reaches the caller. The device finalizer can
also write CCP=0 as best-effort release. `arv_stream_stop_thread()` does not
release the object or suppress that port write. Retaining the stream would keep
the SDK device/socket alive and merely defer the same side effect to close.

| Outcome | Required strict behavior | Pinned SDK consequence |
| --- | --- | --- |
| Stop succeeds while authorized | Finalize; restore and verify endpoints/selector | SDK port clear is permitted; it is not complete restoration |
| Stop rejected | Retire locally without stopped-only writes; report unresolved | SDK finalizer tries both port clears even though acquisition remains active |
| Stop acknowledgement lost | Same; cannot treat applied command as known stopped | Finalizer writes blind; SDK can retransmit the Stop inside one API call |
| Control lost before Stop | No adapter Stop, selector or destination operation | SDK still attempts port clears and device CCP release |
| Control lost during Stop | Preserve command/authority failure, no new adapter-directed control operations after the loss latch | Same finalizer limitation regardless of when loss is observed |
| Cleanup fails after successful Stop | Report endpoint/selector uncertainty, not an unresolved Stop or successful cleanup | SDK finalizer supplies no cleanup status; a qualified path must verify separately |

These strict requirements apply to failure and close as well as the successful
path. Refuse a strict profile before any selector/destination/Start operation.
Do not patch the SDK, use a second owner, or overstate the pre-existing live-
retirement contract. Selected timing explicitly refuses group-only coordination;
its device-close observation path remains unchanged for previously admitted
plans. No Aravis/Pleora production device advertises the new companion. No
receiver storage or pool budget changes: four buffers, 64 MiB/frame, 256 MiB
per receiver, 384 MiB per open Aravis device; multipart sibling sharing and
production timestamp rejection are unchanged.

To admit a physical strict profile, first establish an SDK local teardown path
with no unauthorized destination writes, then qualify exact hardware/firmware,
payload, acquisition/cleanup authority, command uncertainty and time separately
under an authorized hardware plan. No physical camera was contacted here.