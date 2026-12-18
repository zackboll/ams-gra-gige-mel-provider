# GIGE-MEL-QA-005-R2 validation

## Baseline and investigation

- PR #89 reviewed and pushed: `9ad291fd327e46e4ccf7223aec54c480fd0889b0`,
  tree `0c185a300a3cf40c51f53f911c47b8a68154ee53`.
- R1 corrected: `4e8c518831ba9046a1ed49f733184fb7157a91b6`,
  tree `f652ae93b9d779363be9a0e21ab4aca656ee4b99`.
- Local R1 results: `81d2ee5ffa5b86c9b6eb65fdd66f3f0f054937e9`,
  tree `165210860d79ccfb91a6dcd7cbeab95fcbcb15d7`.
- Refreshed main: `9c67d674ae9b0ac8157777a0841c9c9762680293`,
  tree `e19c938f1f0657c0516297fb4cecf838614b1ee5`.
- Integrated R1/R2 implementation and qualified source:
  `3e3b4794526df218b0336bc59955ebfa8640977d`,
  tree `09f4749002c2cfe940fb797769fbc8abab4934c1`.

The [original QA-005 qualification](GIGE-MEL-QA-005-validation.md#committed-source-qualification)
covers the production scheduler synchronization correction. The [R1 record](GIGE-MEL-QA-005-R1-validation.md)
separately covers the test-only idle-heartbeat synchronization correction:
both reviewed policies expired with `control_lost` and one loss, while the
corrected observer saw the gate and released once with zero losses.

R1 Clang Debug failed 77/78 (CTest exit 8, verifier exit 1) at
`controlled_gvcp_tests.cpp:379`; `gvcp_single_owner` passed. The failing
transport test blob `5aa3fe47daad2c3d90d2ad6d6b79e8ce02d2dd71` is identical
across the three branch revisions above. R1 logs and their hashes are
retained unchanged; see `build/qa005-r2/investigation/r1-evidence.sha256`.

The client owns one socket and creates no worker; the fixture owns two
sockets and joins its worker before closing either. The concurrent calls
also join, but the original count baseline was sampled *after* those joins.
The test did not record TIDs, distinguish join from kernel task unlinking,
or require a pre-fixture baseline at the affected boundary. The related
[PAYLOAD-001-R1 investigation](GIGE-MEL-PAYLOAD-001-R1-validation.md#reproduction-and-root-cause)
already measured the kernel observation gap. An independent 4,000-join Clang
probe for R2 observed 44 residual task entries (maximum observed 11 µs).
This establishes the mechanism on this host, not its occurrence in the
historical Clang execution. The exact historical failure was not reproduced.
There is no evidence of a production worker leak in that log.

## Deterministic checks

GCC Debug development controls rejected an unjoined fixture worker with the
correct FD count, a retained client socket with the correct TID set, and a
real unexpected TID despite equal counts. Exception unwinding restored the
original baseline in each case. Scripted observations passed a known joined
TID followed by the expected set and returned a persistent joined TID at the
20 ms bound. The focused parser, loopback and full ownership CTests passed
3/3 in development. Logs are under `build/qa005-r2/development/`.

## Integrated qualification

The serial committed-source campaign (PID 613794) ran from the clean
detached worktree `build/qa005-r2/final-src/`. Its evidence is under
`build/qa005-r2/final/`: `logs/chain.log` recorded `CHAIN_DONE` at
2026-12-18 02:24:24−05:00; `logs/verification.exit` is **0** and the verifier
reported no issues. No lane was rerun. Debian 13 x86-64, Linux 6.12.122,
GCC 14.2.0-19, Clang 19.1.7 and CMake 3.31.6 were recorded. ASan used leak
detection; ASan, UBSan and TSan halted on error. The instrumented matrix
ran with its separate unsuppressed runner.

### Focused and repeated qualification

| Controlled GVCP loopback configuration | First attempts passed |
| --- | ---: |
| GCC Debug | 30/30 |
| GCC Release | 30/30 |
| Clang Debug | 100/100 |
| GCC ASan/UBSan | 50/50 |
| GCC TSan | 50/50 |
| Clang Debug under bounded host load | 30/30 |

All 290 attempt logs and exit/host ledgers are retained under `stress/`.
Every attempt exited zero, checked immediate descriptor retirement and
exact final task sets, and emitted the retirement and negative-control
completion markers. No hangs or unexpected sanitizer or cleanup reports
were found. The host-load leg used one roughly 70%-duty worker on CPU 10,
bounded to 240 s, with test affinity on CPUs 10–11. The observed one-minute
load average ranged from 12.59 to 15.19.

The original 230 ownership stress attempts remain R1 evidence at
`4e8c518831ba9046a1ed49f733184fb7157a91b6`, not integrated-revision results.
R2 extracts the owner's 20 ms observation loop into the shared header and
tightens the runtime warm-up check; the R1 scheduling gate is unchanged.
All eight full integrated CTest suites passed `gvcp_single_owner` and
`controlled_gvcp_loopback`. In addition, the focused R1 runs on GCC Debug,
ASan/UBSan and TSan each exited zero and verified both policies: final
heartbeat completed before the boundary, owner still `Owned` at the gate,
one release, zero losses, and worker/fixture/socket retirement. See
`logs/focused-{dev,asan,tsan}.log` and the companion exit files.

### Full local results

| Gate | Actual result |
| --- | --- |
| SDK-free GCC Debug, GCC Release, Clang Debug, ASan/UBSan, TSan | 78/78 each, exit 0 |
| Stock Aravis 0.8.36 Debug and ASan/UBSan | 91/91 each, exit 0 |
| Stock Aravis with native factory | 94/94, exit 0; `native_deployment_image_agreements` passed |
| Instrumented Aravis TSan | 14/14, exit 0, zero reports or suppression units; cleanup and retention complete; `native-deployment-image-agreements` passed |
| Matrix evidence manifest | Verified 143 files, 138,575,567 bytes; manifest SHA-256 `c4b6a083d4da50facd56d4c3c5e598dc0744b8b52d0d4c668f270ea132809291` |
| Installed SDK-free consumers and relocated native installation | Both passed, exit 0; relocated exported-factory admission passed |
| Documentation | Exit 0; 1,195 HTML pages and 124 source browsers; one Doxygen `with_registers` matching warning retained |
| Traceability and integrity | Exit 0: 125 upstream declaration dispositions, 98 evidence entries and 5 index negative controls at the qualified commit, 120 pinned upstream files, 2 pinned JSON files, proprietary-content/history, whitespace and scope guards |
| Qualification infrastructure | All exit 0: instrumented lane (85), matrix (49), supervision (8), cleanup (15), publication (15), proprietary guard (2) |

The prior R1 Clang test log, CTest `LastTest.log`, and verifier log all
matched their saved SHA-256 hashes on delivery verification. The failed R1
campaign and the original QA-005 campaign were not modified or relabeled.

No production source changed in R1 or R2 relative to the reviewed QA-005
HEAD. Heartbeat policy, budgets, dependencies, deployment behavior, CTest
registrations, the matrix and sanitizer settings are unchanged. The results
commit is Markdown-only; executable and build inputs remain identical to
the qualified revision. This is local loopback/native-software evidence,
not a hard real-time guarantee or physical-camera qualification. Neither
the post-join probe nor the integrated pass identifies what caused the
historical mismatch.