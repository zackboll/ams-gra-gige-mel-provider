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
- **Tested commit:** `47b98fd970d6cb2ea2e131c5a95a142686560bc2`
  (tree `73de131684bd71a00c37d86c4df1314299803dfd`).
  - At the session start the worktree had no tracked changes (`dirty=0`).
  - During the campaigns, only this record and
    `docs/qualification-evidence.md` were edited, which explains the `dirty=2`
    in the campaign's end line. No script, test or build file differs from the
    tested commit.
  - Runner SHA-256 `2c10b84da8f8…`; compatibility script SHA-256
    `549cd79b7e7f…`. Both were recorded at the start and end of the campaign.
  - Later commits change documentation only (see [Final source](#final-source)).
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

## Exact commands

- **Session:** `build/qa003-r1/scripts/session.sh`, started 2026-12-13T18:47Z
  on the tested commit. It runs serially:
  1. the guard suite under the outer watchdog;
  2. `campaign.sh`;
  3. the evidence-collector and timing-analyzer tests;
  4. the SDK-free development CTest.
- **Runner invocation:** each one uses the QA-003 command form
  (`build/qa003/scripts/matrix.sh`):

  ```sh
  python3 -B scripts/instrumented_tsan_lane.py --target TARGET \
    --executable BUILD/EXECUTABLE --prefix build/qa001/ext/prefix-tsan-script \
    --log OUT/TARGET.log --record OUT/TARGET.json
  ```
- **After each matrix, control and the regression:** `campaign.sh` records
  any process running from `build/qa003/build/` (counted by `/proc/*/exe`),
  any collector, UDP 3956 holders, and `/tmp/gige-tsan-lane-*`,
  `gige-mel-evidence-*` and `gige-timing-compat-*` trees
  (`qual/cleanup.log`).

## Campaign M: complete software matrix

`qual/matrix-{1,2,3}`: **39/39 PASS**, every run admitted and
`stage=complete`.

- **Reports:** zero sanitizer reports in any root, child log or collector
  stream.
- **Cleanup:** every record has `cleanup.complete = true`. The root
  `exited before cleanup` and was reaped by `Popen`. Nothing was signalled,
  nothing was adopted and nothing survived. Retirement took at most 0.047 s.
  Every work area was copied to `L.children/` and then removed.
- **Full loopback, E3 included:** 96.0, 96.2 and 96.0 s, each with 11/11 E3
  native diagnostics individually qualified (33/33 in total) and 3
  orchestration invocations recorded.
- **Selected timing:** the analyzer ran under
  `/home/zboll/.local/bin/python3.13` (SHA-256 `6e9b7d27499f…`, the build's
  `_Python3_EXECUTABLE`):
  - outcome `validated` 3/3 in 0.028, 0.027 and 0.029 s, against its 15 s
    deadline;
  - recorded as uninstrumented orchestration, together with the
    compatibility script `549cd79b…`, the analyzer `de9a0be1…`, and its argv
    and status.
- **State after each matrix:** no native process, no collector, UDP 3956
  free, no temporary tree.

## Campaign T: collector-child timeout control

`qual/hang-{1,2,3}`, using the same scratch control build as QA-003
(`build/qa003/build/control-hang`; `capture()` ignores `SIGTERM` and forks a
grandchild into its own process group). **3/3 rejected** at stage
`execution`:

> `timed out after 60 s; terminated 4 descendant process(es): …/aravis_gige_loopback_contract_tests; root terminated (SIGTERM), tree retired in 2.071 s`

| Run | Runner wall time | Root | Signalled (signals) | Adopted / reaped by runner | `SIGKILL` at | Retired in | Survivors |
| --- | ---: | --- | --- | --- | ---: | ---: | ---: |
| hang-1 | 62.08 s | `terminated (SIGTERM)`, −15, reaped by `Popen` | root `[15]`, collector `[15]`, capture `[15, 9]`, grandchild `[15, 9]` | 3 / 3 | 2.014 s | 2.071 s | 0 |
| hang-2 | 62.09 s | same | same | 3 / 3 | 2.019 s | 2.075 s | 0 |
| hang-3 | 62.08 s | same | same | 3 / 3 | 2.015 s | 2.070 s | 0 |

The hung capture child and its grandchild ignore `SIGTERM`. They were
escalated to `SIGKILL` at the end of the grace and reaped by PID as adopted
members. The collector was also adopted and reaped. In each run:

- the root output, 12 loader traces and the complete work area were
  retained (`L`, `L.ld.*`, `L.children/` with `records/`, `traces/`, `tmp/`
  and `root-output.txt`), and the work area was then removed;
- UDP 3956 was free;
- `qual/cleanup.log` shows no native process, collector or temporary tree.

## Campaign R: collector-child race control

`qual/race-{1,2,3}` (scratch `build/qa003/build/control-race`). **3/3
admitted, executed and rejected** at stage `child-processes` for the capture
child's own report:

> `native child capture.stderr.txt: sanitizer/runtime diagnostic: WARNING: ThreadSanitizer: data race (pid=…)`

The runs took 39.7, 40.0 and 39.9 s. The root exited 1 (E3 failed) and was
reaped by `Popen`. Cleanup was complete with nothing to signal, and the
evidence was retained. The state afterwards was clean.

## Campaign Q: focused QA-001 / QA-002 runner regression

`qual/regression/`. The shared runner changed, so the earlier targets were
rerun with their existing QA-001-R1 and QA-002 builds:

| Target | Build | Result |
| --- | --- | --- |
| `aravis-loopback-fixture` (QA-002) | `build/qa003/build/sw-tsan` | **3/3 PASS** (`complete`) |
| `control-aravis-loopback-direct-revoke` (QA-002 control) | `build/qa002/build/negctl-tsan` | **3/3 rejected** at `functional-output` for the TSan report |
| `aravis-open-close` (QA-001) | `build/qa001-r1/build/repro-tsan` | **3/3 PASS** |
| `glib-cancel-join` (QA-001) | same | **3/3 PASS** |
| `control-aravis-project-race` (QA-001 control) | same | **3/3 rejected** at `functional-output` for the TSan report |

All 15 records have `cleanup.complete`, the root reaped by `Popen`, nothing
signalled, and the work area copied and then removed. The state afterwards
was clean.

## Guard, unit and ordinary regression

At the tested commit (`logs/tested/`):

- **Runner guard suite** (`tests/instrumented_tsan_lane_tests.py`, which
  loads `instrumented_tsan_lane_cleanup_tests.py`): **80/80 OK, none skipped**
  in 31.2 s, under the outer watchdog (170 s; did not expire; no process left
  in its session). This is the 63 QA-003 cases unchanged, plus:
  - 14 SDK-free R1 cases: 8 process-tree, 3 retention and 3 analyzer;
  - 3 compiled ELF R1 cases.
- **Evidence collector tests:** 19/19. **Timing analyzer tests:** 11/11.
- **SDK-free development CTest** (`build/qa003-r1/build/dev`: Debug,
  `GIGE_MEL_TEST_CONTROL_AUTHORITY=ON`): **71/71**. This includes
  `instrumented_tsan_lane_guard` at 31.6 s under its 120 s CTest timeout.

The same guard suite also passed on the pre-commit working tree (identical
code), 80/80, in 31.1 s (`logs/guard-precommit.log`). Pre-declaration guard
trials are retained as `logs/guard-try*.log`. Earlier trials had two
problems, both fixed before the tested commit and before any count:

- deliberate failures without `--log` kept their work areas in `/tmp`, which
  is the new retention behavior working as designed;
- one test left an unreaped root.

The guard suite now gives those runs a test-owned temporary directory, and
the test reaps its root through `Popen`.

**Documentation and integrity checks**, run on the final documentation:

- pinned Doxygen 1.14.0 site build with `check_docs.py`: 1149 HTML pages, 50
  authored pages and 2 navigation negative controls, passed;
- `check_qualification_evidence.py`: 78 entries, including links and anchors;
- `vendor_upstream.py --verify`: 120 pinned files;
- `verify_json.py`;
- `check_proprietary.py`: 617 entries;
- `check_mel_traceability.py`;
- `git diff --check`.

**Hosted CI at the tested commit `47b98fd`.** All configured jobs passed:

- C++ provider, push `49149007223` and pull request `49149012233`: g++ dev
  and release, clang++ dev, ASan, TSan;
- C++ documentation `49149011928`.

The hosted TSan job is the ordinary stock-library configuration, not this
lane.

## Pre-declaration trials (retained, not counted)

- **`trial/hang-1`:** one timeout control with the corrected runner before
  the commit (same code). It was rejected for the timeout; the root was
  `terminated (SIGTERM)` and reaped by `Popen`; the capture child and
  grandchild got `[15, 9]`; cleanup was complete; the state was clean.
- **`explore/`:** one `aravis-selected-timing` run on the corrected working
  tree. Its first attempt was refused at admission because the reconfigure
  triggered by `CMakeLists.txt` had not run yet (`build.ninja older than
  CMakeLists.txt`). After the reconfigure, which rebuilt nothing, it passed,
  with the analyzer `validated`.
- **Demonstration runs:** see [Original defect](#original-defect-against-the-reviewed-implementation).

## Remaining limits

- **Linux-specific membership.** Membership relies on child-subreaper
  adoption and `/proc` parentage. A process that leaves the tree without being
  re-parented to the runner (for example a double fork under another
  subreaper) is not a member. The post-run checks for native processes,
  collectors, the port and temporary trees cover the qualified targets.
- **pidfd signalling** needs Linux 5.3+ and Python 3.9+. Both hold on the
  qualification host (Linux 6.12, Python 3.13) and on the hosted runners.
- **Worst case per run:** the deadline plus `CLEANUP_BOUND` (15 s), plus the
  existing 5 s port check. A root that survives `SIGKILL` (uninterruptible
  sleep) is reported and rejected, not waited for.
- Every QA-003 limit still applies: ordinary suites and the physical-camera
  test keep their suppressions; only Aravis/GLib are instrumented; Python
  orchestration is not instrumented; hosted CI has not adopted the lane.

## Disposition

The reviewed defect was demonstrated against `a807d1d` and corrected:

- every wait is bounded;
- the root is escalated and reaped through `Popen`;
- adopted descendants are reaped;
- incomplete retirement and cleanup errors are rejected explicitly;
- unrelated processes are untouched;
- failure evidence is retained on every path;
- the selected-timing analyzer has a documented deadline and is recorded as
  uninstrumented orchestration.

At tested commit `47b98fd`:

- Campaign M: 39/39, with 0 reports and 33/33 E3 children.
- Campaign T: 3/3 rejected, with complete retirement.
- Campaign R: 3/3 rejected for the child report.
- Campaign Q: as declared.
- Guard 80/80; unit tests; SDK-free 71/71.

The instrumented-dependency software Aravis qualification of QA-003 holds at
the corrected runner.

## Final source

- **Tested commit:** `47b98fd970d6cb2ea2e131c5a95a142686560bc2`.
- **The commit after it:** changes **only** this record and
  `docs/qualification-evidence.md`. No code, build or test file changed after
  the tested commit. The final head is recorded in the pull request.

Local disposition: **READY_FOR_INDEPENDENT_REVIEW**.
