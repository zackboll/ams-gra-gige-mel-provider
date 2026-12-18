# GIGE-MEL-QA-005-R2 — Controlled GVCP resource retirement

The failing test acquired an aggregate `/proc/self/task` baseline **after**
joining the competing callers. Linux may have woken the joiner before it had
removed a caller TID from `/proc`. A threadless client could then appear to
change the count when an unrelated kernel exit completed. Equal counts could
also conceal a replacement identity. The R1 log captures neither count nor
TID, so it cannot distinguish these possibilities from an unexpected worker.

## Retirement contract

- Initialize the thread runtime once before fixtures. A known warm-up thread
  is joined and explicitly excluded; the remaining initial identities include
  any persistent sanitizer runtime threads. Do not recapture this baseline.
- While the fixture is live, derive the expected set by adding its recorded
  worker TID to the baseline. Record all competing caller TIDs, require Busy
  without send, and require the pending operation to complete by cancellation.
  Join the callers before permitting any residual entries in the observation.
- Each threadless client creation must preserve the exact active set, acquire
  one descriptor and keep the existing socket endpoint/flag assertions.
  Each descriptor must be closed immediately on destruction (`EBADF`).
- Stop and join the fixture before closing its two sockets. Verify worker
  return and both socket closures, take the descriptor count immediately,
  and require the final baseline TID set. The only admissible transient extra
  TIDs are those of workers already joined at that boundary. A missing or
  unknown identity, an outstanding FD, or an unjoined worker is not retried.

The test-only shared header extracts the 20 ms/100 µs Linux observation loop
from the owner test. It does not extend cleanup budgets. The owner test keeps
its existing observation policy because the owner scheduler TID is private;
its warm-up check now uses the strict joined-TID policy. R1's heartbeat
observation gate and all owner fixture scenarios are unchanged.

The 20 ms allowance starts at the join/closure boundary and covers only
observation of the Linux task directory. It is not time for a worker to
finish or a socket to close. A separate Clang probe measured lingering
entries in 44 of 4,000 joins (maximum observed delay 11 µs), not a bound on
what the host scheduler can do and not an attribution of the historical
Clang failure. See the [validation record](GIGE-MEL-QA-005-R2-validation.md).

## Negative controls

Keep a real fixture worker active, retain a client descriptor after fixture
shutdown, and substitute a missing TID for a real active TID at equal counts.
Each fails with a typed reason and logs identities, descriptor counts, timing
and available task status. Each failure unwinds and restores the original
baseline. With a scripted clock and observations, the same loop accepts a
transient known joined TID but terminates at 20 ms if that entry persists.
Those controls do not claim to reconstruct the historical scheduling event.