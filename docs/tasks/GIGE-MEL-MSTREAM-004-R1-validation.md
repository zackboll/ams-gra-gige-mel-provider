# GIGE-MEL-MSTREAM-004-R1 — Exception-safe Pleora retirement and closure

This record addresses the P2 merge blocker on [PR #73](https://github.com/zackboll/ams-gra-gige-mel-provider/pull/73).
The independently reviewed HEAD was `8362ecaa062013bacb44fe6145f16aeb0de87653`.
Pre-edit fetch confirmed that HEAD and `origin/main` at
`773bdf33d614ea38d97a41100657aefcf186cc4f` (the reviewed and starting base);
there were no intervening changes. The final fetch confirmed the same base.
The PR records the final commit and tree
of this validation record, which cannot contain its own Git object IDs.

## Baseline reproductions

Built the two negative controls with fixture/test-only edits and verified that
`git diff --exit-code 8362eca -- src` was clean. Ran the same contract binary
with `stop-negative` and `close-negative`, with the pinned eBUS environment
from CTest. The injected exceptions were one-shot, not global allocation
failures. Both cases exited 1 on the original implementation:

| Injection | Observed history (tail) | Observed outcome |
| --- | --- | --- |
| Throw after simulated Stop effect, then explicit close | `Start Stop Stop retire0 disable restore0 close` | No receiver retirement before explicit close. Close retried Stop, then reported success. |
| Throw in receiver retirement during the first close | `Start Stop retire0` | First close threw. Repeated close reported success without reaching native close. Identity was still held. |

## Ownership and state machine

Admission transitions `open → closing` before teardown. The device mutex
serializes close with setup, configuration and other close calls; receive
checks admission atomically. Only once native local teardown is confirmed
does close transition to `closed` and release the identity. If local teardown
cannot be confirmed, close records `close_unresolved` and retains the native
owner and reservation until destruction. Both terminal states return the
latched status without replaying native operations. A returned teardown error
does not necessarily mean local resources are still live.

The camera command state is not inferred from active membership. Each new
acquisition starts at `not_started`. The coordinator commits `start_uncertain`
before calling Start and records `owned` only on success. If Start was attempted
but not confirmed, rollback allows one compensating Stop, subject to control
still being available. Retirement commits `stop_uncertain` before calling Stop
and records `stopped` only on success. Failed/throwing Stop is not repeated by
receiver stop, explicit close, or either destructor. A pre-Start failure does
not issue Stop; join never issues either command. The original setup error is
returned with secondary rollback diagnostics if they can be formatted.

The lock order is unchanged: wrapper → device → receiver → host pool where
needed; receive only takes wrapper → receiver → host pool. Retirement closes
receiver admission, then waits for its native borrow to drain. No path holding
the receiver guard acquires the device mutex. The active or staged owner keeps
the run alive through teardown; membership is removed only after local SDK
ownership is retired, including when a native method throws. No partial batch
is published. Host pool ownership is retired on fixed retirement, faulted stop,
rollback and close; clean singleton stop preserves its existing restart/lease
check. A retained frame owns only its immutable host slot and charge counter.

### What can safely continue after failure

- Drain native borrows, stop/destroy the pipeline, close/destroy the stream,
  and drop applicable host ownership even after uncertain camera command
  outcomes. The pinned SDK's destructors are nonthrowing by interface; destroy
  the pipeline before the stream it borrows. This is a local lifetime boundary,
  not confirmation of remote Stop or a successful SDK status.
- The final parameter unlock requires either no Start attempt or a confirmed
  Stop. Record the disable attempt before calling it; do not retry. If lock
  cleanup is uncertain, do not restore destinations. Skip camera writes when
  connection loss is established. Local destruction still runs.
- Restore a destination only if its readback matches this run's intended
  endpoint (or accept that it already equals its saved value). No write without
  readable ownership evidence; never overwrite a third-party endpoint. A
  restoration exception does not prevent retirement of, or verified restoration
  for, another channel, but fences subsequent setup. Selector restoration
  requires a saved selector and readback; an unverified restoration fences setup.
- Attempt event-sink unregistration and disconnection independently. Destroy
  the SDK device with the event sink and identity still alive and keep the
  native facade and its atomic link observation stable for retained receivers.
  If an unwind occurs before the coordinator takes that ownership, destroy
  the native device before releasing its reservation. An incomplete native
  close cannot return success or release the identity early.
- Latch the first failure code before attempting to format a message. Native
  error translation preserves its original code if diagnostic allocation fails.
  Secondary text and text copied for callers are best effort; inability to
  allocate text cannot clear a failure, permit setup, or interrupt teardown.

## Controlled exception contracts

`pleora_retirement_contract` uses deterministic one-shot faults at the private
native-operation boundary, with real `PvBuffer` allocation. It covers both
negative controls; Start/Stop faults before and after simulated effects;
compensating Stop failure; receiver and device destruction; failures at native
pipeline/stream retirement, parameter unlock, selector read/write/restore,
destination read/program/restore, host allocation, unregistration, disconnect
and native close. Post-effect `std::bad_alloc` models failure while constructing
a diagnostic. Close is also tested when the native implementation cannot confirm
local teardown even if it returns a nominal success. This is a controlled
operation seam, not exception injection into a proprietary SDK binary.
An explicit disconnected result from a destination readback also fences later
remote writes before the link-loss callback is observed.

Failed join and failed nonfinal retirement leave a healthy receiver able to
deliver data, its destination unchanged, with one Start and no premature Stop.
The real default monochrome profile exercises the legacy `create_stream()` and
`start()` path, compensation and retirement via explicit stop, wrapper destruction
and device destruction. Retained bytes remain identical after teardown. The
concurrency test combines simultaneous receives, a held native buffer, receiver
stop, and two concurrent closes; alternating cycles inject a post-effect Stop
failure. It checks exactly one return per borrow and one camera Stop and close.

## Local qualification

| Campaign | Result |
| --- | --- |
| SDK-free GCC 14.2 Debug and Release, Clang 19.1.7 Debug, ASan/UBSan, TSan | 65/65 in each lane |
| Combined GCC Debug Aravis/Pleora/GenTL | 143/143, including Aravis native loopback and multi-stream, 60 GenTL tests, and matched profile modules |
| Pleora-only Clang, ASan/UBSan, TSan | 8/8 Pleora contracts per lane |
| Focused exception-injection repeats on final code | 105 passes: 30 combined GCC Debug, 25 each Pleora Clang, ASan/UBSan and TSan |
| Repeated two-receiver receive/stop/close on final code | 432 cycles: 144 each GCC Debug, ASan/UBSan and TSan; 216 with an injected Stop exception |

The pre-existing, exact-report GenApi TSan exception applies only to the
audited `pleora_sdk_contract` executable. Neither the retirement test nor the
concurrent test adds a sanitizer suppression. The SDK binaries themselves are
not instrumented.

Installed consumers and standalone single/multi/mixed captures, Stack and
Task consumers passed from SDK-free Release and combined Debug packages.
The Aravis isolation verifier and provider dependency and Pleora artifact
checks passed. The package did not acquire a native SDK dependency. Verified
the 120 upstream MEL files, two pinned JSON files, both Aravis and GenApi
archives, and all 1,464 entries in the external eBUS SDK checksum manifest.
Documentation, traceability, the qualification index (63 entries and five
negative controls), proprietary-content and whitespace checks passed; the
[existing GenTL Doxygen warning](../documentation-warnings.md) is unchanged.

## Qualification boundary

Production `EbusDevice::sequencing()` remains fail closed. No physical operations
or new eBUS wire tests were run. The [original native evidence](GIGE-MEL-MSTREAM-004-validation.md#level-b-actual-native-ebus-reception-limits)
remains `NOT_FOUND` on both channel-specific opens and `NO_LICENSE` on a separate
single-receiver probe. Native multi-stream reception, destination restoration,
independent retirement and live join remain unqualified. No timestamp or MEL
surface claim changes. Hosted CI and fresh independent review of the corrected
HEAD remain mandatory; the original review does not approve this revision.