# GIGE-MEL-QA-003-R1 — Bounded process-tree cleanup: validation

Design: [GIGE-MEL-QA-003-R1 design](GIGE-MEL-QA-003-R1-design.md). Corrects
[QA-003](GIGE-MEL-QA-003-validation.md) in PR #81.

## Campaign declaration

These campaigns are declared before any result is counted. They run on the
committed correction (the "tested commit" below), serially. UDP 3956 is
serialized by the runner's `flock` and port checks. They reuse two things,
neither rebuilt:

- the verified instrumented prefix `build/qa001/ext/prefix-tsan-script`;
- the unchanged QA-003 executables, which are byte-identical to the QA-003
  qualification (SHA-256 re-checked).

Every run is retained. Failures are recorded with their reason and are not
retried before counting. The script is `build/qa003-r1/scripts/campaign.sh`.

| Campaign | Build | Executions | Pass criterion |
| --- | --- | ---: | --- |
| M: complete software matrix | `build/qa003/build/sw-tsan` | 3 × 13 targets (39 invocations, E3 in each loopback run) | Every run is admitted, `stage=complete` and `cleanup.complete`. Zero sanitizer reports in any process; 11 qualified E3 native children per loopback run; the selected-timing analyzer `validated` within its deadline, with identities recorded |
| T: collector-child timeout control | scratch `build/qa003/build/control-hang` | 3 | Rejected for the timeout with `cleanup.complete`. The root is reaped by `Popen`; the hung capture child and its grandchild are escalated to `SIGKILL` and reaped as adopted members. No native, collector or temporary tree remains; UDP 3956 is free; all evidence is retained |
| R: collector-child race control | scratch `build/qa003/build/control-race` | 3 | Admitted, executed, and rejected for the capture child's TSan report, with `cleanup.complete` |
| Q: focused QA-001/QA-002 regression | QA-002 `sw-tsan`/`negctl-tsan`; QA-001-R1 `repro-tsan` | fixture 3, direct-revoke control 3, open-close 3, cancel-join 3, project-race control 3 | Positives `complete`; controls rejected for their TSan report |

Also counted, at the tested commit:

- the complete runner guard suite (compiled ELF controls included, none
  skipped);
- the evidence collector and timing analyzer tests;
- the SDK-free development CTest;
- the documentation build and integrity checks.

## Original defect against the reviewed implementation

Shown before any corrected result was counted. Both demonstrations used
`build/qa003-r1/reviewed/instrumented_tsan_lane.py`, which is `git show
a807d1d:scripts/instrumented_tsan_lane.py` (SHA-256 `3a855d4d…f7b`,
identical to the reviewed file). Each ran under an independent outer
watchdog (`build/qa003-r1/demo/watchdog.py`). The watchdog runs the
demonstration in its own session, kills it on expiry, and then reports and
removes every process the demonstration recorded or left in its session.
All processes are harmless sleepers.

The recorded demonstration is `build/qa003-r1/demo/final/run.sh`. It ran
serially: the reviewed file first, then the corrected working tree (runner
SHA-256 `2c10b84d…a9c`, the code committed as the tested commit). Results:

| Demonstration | Root | Deadline / watchdog | Reviewed `a807d1d` | Corrected |
| --- | --- | --- | --- | --- |
| `root_cleanup_demo.py root-ignores-term` (`execute()` directly) | Python, ignores `SIGTERM`, no descendants | 1 s / 20 s | **`execute()` never returned.** The watchdog expired at 20.004 s, and the root was still alive (state `S`) until the watchdog killed it | `execute()` returned in 3.17 s (watchdog elapsed time): timeout; root signals `[15, 9]`, `killed (SIGKILL)`, return code −9, reaped by `Popen`; `complete` |
| `root_cleanup_demo.py root-with-children` | as above, plus a child that exits on `SIGTERM` | 1 s / 20 s | **Never returned.** The watchdog expired at 20.004 s; the root was alive and its child was a zombie never reaped | Returned within 3.17 s: root reaped by `Popen`; child terminated and reaped; `complete` |
| `compiled_root_demo.py`, mode `ignore-term` (`run()` on the guard suite's compiled TSan probe) | instrumented ELF, ignores `SIGTERM` | 2 s / 25 s | **`run()` never returned.** The watchdog expired at 25.004 s. The root (`SigIgn` `0x4007`, which includes `SIGTERM`) was left as an orphan (parent 2200, the session manager). Its work area was stranded in `/tmp` and moved to `stranded-gige-tsan-lane-_f4p_slr/`. Both were retained and then removed | `run()` returned in 4.11 s: rejected, `timed out after 2 s; terminated 1 descendant process(es): … lane_probe ignore-term; root killed (SIGKILL), tree retired in 2.075 s`. Work area copied and removed; no process left |
| `compiled_root_demo.py`, mode `stubborn` (root plus an own-session grandchild, both ignoring `SIGTERM`) | as above | 2 s / 25 s | Returned in 4.17 s and rejected. Because the grandchild survived the grace, the reviewed runner ran its `SIGKILL` pass over every member, which included the root | Returned in 4.10 s: root `killed (SIGKILL)` and reaped by `Popen`; grandchild escalated and reaped; `complete` |

The `stubborn` row shows why the defect is not visible when a descendant
outlives `SIGTERM`. The reviewed runner hangs exactly when the root is the
only process to survive `SIGTERM`: its completion check ignored the root, so
it never reached the `SIGKILL` pass. Both shapes are now compiled guard tests.

The first ad hoc runs of the same demonstrations gave the same results.
Those are `demo/{reviewed,try}-*.log` and `demo/compiled-{reviewed,corrected}.log`;
the reviewed compiled run also stranded `/tmp/gige-tsan-lane-wg1swium` and an
orphaned root, both retained under `demo/compiled-reviewed/`.

## Identities

- **Reviewed:** `a807d1d92fd72ac0fe9403272d874c06d77f29cd` (PR #81 head at
  review), with base `origin/main` = `b7ad5661b1047429ec2161200cfac2927c6fd739`.
- **Tested commit:** the R1 correction commit recorded in
  [Final source](#final-source). The worktree had no tracked changes during
  the campaigns.
- **Host, TSan runtime, instrumented prefix:** unchanged from
  [QA-003](GIGE-MEL-QA-003-validation.md#identities). The prefix was not
  rebuilt, and the runner re-verified its library digests for every process.
- **Executables:** the QA-003 builds were reused. Reconfiguring
  `build/qa003/build/sw-tsan` after the `CMakeLists.txt` timeout change
  rebuilt no target. `aravis_multistream_contract_tests`,
  `aravis_gige_loopback_contract_tests` and `gige_mel_aravis_diagnostic` are
  byte-identical to the QA-003 qualification
  (`build/qa003-r1/logs/sw-tsan-before.sha`), and each runner record checks
  every executable SHA-256 again.

Retained evidence lives under `build/qa003-r1/` and is not committed:

- `reviewed/`: the reviewed runner;
- `demo/`: the defect demonstrations and the outer watchdog;
- `qual/`: the declared campaigns;
- `trial/`: pre-declaration trials;
- `explore/`;
- `logs/`: the guard logs and builds;
- `scripts/`.
