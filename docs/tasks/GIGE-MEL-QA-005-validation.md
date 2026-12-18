# GIGE-MEL-QA-005 — GVCP qualification record

Independent review subsequently found a distinct test-only idle observation
defect. See [QA-005-R1](GIGE-MEL-QA-005-R1-validation.md) for the correction;
the original campaign below does not close that finding.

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

## Committed-source qualification

Implementation and qualified commit `66e3542bf9d18fce7238f8ce2077369c72f720fa`,
tree `bc952b92a695ccbd634c8f5b5a35c9cc288e434b`. The campaign ran serially
on Linux 6.12.122/Debian 13 x86-64, GCC 14.2.0-19, Clang 19.1.7 and CMake
3.31.6. The clean detached worktree and per-lane identities are recorded in
`build/qa005/final-src/` and `build/qa005/final/logs/identity-*.log`. Native
fixtures held the shared network lock; no hardware was enabled. The final
results commit changes only Markdown documentation; executable sources, build
configuration, and CI workflows are identical to the qualified revision.

`build/qa005/final/logs/chain.log` reached `CHAIN_DONE` on 2026-12-17 at
22:43:27−05:00. The read-only verifier (`verify-existing.py`) exited 0, checked
all lane exit files and each stress attempt, and independently verified the
matrix manifest. Paths below are relative to `build/qa005/final/`.

| Gate | Result | Evidence |
| --- | --- | --- |
| SDK-free GCC Debug / GCC Release / Clang Debug | 78/78 each, exit 0 | `logs/test-{dev,release,clang}.log` |
| SDK-free GCC ASan/UBSan / TSan | 78/78 each, exit 0, zero reports | `logs/test-{asan,tsan}.log` and CTest `LastTest.log` |
| Stock Aravis Debug / ASan/UBSan | 91/91 each, exit 0, zero reports | `logs/test-{aravis,aravis-asan}.log` |
| Stock Aravis with native factory | 94/94, exit 0 | `logs/test-aravis-native.log` |
| Relocated native installation / installed SDK-free consumers | Both passed, exit 0 | `logs/test-{native,installed}.log` |
| Unsuppressed Aravis/GLib TSan | 14/14, exit 0, zero reports; cleanup and retention complete; selected-timing analyzer validated | `logs/test-instrumented.log`, `instrumented-evidence/matrix-summary.json` |
| Independent matrix manifest verification | Exit 0; 143 files, 137,645,598 bytes | `logs/verification.log`, `instrumented-evidence/MANIFEST.sha256` |
| Documentation / traceability / evidence index | Exit 0; 1,195 HTML pages and 124 source browsers; 125 declaration dispositions; 95 evidence entries and 5 negative controls | `logs/test-docs.log`, `logs/integrity-{traceability,evidence}.log` |
| Integrity and guards | All exit 0; 120 pinned upstream files, 2 JSON files, proprietary-content and whitespace checks; lane (85), matrix (49), supervision (8), cleanup (15), publication (15), proprietary (2) guard tests | `logs/integrity-*.log` |

Matrix manifest SHA-256: `964cc536f00d6714c541e24f9bc6ca6de01148c5463b37ef912b885700ced86a`.
The matrix used instrumented Aravis 0.8.36 and the retained QA-001 GLib prefix,
with zero suppression units. The `native-deployment-image-agreements` target
passed with exit 0, no remaining child or UDP 3956 listener, and clean
retirement. It remains an admission test, not a physical-camera claim.
No test registration was added. Hosted SDK-free lanes configure two additional
tests (`control_authority_contract` and `control_authority_stale_gvcp_ack`); the
expected hosted inventory is 80, not the locally executed 78.

### First-attempt stress results

| Configuration | Passed / attempted |
| --- | ---: |
| GCC Debug | 50/50 |
| GCC Release | 30/30 |
| Clang Debug | 30/30 |
| GCC ASan/UBSan | 50/50 |
| GCC TSan | 50/50 |
| GCC Debug under bounded host load | 20/20 |

All 230 attempts have an individual log, host sample, and zero exit in
`stress/*/attempts.tsv`. Each recorded the fixture-retirement and actual
65,535-command exhaustion completion markers. No hangs, retries, incomplete
retirements or sanitizer diagnostics. Sanitizers halted on error; leak
detection was enabled for ASan and UBSan printed stack traces on error.
The host-load lane ran alone with a roughly 70% duty-cycle worker on CPU 10
and test affinity on CPUs 10–11. One-minute host load averaged 4.00–6.73 across
the samples; this was a bounded load test, not resource exhaustion.

### Retained failures and limitations

The previous task logs, the failing baseline probe (`baseline/before*.log`),
and the preliminary evidence-index check before the docs were staged
(`development-evidence.log`) remain separate from the passing campaign. The
corrected development regression is retained in `after-phase.log` and the
three-test focused run in `focused-phase.log`, relative to `build/qa005/`.
Only scheduler bookkeeping contention was eliminated: actual I/O still contends
and Linux can deschedule any thread. The experiments do not establish a hard
real-time guarantee, historical packet provenance, or a single explanation for
every earlier failure. No camera or external target was used by the GVCP tests.