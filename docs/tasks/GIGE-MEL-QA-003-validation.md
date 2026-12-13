# GIGE-MEL-QA-003 — Unsuppressed software Aravis qualification: validation

Design: [GIGE-MEL-QA-003 design](GIGE-MEL-QA-003-design.md).

## Campaign declaration

These campaigns are declared before any result is counted. They run on the
committed implementation (the "tested commit" recorded below). They are
serial, and UDP 3956 is never shared, including across runner invocations
(the runner's `flock` and port checks). Every run is retained. Failures are
recorded with their reason and are not retried until a success can be
counted.

| Campaign | Build | Executions | Pass criterion |
| --- | --- | ---: | --- |
| M: complete software matrix | `build/qa003/build/sw-tsan` (`GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE=ON`, `GIGE_MEL_SANITIZERS=thread`, instrumented prefix) | 3 complete serial executions of all 13 targets (39 runner invocations, E3 in each loopback run) | Every run is admitted and reaches `stage=complete`, with zero sanitizer reports in any process and 11 individually qualified E3 native children per loopback run |
| R: child-race control | scratch `build/qa003/build/control-race` | 10 | Every run is admitted (root and diagnostic), executes, and is rejected for the capture child's TSan report |
| T: child-timeout control | scratch `build/qa003/build/control-hang` | 5 | Every run is rejected for the timeout. The collector-launched diagnostic and its grandchild are terminated and reaped, UDP 3956 is free, and no run directory remains |

Campaign results are recorded in the sections that follow.
