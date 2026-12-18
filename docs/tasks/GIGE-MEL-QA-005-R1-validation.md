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

Focused runs, stress ledgers and the full serial campaign have separate
evidence under `build/qa005-r1/final/`. The original QA-005 qualification
does not close the R1 finding.