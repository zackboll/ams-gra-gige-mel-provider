# GIGE-MEL-QA-005-R1 validation

## Review baseline

- PR #89 reviewed HEAD `9ad291fd327e46e4ccf7223aec54c480fd0889b0`, tree
  `0c185a300a3cf40c51f53f911c47b8a68154ee53`.
- Original qualification `66e3542bf9d18fce7238f8ce2077369c72f720fa`, tree
  `bc952b92a695ccbd634c8f5b5a35c9cc288e434b`; base
  `9c67d674ae9b0ac8157777a0841c9c9762680293`, tree
  `e19c938f1f0657c0516297fb4cecf838614b1ee5`.
- No production source changed in R1. Original evidence stays under
  `build/qa005/`; R1 has its own `build/qa005-r1/` evidence.

## Controlled before and after

The reviewer observed 14 refreshes and one loss with a 31 ms observation
delay on the 180 ms fixture. The local probe keeps the reviewed fixture
waiter and shutdown assertion, and uses the existing scheduler seam to park
one interval after the last successful exchange. Both fixture predicates
initially observed the last identity read before the boundary. The worker
arrived with ownership intact and no pending reply. The fixture did not
notify again until expiry. Both runs failed the release assertion with
`control_lost`, exit 1, one loss, and zero live fixtures after unwinding.
`reviewed/probe.patch` captures the test-only probe; `reviewed/build.log`
retains the initial probe compile diagnostic separately.

Times are microseconds relative to fixture creation, from the GCC Debug
logs. The corrected case checks that the command count at the gate equals
the count at final completion; shutdown supplies the next (release) command.

| Probe | Lease | Last receipt | Owner completion | Boundary | Gate | Refreshes | Close / losses |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| Reviewed | 180 ms | 481399 | 481417 | 511417 | 511526 | 16 | `control_lost` / 1 |
| Reviewed | 500 ms | 1101074 | 1101089 | 1201089 | 1202981 | 11 | `control_lost` / 1 |
| Corrected development | 180 ms | 455490 | 455506 | 485506 | 485580 | 15 | `released` / 0 |
| Corrected development | 500 ms | 1109965 | 1109981 | 1209981 | 1210055 | 11 | `released` / 0 |

The corrected focused run returned 0 with one release per case, no further
commands, and restored descriptors, threads and fixture baselines. Evidence:
`reviewed/{short,default}.{log,exit}` and `development/focused.log`. This is
distinct from QA-005's startup admission issue; neither experiment explains
every historical intermittent failure, identifies the unexpected historical
datagram, or establishes a hard real-time guarantee.

## Committed-source qualification

The serial campaign tested corrected commit
`4e8c518831ba9046a1ed49f733184fb7157a91b6`, tree
`f652ae93b9d779363be9a0e21ab4aca656ee4b99`, from a clean detached worktree.
R1 does not change production source, heartbeat policy, lease duration,
command or shutdown budgets, dependencies, deployment behavior, or CTest
registrations. The original QA-005 campaign does not qualify R1.

`logs/chain.log` reached `CHAIN_DONE` at 2026-12-18 01:28:31−05:00.
`logs/verification.exit` is **1**. The three verifier errors report the
same Clang suite failure: nonzero lane exit, no successful chain status for
that lane, and fewer than 78 passing tests. Disposition: **QUALIFICATION_FAILED**.

Evidence paths below are relative to `build/qa005-r1/final/`. The host ran
Debian 13 x86-64 with Linux 6.12.122, GCC 14.2.0-19, Clang 19.1.7, and CMake
3.31.6. Sanitizers halted on error; ASan used leak detection and UBSan printed
error stack traces. The instrumented matrix used its own unsuppressed runner.

### Focused regressions and stress

Each focused run (`logs/focused-{dev,asan,tsan}.log`) exited 0. Both lease
policies recorded a successful final identity read and owner-side completion
before the boundary, gate arrival with no intervening command, an `Owned`
owner and a fixture with valid ownership before shutdown, one release, zero
losses, and worker, fixture and socket retirement.

