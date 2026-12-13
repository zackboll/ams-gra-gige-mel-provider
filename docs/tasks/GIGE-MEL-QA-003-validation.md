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

## Identities

- **Starting point:** `origin/main` = `b7ad5661b1047429ec2161200cfac2927c6fd739`
  (tree `ad57c3054c4308f50eafe1a0b4c7621d8372fd4f`), fetched 2026-12-13. This
  matches the expected baseline (PR #80 merged, with QA-001, QA-001-R1 and
  QA-002). No reconciliation was needed. Existing worktrees, dependency
  builds and retained evidence under `build/qa001/`, `build/qa001-r1/` and
  `build/qa002/` were left intact.
- **Tested commit:** `d4352134864f23677a881bed0250c5325165ebf0`
  (tree `17a54ff03b95bbc84c49fdcdd67ac17f82038130`). The worktree had no
  tracked changes during the campaign. Later commits change only this
  record and the evidence index (see [Final source](#final-source)).
- **Host:** Debian 13, Linux 6.12.121+deb13-amd64, glibc 2.41-12+deb13u6,
  GCC 14.2.0-19.
- **TSan runtime:** `/usr/lib/x86_64-linux-gnu/libtsan.so.2.0.0`, SHA-256
  `d4d8d0b7b10a25c6a129e8049cff0228fa53d16d7f6f86560ad9d215402530d4`. Every
  root and every native child loaded exactly this runtime.
- **Instrumented prefix:** `build/qa001/ext/prefix-tsan-script`, reused and
  not rebuilt. `PROVENANCE.txt` records GLib 2.84.4 (archive `8a9ea109…bb90`)
  and Aravis 0.8.36 (archive `246deaa0…51bf`), built with GCC 14.2.0. The
  library digests were re-verified against the files before the work. The
  runner verified them again for the root and for each native child in every
  run.

| Library | SHA-256 |
| --- | --- |
| `libaravis-0.8.so.0` | `72e53f007b95b29a369406bcdfb0fec7c0be53d7e7ff1bf55c86400de122ce6a` |
| `libglib-2.0.so.0` | `51b3aaf5ae22bfe7b94eb174b30727cb93379fb1fa6c788c665562dd757c266f` |
| `libgio-2.0.so.0` | `539dae9bbeef7903a945fbcb72ee30075ccf7e9b97be9d96da9f224cf59962ab` |
| `libgobject-2.0.so.0` | `6665bf57efdbe3bf4d4a6f5c06e955199d384c4686e8684b297c51579952f30c` |
| `libgmodule-2.0.so.0` | `b3e41633fc072848028739a4f5097793a5524b429f586d1bdb45c653b95ebea1` |

**Qualification build.** `build/qa003/build/sw-tsan` was configured from this
repository (`build/qa003/scripts/build_sw.sh`):

- Debug, `/usr/bin/c++`, Ninja, `GIGE_MEL_SANITIZERS=thread`;
- `GIGE_MEL_BUILD_ARAVIS=ON`, `GIGE_MEL_BUILD_PLEORA=OFF`;
- `GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE=ON`;
- `GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK=ON` (for the QA-002 regression);
- `PKG_CONFIG_PATH` set to the prefix.

`nm` shows no defined `__tsan_default_suppressions` in any of the ten test,
diagnostic and QA-002 executables. The build graph names neither
suppression unit.

| Executable (tested build) | SHA-256 |
| --- | --- |
| `aravis_adapter_tests` | `54a833403e37187dd3be80ea19062a42164c076fbdce30d8f92b43f47e78530f` |
| `aravis_register_tests` | `617a7b9b7292d21b463c118f32964635e5b87b7ada38cc9baa9023ae645f75cd` |
| `aravis_embedding_probe` | `12501d03fe4f498f85b0fe87ca83dd33e6183f43f1eb408c765c6af0ae8cc86e` |
| `aravis_stream_contract_tests` | `516f4082b3566de74b2fd7308b6e37cb9d8bcc6de188ce599302bd32f12d0f34` |
| `aravis_mono12_tests` | `5644ea1d2b1194f99422fb2ac649ab8635b27184c144c0d0bd7cffbb5325d53b` |
| `aravis_timestamp_contract_tests` | `8da99729673361a0bba3ed79800d9eb93dd1076eeae677fab61083d71f51732b` |
| `aravis_gige_loopback_contract_tests` | `0c283ff4e7927585f56a38071f060bb9281fa7d9643bee94e85b74ae349f258a` |
| `aravis_multistream_contract_tests` | `7338af84d20a8fecf7a7923f8d8df91a88624f71f4662c6f2d2225b3fdf6ab16` |
| `gige_mel_aravis_diagnostic` | `2029736ffcb9167841fe6189f4203dc4968973bb51d5c05149a2dbb82e753c69` |

Orchestration identities, recorded per run and not instrumented:

- interpreter `/home/zboll/.local/bin/python3.13` (from the trusted
  `_Python3_EXECUTABLE`), SHA-256 `6e9b7d27499f…`;
- `scripts/aravis_evidence.py` at the tested commit, SHA-256 `9aa51dec3617…`.

Retained evidence lives under `build/qa003/` and is not committed:

- `qual/`: the declared campaigns;
- `trial/`: pre-declaration trials;
- `explore/`: exploratory runs;
- `logs/`: builds, ordinary suites, the guard log and control diffs;
- `scripts/`: every script used.

## Exact qualification command

One runner invocation per target, serial (`build/qa003/scripts/matrix.sh`):

```sh
python3 -B scripts/instrumented_tsan_lane.py --target TARGET \
  --executable build/qa003/build/sw-tsan/EXECUTABLE \
  --prefix build/qa001/ext/prefix-tsan-script --log OUT/TARGET.log --record OUT/TARGET.json
```

`TARGET`/`EXECUTABLE` takes the 13 pairs of the design matrix in CTest order.
The declared campaign is `build/qa003/scripts/campaign.sh`. It was started by
`build/qa003/scripts/session.sh` after rebuilding the trees at the tested
commit.

## Campaign M: complete software matrix

Run from 2026-12-13T04:58Z: `qual/matrix-1`, `qual/matrix-2` and
`qual/matrix-3`.

| Execution | Runner verdicts | `stage=complete` | Sanitizer reports (all processes) | E3 native children qualified | Descendants terminated by cleanup |
| --- | ---: | ---: | ---: | ---: | ---: |
| matrix-1 | **13/13 PASS** | 13 | **0** | 11/11 | 0 |
| matrix-2 | **13/13 PASS** | 13 | **0** | 11/11 | 0 |
| matrix-3 | **13/13 PASS** | 13 | **0** | 11/11 | 0 |

**Totals.**

- 39/39 runner invocations passed.
- Every registered software test equivalent passed three times.
- **72 native processes** were each individually admitted or qualified: 39
  roots plus 33 E3 diagnostics.
- 9 Python tool invocations were recorded as uninstrumented orchestration.
- No other process ran: every loader trace belonged to a planned PID.

**Child-process times** (from the records):

- full loopback with E3: 93.74–94.01 s;
- default multistream: 20.56 s;
- selected timing: 17.51 s;
- timestamp contract: 4.54–4.55 s;
- every other target: under 6 s.

### What every record verified

For each **root process**:

- the executable SHA-256 was the same at admission and after the run;
- all project units were instrumented and `main` calls `__tsan_func_entry`;
- the CMake/Ninja tree was trusted and current. The BUILD_ALWAYS profile
  sub-builds reported no work;
- the program in the loader trace was the admitted inode;
- exactly one TSan runtime, the PROVENANCE one, was loaded;
- every interposable hook was bound to the runtime;
- the effective flags were `halt_on_error=true`, `report_bugs=true`,
  `exitcode=66`, `suppressions=` (empty) and
  `ignore_noninstrumented_modules=false`, among the full approved set;
- each of the five fingerprinted prefix libraries was loaded exactly once,
  from the prefix;
- the loaded objects passed the hook audit. For the loopback root, 16 objects
  were audited, including the instrumented `libgige_mel_provider.so.0.1.0`;
- the output matched exactly: every path marker exactly once and **in
  declared order**, a single completion line as the final line, and only the
  allowed other lines;
- single-process targets launched nothing else;
- UDP 3956 was free before and after the run.

For the **full loopback target**, the 21 PASS lines were T, A, B, C, C2,
D1, D2, E1, E2, **E3**, M1, M2, L, R, Q1–Q6 and S, followed by
`QA003_LOOPBACK_COMPLETE 20 transport scenarios (E3 included) and 1 socket-audit case`.
Q1 heartbeat detection took 810–811 ms. E3 printed its unchanged evidence
line: actual inspect, P5 every pixel, 8 schema-v2 frames, all hashes,
exclusive output and offline verification. Native control and stream were
released.

The diagnostic (`gige_mel_aravis_diagnostic`, 10 instrumented project units)
was admitted **before** execution and was unchanged after it.

**Per-child evidence.** Each of the 11 E3 native invocations, in every
execution, has its own entry in the record with:

- PID and argv equal to the plan;
- its own loader trace (program = admitted diagnostic);
- the PROVENANCE runtime;
- runtime-owned hook bindings;
- exactly one flag dump with the approved reporting set and empty
  `suppressions`;
- all five prefix libraries, fingerprinted;
- a loaded-object audit of 15 objects;
- its exit status and required output.

| Role | Exit | Required output | Discovery |
| --- | ---: | --- | --- |
| `help` | 0 | usage text | none |
| `help-restricted` | 0 | usage text | none |
| `invalid-missing-name` | 2 | missing IFNAME refusal | none |
| `invalid-empty-name` | 2 | missing IFNAME refusal | none |
| `invalid-repeated` | 2 | given more than once | none |
| `invalid-malformed` | 2 | malformed option | none |
| `nonexistent-interface` | 1 | interface does not exist | none |
| `wrong-device-id` | 1 | "no other device or alias was tried" | loopback only |
| `inspect` (collector) | 0 | `Device Aravis-Fake-GVTest via GigEVision (read-only inspection)` | loopback only |
| `capture` (collector) | 0 | `Captured device Aravis-Fake-GVTest: 64x48 Mono8` | loopback only |
| `time-probe` (collector) | 0 | `Observed 8 frame(s) from Aravis-Fake-GVTest via ArvGvDevice` | loopback only |

Orchestration, recorded with interpreter and script SHA-256 and
`tsan_instrumented=false`:

- `collect`: exit 0, `EVIDENCE_COLLECTED_AND_VERIFIED`, launched exactly the
  three diagnostics above;
- `collect-existing-output`: exit 1, `File exists`, launched none;
- `verify-offline`: exit 0, run after the bundle was moved and the simulator
  destroyed, launched none.

**Selected timing.** The runner created an empty directory for each run and
passed it as the final argument of `timing`. The native process exited 0 with
`ARAVIS_MULTISTREAM_COMPLETE timing (evidence directory)`. The shared
validation then checked all of the following:

- exactly `selected.jsonl`, `zero.jsonl` and `missing.jsonl`;
- analyzer exit 0;
- three unqualified sessions;
- six multipart/plain payloads with nine associated components;
- the exact unsigned value 18446744073709551606 and signed interval
  −18446744073709551606;
- frequency results (observed 10^9, observed 0, read failed);
- zero missing timestamps;
- per-payload identity and order;
- every GVSP path unverified.

Its summary line is stored as `post_validation` in each of the three records.

## Runner guard suite

`tests/instrumented_tsan_lane_tests.py` (the `instrumented_tsan_lane_guard`
CTest entry; timeout raised from 30 s to 60 s) was run directly at the tested
commit: **63/63 passed, none skipped**. Compiled ELF controls built with the
host g++/libtsan. Log: `build/qa003/logs/guard/guard.log`.

| Group | Cases | Status |
| --- | ---: | --- |
| QA-001-R1 output, runtime, dependency and compiled-ELF admission cases | 40 | unchanged; still pass |
| QA-002 loopback-contract cases (6 SDK-free, 1 compiled ELF) | 7 | unchanged; still pass |
| QA-003 `ScenarioOrderAndCoverageTests` | 5 | new |
| QA-003 `E3ChildPlanTests` (SDK-free synthetic E3 tree) | 9 | new |
| QA-003 compiled ELF: suppressed/uninstrumented diagnostic; process-tree timeout cleanup | 2 | new |

What the new cases establish:

- **Reordered loopback evidence is rejected.** Q1 and Q2 swapped with
  unchanged counts are rejected at position 14. E3 moved to the start is
  rejected at position 1. Missing, repeated and premature-completion
  rejection still holds for the full contract. The QA-002 19-scenario
  completion does not satisfy it.
- **Coverage reconciliation.** The guard parses
  `cmake/GigeMelAravis.cmake`. It requires exactly 13 non-hardware `aravis_*`
  registrations, each with one fixed target over 9 executables, the
  unsuppressed-software option and matching modes. The QA-002 focused target
  is unchanged.
- **A native child with external suppressions or disabled reporting is
  rejected** (`suppressions=/tmp/sdk.supp`, `report_bugs=false`), naming the
  child. Two concatenated flag dumps are refused, not parsed as one.
- **A child loading stock or misplaced dependencies is rejected**: stock
  GLib in time-probe, or Aravis missing in wrong-device-id.
- **A child whose suppression hook binds to a non-runtime object is
  rejected.**
- **Missing child evidence is rejected**: a missing loader trace, a missing
  launch record, missing collector records, or missing retained
  stdout/stderr.
- **A wrong child command or mode with plausible output is rejected**:
  wrong-device-id run as `inspect` of the real ID, `time-probe` with 4
  frames, another program, an extra unexamined process, or a repeated
  collection that launches diagnostics.
- **Refusal exits are accepted only for their declared case.** `--help` exit
  2, a refused capture, and discovery in a no-discovery case are all
  rejected.
- **A child sanitizer report rejects the run**, even when orchestration
  reports success: a report in `capture.stderr.txt`, or in a direct launch
  log.
- **Missing selected-timing analyzer validation is rejected**: an empty
  directory fails "exactly the three reports", and an unknown post-validation
  is refused.
- **Runner-owned variables cannot be inherited**
  (`GIGE_EVIDENCE_QUALIFICATION_RECORDS`, `ARV_DEBUG`).
- **An uninstrumented or embedded-suppression diagnostic is refused at
  admission**, before anything runs. Real ELF variants named
  `gige_mel_aravis_diagnostic` were used beside a clean root.
- **A timeout with an own-session, SIGTERM-ignoring grandchild** fails at
  `stage=execution`. The grandchild is recorded, terminated and reaped (no
  PID remains). An unrelated process, started earlier by the test process
  itself, survives.

`tests/aravis_evidence_tests.py` passes **19/19**, including the new case
showing that collector launch records are opt-in, written outside the bundle,
and leave the bundle file set and offline verification unchanged.
`tests/aravis_timing_analysis_test.py` passes **11/11**.

## Campaign R: deliberate child-race control

**What it is.** `build/qa003/src/control-race` is an untracked scratch copy of
the tested tree with **one** change, retained in
`build/qa003/logs/control-race.diff`. `capture()` in
`tools/aravis_diagnostic.cpp` first runs a two-thread write/write race on a
global. The race is ordered in time only by relaxed atomics, so TSan sees no
happens-before edge.

The copy was built with the qualification settings into
`build/qa003/build/control-race`:

- loopback root SHA-256 `fafea937e220…`;
- diagnostic SHA-256
  `cd12c28af3c421a6ed7ff40f764927baf4684004236141039593914be73a1b3f`.

The runner target is `control-aravis-loopback-child-race`. It uses the same
full-loopback contract with `negative_control` and `scratch_source` set.

| Runs | Admitted | Executed | Report | Runner verdict |
| ---: | --- | --- | --- | --- |
| 10 (`qual/race-01` … `race-10`) | 10/10: root **and** diagnostic passed full admission before execution | T–E2 passed; E3 ran the 8 direct diagnostics and the collector. The collector's `inspect` exited 0; `capture` was launched with its fixed argv | **10/10:** exactly one `WARNING: ThreadSanitizer: data race` in that capture child's own stderr. Write by the main thread in `qa003_race` (`aravis_diagnostic.cpp:184`, from `capture:190`); previous write by thread T1 at `:179`. The child exited 66 (the configured TSan exit code) | **10/10 REJECTED** at `stage=child-processes`, reason `native child capture.stderr.txt: sanitizer/runtime diagnostic: WARNING: ThreadSanitizer: data race`. 39.70–40.05 s each. No descendant needed termination; UDP 3956 was free |

**What it proves.** The race was detected, attributed and rejected inside a
**native grandchild** launched by the Python collector:

- the configuration gives that grandchild no suppression file and leaves
  reporting enabled;
- the runner examines the grandchild's own output, not just the parent's
  result;
- the rejection is caused by the report, not by admission, a timeout or a
  crash.

The loopback root correctly reported E3's collector failure, but the
rejection reason is the child report, found first by `scan_child_reports`.

**What it does not prove.** It does not show that every possible race in
the uninstrumented libraries named in [Remaining limits](#remaining-limits)
would be visible.

## Campaign T: collector-launched diagnostic timeout

**What it is.** `build/qa003/src/control-hang` is an untracked scratch copy
with **one** change (`build/qa003/logs/control-hang.diff`). In it,
`capture()` ignores `SIGTERM`, forks a grandchild into its own process group,
and pauses forever. It was built into `build/qa003/build/control-hang`:

- loopback root SHA-256 `658bd6e1f1a6…`;
- diagnostic SHA-256 `c1ee07312f0e1c3a…`.

The target is `control-aravis-loopback-child-timeout`. It uses a fixed 60 s
deadline, which is longer than the ~40 s needed to reach the capture.

The collector itself would only time out the capture after its own 120 s
bound, so the runner deadline fires first. Without the new cleanup, the
runner would kill only the root's process group. That would leave the
collector's own-session diagnostic, its grandchild and the run's temporary
tree behind.

| Runs | Verdict | Terminated and reaped (per run) | After every run |
| ---: | --- | --- | --- |
| 5 (`qual/hang-1` … `hang-5`) | **5/5 REJECTED** at `stage=execution`: `timed out after 60 s; terminated 4 descendant process(es)`. 62.09–62.16 s each | the loopback root, the first collector (`python3.13 … aravis_evidence.py collect`), the collector-launched `capture` diagnostic (own session) and its forked grandchild (own group) | no surviving diagnostic, collector or loopback process (`pgrep`); UDP 3956 unbound (`ss` and the runner's own check); no `/tmp/gige-tsan-lane-*` or `/tmp/gige-mel-evidence-*` directory (`build/qa003/qual/cleanup.log`) |

Evidence was retained from each run's partial E3 activity:

- the 8 direct-launch logs and the collector launch log;
- 12 loader traces;
- the collector records, showing `inspect` succeeded and `capture` started
  with the fixed argv;
- the incomplete bundle, under `L.children/tmp/`.

Nothing unrelated was signalled. The cleanup selects only descendants of the
runner that were not already its children before the run. The compiled-ELF
guard confirms that an earlier unrelated child of the same process survives.

**What it proves.** A hang in a collector-launched native diagnostic fails
qualification. Within a bounded time, the whole known process tree is
terminated and reaped, the GVCP port is free, and the partial evidence is
kept.

**Pre-declaration trials.** These are retained and not counted:

- `trial/ctl-hang` showed the same cleanup but left E3's temporary
  `/tmp/gige-mel-evidence-*` tree. That tree was moved to
  `trial/leftover/`. As a result the runner now points `TMPDIR` at the run's
  work area.
- `trial/ctl-hang2` passed every check.

## Focused QA-001 / QA-002 runner regression

The shared runner changed, so the earlier targets were rerun with the tested
runner (`qual/regression/`, serial, after the declared campaigns). The QA-002
focused target was rebuilt in the qualification tree. It is unchanged in
meaning: 19 transport scenarios with E3 excluded, plus the socket audit.

| Target | Executable | Runs | Outcome |
| --- | --- | ---: | --- |
| `aravis-loopback-fixture` (QA-002) | `qa003/build/sw-tsan/aravis_gige_loopback_unsuppressed_tests` (`e3c712a354b3…`) | 3 | **3/3 PASS**, 85.6 s each; now also under the declared-order check |
| `control-aravis-loopback-direct-revoke` (QA-002) | retained `qa002/build/negctl-tsan/…` (`77a2fbf9e041…`) | 3 | **3/3 admitted, run and REJECTED** at `stage=functional-output` for the intended `data race` report; the control remains effective |
| `aravis-open-close` (QA-001) | retained `qa001-r1/build/repro-tsan/aravis_gv_close` | 3 | **3/3 PASS** |
| `glib-cancel-join` (QA-001) | retained `qa001-r1/build/repro-tsan/glib_cancellable_lifetime` | 3 | **3/3 PASS** |
| `control-aravis-project-race` (QA-001-R1) | retained `qa001-r1/build/repro-tsan/aravis_gv_close` | 3 | **3/3 admitted, run and REJECTED** for the TSan report |

The Pleora-dependent `combined-cross-backend` target was not rerun. Its
contract and code path are unchanged, apart from the shared ordering check,
which the guard suite covers. No Pleora build is part of this task.

## Ordinary and related suites

The suites below run **with** their existing suppressions where they have
them, against stock Aravis 0.8.36 (`~/sdk/aravis-0.8.36`) and system GLib.
They are functional regression results, not unsuppressed coverage.

| Lane | Build (`build/qa003/build/…`) | At the tested source | Before the commit (working tree = tested code) |
| --- | --- | --- | --- |
| SDK-free development (no SDKs) | `dev`: Debug, `GIGE_MEL_TEST_CONTROL_AUTHORITY=ON` | **71/71** (14.0 s) | 71/71 |
| Complete Aravis CTest, Debug | `aravis-debug` | **84/84** (191.7 s), including `aravis_gige_loopback_contract` (E3 included) and `aravis_selected_timing` | 84/84 (192.1 s) |
| Complete Aravis CTest, GCC ASan/UBSan | `aravis-asan` | **84/84** (194.0 s) | 84/84 (194.7 s) |
| Stock-library TSan build of the ordinary configuration | `aravis-tsan-stock` | Built only. Each of the six executables defines `__tsan_default_suppressions` (1 each), and `GIGE_EVIDENCE_TSAN` is still defined. The ordinary configuration is unchanged | same |

Logs are in `build/qa003/logs/ordinary-tested/` and
`build/qa003/logs/ordinary-pre/`. During the "tested source" run, the
worktree's only tracked changes were uncommitted edits to this record and
`docs/qualification-evidence.md`.

The default build adds no Aravis option, so the SDK-free build and its 71
registrations are unchanged.

**Documentation and integrity checks**, run on the final documentation:

- pinned Doxygen 1.14.0 site build and `check_docs.py` site checks: 1149 HTML
  pages and 50 authored pages, passed;
- `check_qualification_evidence.py`: 77 entries;
- `vendor_upstream.py --verify`: 120 pinned files;
- `verify_json.py`;
- `check_proprietary.py`: 614 entries;
- `check_mel_traceability.py`;
- `git diff --check`.

**Hosted CI at the tested commit `d435213`.** C++ provider (push
`49069243547` and pull request `49069552517`) and C++ documentation
(`49069552478`). All configured jobs passed: g++ dev and release, clang++
dev, ASan, TSan and the documentation build (`verify-live` is skipped on pull
requests). The hosted `sanitizers (tsan)` job is the **ordinary**
stock-library configuration. It does not run the QA-003 lane.

## Pre-declaration exploration and trials (retained, not counted)

| Record | What ran | Outcome | Consequence |
| --- | --- | --- | --- |
| `explore/out-*.txt`, `explore/summary.txt` | Ordinary stock Debug executables (`build/qa002/build/aravis-debug`), to learn output shapes | all exit 0 | The multistream modes printed no completion line, so one was added |
| `explore/unsupp/` | First unsuppressed build of all 13 cases, run directly (`halt_on_error=0`, `exitcode=66`) with E3 launch records | **all exit 0, 0 reports** in every root and in all 11 E3 native children (`e3rec/`) | No new race found; nothing to correct |
| `trial/t1`, `trial/t2` | First runner trials | t2: `aravis-adapter` and `aravis-stream-contract` **rejected at admission**, "out of date", for the always-dirty BUILD_ALWAYS Cognex profile ExternalProject; the other 11 passed, the full loopback with 11/11 children | Stamp nodes are now discounted and nested sub-builds verified (`trial/t3`: both passed) |
| `trial/ctl-race`, `trial/ctl-race2` | First race controls | rejected for the capture child's report | — |
| `trial/ctl-hang`, `trial/ctl-hang2` | First timeout controls | rejected for the timeout; tree terminated. In `ctl-hang`, E3's `/tmp` tree remained | `TMPDIR` is now set to the run's work area (`ctl-hang2`: none remained) |
| Guard development runs | Timeout-cleanup test | The first version left a reaped grandchild as a zombie of the subreaper. The first fix reaped any child of the caller | Cleanup and reaping are now limited to the run's new descendants |

No sanitizer report occurred in any unsuppressed software run, whether
exploratory, trial or declared, other than the deliberate control. **No
additional race was found**, and no fixture, tooling, dependency or production
correction was needed for this scope.

## Remaining limits

- **Declared scope only.** The unsuppressed qualification covers the 13
  registered software Aravis tests in the opt-in configuration and the
  native processes they launch. That is 24 native processes per complete
  matrix execution.
- **Suppressions outside that scope are unchanged:**
  - the ordinary stock-library configuration still links
    `tsan_uninstrumented_sdk.cpp` and `tsan_gige_loopback_sdk.cpp`;
  - E3 there still gives its children the suppression file. A stock TSan
    build at the tested source showed one defined
    `__tsan_default_suppressions` in each of the six executables, and
    `GIGE_EVIDENCE_TSAN` still defined;
  - the opt-in physical-camera test still links `tsan_gige_loopback_sdk.cpp`.

  This is suppression removal from the opt-in qualified software
  configuration, not repository-wide suppression retirement.
- **Instrumentation scope.** Only Aravis and the GLib family
  (glib/gio/gobject/gmodule) are instrumented. libc, libstdc++, libxml2, zlib
  and other system libraries are not. Races wholly inside them, or
  synchronization they hide, are outside the established scope.
  Symbol/DWARF admission cannot prove that every instruction was
  instrumented (QA-001-R1).
- **Orchestration.** The Python collector, verifier, compatibility script and
  timing analyzer are not instrumented and are not race-qualified. Their
  identities, roles, exits and outputs are recorded and checked.
- **Trust model.** Trusted local CMake/Ninja build; known launch paths only.
  Child association relies on the fixed E3 plan, the test's and collector's
  launch records, and per-PID loader traces. A process without a planned
  record fails the run.
- **Hosted CI.** Hosted CI has **not** adopted this lane. The existing hosted
  `sanitizers (tsan)` job builds the ordinary configuration with stock
  libraries and its suppressions. Its success is not execution of this lane.
- **No hardware claims.** Simulated transport and Aravis Fake only. Physical
  cameras are outside this task. No physical-camera, timestamp or universal
  SDK race-free claim is made.

## Disposition

The instrumented-dependency software Aravis qualification passed all declared
software-test equivalents, including full loopback E3 and its qualified native
descendants. No sanitizer suppression was active in that declared scope.

- **Campaign M:** 3/3 complete executions, 39/39 targets, zero reports, and
  33/33 E3 native children individually qualified.
- **Campaign R:** the child-race control was admitted, executed and rejected
  for the child's TSan report in 10/10 runs.
- **Campaign T:** the child-timeout control was rejected in 5/5 runs, with
  the process tree, port and temporary files cleaned.
- Functional assertions are preserved, and the ordinary SDK-free build is
  unchanged.

## Final source

- Tested commit: `d4352134864f23677a881bed0250c5325165ebf0`.
- The commit after it, `a807d1d`, changes **only** this record and
  `docs/qualification-evidence.md`. These are documentation-only changes,
  and no code, build or test file changed after the tested commit.

Local disposition at `a807d1d`: READY_FOR_INDEPENDENT_REVIEW.

## Review correction (QA-003-R1)

Independent review of `a807d1d` found a blocking P2 defect in the runner's
process-tree cleanup: a root that survived `SIGTERM` was waited for without a
bound. [QA-003-R1](GIGE-MEL-QA-003-R1-validation.md) demonstrates the defect
against `a807d1d`, corrects it, and requalifies at a new tested commit. That
requalification covers:

- the complete matrix three times;
- three child-timeout controls and three child-race controls;
- the focused QA-001/QA-002 regressions and the guard suite.

The campaigns above remain the QA-003 record of the reviewed runner. QA-003
is qualified at the R1 tested commit.
