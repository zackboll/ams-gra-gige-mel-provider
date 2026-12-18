# GIGE-MEL-QA-005 — GVCP qualification record

Starting `origin/main`: `9c67d674ae9b0ac8157777a0841c9c9762680293`, tree
`e19c938f1f0657c0516297fb4cecf838614b1ee5` (PR #88, DEPLOY-003-R1).
See the [design record](GIGE-MEL-QA-005-design.md). Local logs are retained in
`build/qa005/`; previous task directories are not changed.

## Historical evidence

DEPLOY-003 final GCC/TSan CTest run 1 (commit `67151408b44229ec723daa6bb4c5da0c90112b1f`,
tree `9e10164a97c7473e008e7f6d9f15ced23ec77791`) failed the **state** assertion,
not the 300 ms check. CTest ran four jobs alongside qualification in other
builds; the test ran for 0.27 s. Expected `OutcomeUnresolved`; actual state and
error were not printed. No sanitizer diagnostic accompanied the assertion.
The MSTREAM-004 GCC/TSan log records the same assertion at the older line 248.
DEPLOY-003-R1 refers back to DEPLOY-003; it records no new instance of line 252.

Other retained assertion sites, grouped by the evidence they establish:

| Record | Lane and failure |
| --- | --- |
| QA-001 `reg-superseded-concurrent/clang-debug.log` | Clang Debug, overlapping native campaigns: fixture packet shape check (line 99), not an owner-state check. The rejected bytes and sender were not recorded. |
| FOV-002 and DEPLOY-001 | GCC/TSan, concurrent preliminary runs: register write success (line 188). |
| PAYLOAD-001-R1 `focus-*` | Debug GCC/Clang/native: memory write success (line 192); ASan/UBSan: transmitted cancellation (line 330); TSan: negative ACK classification (line 272). The initial campaigns overlapped; no error or actual state was printed for these assertions. |
| MSTREAM-005 | ASan/UBSan: transmitted cancellation (line 330); TSan: successful register write (line 354). Validation records no sanitizer diagnostics. |
| DEPLOY-002 | SDK-free Debug and ASan/UBSan: different owner assertions during concurrent builds, per the validation record. |
| 049, PIXEL-002, MSTREAM-004, PAYLOAD-001 and PAYLOAD-001-R1 baseline/reviewed probes | `/proc/self/task` count assertions (including both GCC and Clang Debug and GCC ASan/UBSan). Separate join-to-proc visibility issue already addressed by `ef2bde2`; retain the identity and bounded convergence checks. |

These logs generally identify a build lane rather than an exact tested tree or
worker schedule. Busy on the startup lock, a real scheduled exchange competing
for admission, and timeout preceding cancellation are distinct mechanisms. The
untyped write/result failures do not distinguish them. Concurrent workloads
make scheduling stalls plausible; overlap is not evidence of a specific stall.

## Deterministic reproduction

- `baseline/instrumentation-with-retirement.patch` parks the original worker
  after taking the operation mutex, before starting its first timed wait, in a
  detached merged-baseline worktree. No ownership or transport code path was
  replaced. The original 500/100/50/50 ms policy and 1 s caller budget are used.
- `baseline/before-retirement.log`: Busy after about 2 ms, no send, four claim
  commands, `Owned` instead of `OutcomeUnresolved`. Releasing the barrier
  allows shutdown to join and the fixture to retire; FDs and TIDs return to
  baseline. The first diagnostic attempt is also retained; it inadvertently
  applied the drop fault to the release and asserted a successful release.
- Corrected startup gate: one manual heartbeat sends privilege request #5,
  the fixture drops its ACK, and the 50 ms timeout fences as
  `OutcomeUnresolved`. Shutdown wakes the held worker and retires it without
  release. The stale-deadline and injected unwind cases also check retirement.
- `baseline/datagram-isolation.log`: controlled UDP reuse of a retired client's
  port on the original fixture bind address delivers its late pending ACK to
  the new listener (fails the fixture's command header check). Binding the
  successor to a distinct loopback address prevents delivery. This reproduces
  the fixture isolation defect, not the provenance of the historical packet.

## Campaign status

Development focused regressions passed. Committed-source repetition, host-load,
full repository, installed-consumer, and unsuppressed Aravis qualification are
separate gates; do not infer their results from the focused pass.