| Configuration | First attempts passed |
| --- | ---: |
| GCC Debug | 50/50 |
| GCC Release | 30/30 |
| Clang Debug | 30/30 |
| ASan/UBSan | 50/50 |
| TSan | 50/50 |
| GCC Debug, bounded host load | 20/20 |

The 230 attempt logs and exit/host ledgers are under `stress/`. The host-load
lane used one roughly 70%-duty worker on CPU 10 and test affinity on CPUs
10–11. The sampled one-minute load average ranged from 17.25 to 25.97.
The verifier found all completion markers, including four idle fixture
retirements and the full 65,535-command exhaustion marker per attempt, with
no sanitizer diagnostics, cleanup failures or hung attempts.
Passing Clang ownership stress does not replace the failed Clang full suite.

### Repository gates

| Gate | Actual result |
| --- | --- |
| SDK-free GCC Debug, GCC Release, ASan/UBSan, TSan | 78/78 each, exit 0 |
| SDK-free Clang Debug | **77/78, CTest exit 8**; `controlled_gvcp_loopback` failed; `gvcp_single_owner` passed |
| Stock Aravis Debug and ASan/UBSan | 91/91 each, exit 0 |
| Stock Aravis with native factory | 94/94, exit 0 |
| Unsuppressed instrumented Aravis TSan | 14/14, exit 0, zero reports; cleanup and retention complete; native deployment admission passed |
| Instrumented evidence manifest | Verified 143 files, 138,576,356 bytes; SHA-256 `4577f74c03913a9a294c914e9891fcdf6637a173bd80633d6bc239e14a823285` |
| Installed SDK-free consumers, relocated native installation | Both passed, exit 0 |
| Documentation | Passed, exit 0; 1,195 HTML pages and 124 source browsers |
| Traceability and integrity | Passed: 125 declaration dispositions, campaign evidence index (95 entries and 5 negative controls), 120 pinned upstream files, 2 JSON files, proprietary-content, whitespace and R1 scope checks |
| Qualification guards | All passed: instrumented lane (85), matrix (49), supervision (8), cleanup (15), publication (15), proprietary (2) |

### Full-suite exception

The Clang failure is recorded in `logs/test-clang.log`,
`logs/qualification-clang.exit`, and `clang/Testing/Temporary/LastTest.log`.
The exact assertion is `entries("/proc/self/task") == threads` at
[`controlled_gvcp_tests.cpp:379`](../../tests/controlled_gvcp_tests.cpp#L379).
That source and the transport implementation are unchanged from the
reviewed revision. The standalone test joins its client callers, then
captures a task count and requires it to remain equal while opening and
closing threadless client sockets. The same assertion previously failed in
[MSTREAM-005](GIGE-MEL-MSTREAM-005-validation.md) and a related count check
failed in [MSTREAM-003](GIGE-MEL-MSTREAM-003-validation.md).

A transient post-join `/proc` task entry is a plausible explanation: Linux
can wake the joiner before unlinking the exiting task, and a transient entry
in the baseline can disappear during the loop. The observation gap was
measured in the separate owner test during [PAYLOAD-001-R1](GIGE-MEL-PAYLOAD-001-R1-validation.md#reproduction-and-root-cause).
This run did not record the expected/actual counts or TIDs, so it does not
establish the cause of this specific mismatch or prove a worker leak. It
did not emit a sanitizer diagnostic. No test was retried, and the failure
blocks full R1 qualification and delivery.

The separate [QA-005-R2 investigation](GIGE-MEL-QA-005-R2-validation.md)
addresses the transport test's count-only observation without replacing the
original failed lane or reclassifying this campaign as a pass.
The [integrated R1/R2 campaign](GIGE-MEL-QA-005-R2-validation.md#integrated-qualification)
passed Clang Debug 78/78 on `3e3b479` and repeated the focused idle-heartbeat
regressions and full ownership contracts. The original 230 stress attempts
belong only to `4e8c518`.