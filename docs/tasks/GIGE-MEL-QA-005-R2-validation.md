# GIGE-MEL-QA-005-R2 validation

## Baseline and investigation

- PR #89 reviewed and pushed: `9ad291fd327e46e4ccf7223aec54c480fd0889b0`,
  tree `0c185a300a3cf40c51f53f911c47b8a68154ee53`.
- R1 corrected: `4e8c518831ba9046a1ed49f733184fb7157a91b6`,
  tree `f652ae93b9d779363be9a0e21ab4aca656ee4b99`.
- Local R1 results: `81d2ee5ffa5b86c9b6eb65fdd66f3f0f054937e9`,
  tree `165210860d79ccfb91a6dcd7cbeab95fcbcb15d7`.
- Refreshed main: `9c67d674ae9b0ac8157777a0841c9c9762680293`.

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

The committed-source campaign and verifier have separate evidence under
`build/qa005-r2/final/`. R1's 230 stress results remain valid for the R1
revision only: R2 shares the owner test's retirement loop and tightens its
warm-up check. Integrated acceptance therefore re-exercises the focused
R1 gate under GCC Debug, ASan/UBSan and TSan, the complete owner contracts
in all full suites, and the R2 transport loopback stress.

R2 changes only test code and documentation. No production behavior,
policy, budget, pins, registrations, matrix, or sanitizer settings change.