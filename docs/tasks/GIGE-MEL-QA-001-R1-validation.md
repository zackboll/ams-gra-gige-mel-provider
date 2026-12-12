# GIGE-MEL-QA-001-R1 — Instrumented TSan runner admission validation

Design: [GIGE-MEL-QA-001-R1 design](GIGE-MEL-QA-001-R1-design.md). Parent
record: [GIGE-MEL-QA-001 validation](GIGE-MEL-QA-001-validation.md).

Environment:

- Debian 13 x86-64.
- GCC 14.2.0-19.
- TSan runtime `/usr/lib/x86_64-linux-gnu/libtsan.so.2.0.0`, SHA-256
  `d4d8d0b7b10a25c6a129e8049cff0228fa53d16d7f6f86560ad9d215402530d4`.
- The reused QA-001 instrumented prefix `prefix-tsan-script`. It was not
  rebuilt; its `PROVENANCE.txt` digests were verified for every loaded library
  in every run:

| Library | SHA-256 (prefix) |
| --- | --- |
| `libglib-2.0.so.0` | `51b3aaf5ae22…` |
| `libgio-2.0.so.0` | `539dae9bbeef…` |
| `libgobject-2.0.so.0` | `6665bf57efdb…` |
| `libgmodule-2.0.so.0` | `b3e41633fc07…` |
| `libaravis-0.8.so.0` | `72e53f007b95…` |

## Baseline reproduction

The reviewed runner at `e4c3b57` was copied unchanged; SHA-256 `733129436c24…`
matches `git show e4c3b57:scripts/instrumented_tsan_lane.py`.

The controls are actual compiled ELF executables. Each is a CMake build of the
tracked `tests/repro/aravis_glib_tsan` sources against the instrumented prefix,
with exactly one variation:

| Control | Variation |
| --- | --- |
| A | Links a TSan-compiled object defining `__tsan_default_suppressions` with `race:aravis_gv_close` and `race:glib_cancellable_lifetime` |
| B | `REPRO_SANITIZERS=` (fully uninstrumented) |
| B2 | `-fsanitize=thread` at link time only |
| C | Embedded `__tsan_default_options` returning `report_bugs=0:exitcode=0` |
| C2 | Embedded `__tsan::OnReport` returning `true` |
| U | Positive builds stripped with `--strip-all` / `--strip-debug` |

The executable basenames are unchanged. The `project-race` mode contains a
deliberate project-owned data race. Every outcome below is the actual result.

| Id | Input | Original runner exit | Original runner result |
| --- | --- | ---: | --- |
| A1 | A, `open-close 5` | 0 | **PASS** "unsuppressed TSan" |
| A2 | A, `project-race 5` (race hidden by the embedded suppression) | 0 | **PASS** |
| A3 | A, GLib `project-race 200` | 0 | **PASS** |
| A4 | Existing suppressed `aravis_multistream_contract_tests optics` | 1 | Rejected only because its output lacked the caller's marker (`unused`) |
| B1–B3 | B, `open-close` / `project-race` / GLib `project-race` | 1 | Rejected **incidentally**: `ERROR: ThreadSanitizer: SEGV on unknown address 0x18`. The runtime crashed when instrumented GLib called it before initialization. Nothing was established about the executable. |
| B4a–c | B2 (linked, not compiled), GLib `project-race`, `open-close`, `project-race` | 0 | **PASS**. The project race is invisible because the project code is uninstrumented. |
| C1, C2 | C, Aravis and GLib `project-race` | 0 | **PASS** with reporting disabled |
| C3 | C2, Aravis `project-race` | 0 | **PASS** with every report discarded |
| D1 | Marker `… cancel-join 200` against a `cancel-join 2000` run | 0 | **PASS**; substring match |
| D2 | `verify_output(0, "NOT <marker> (partial)", marker)` | 0 | Accepted |
| D3 | Completion line before the single required path line | 0 | Accepted; neither order nor count checked |
| E1 | Combined executable, `optics` mode, completion line only | 0 | **PASS** without the cross-backend path |
| U1 | Stripped (all symbols) | 0 | **PASS** |
| W1 | `/bin/sh -c "exec <A> open-close 5"` | 0 | **PASS** |

All three review findings are therefore reproduced as stated:

- uninstrumented and suppressed executables are accepted (B4, A);
- embedded options and report hooks are not checked (C);
- substring and order-insensitive completion is accepted (D1–D3, E1).

The retained outputs, scripts and controls are under `build/qa001-r1/baseline`
and `build/qa001-r1/controls`. Three earlier unlabelled `B4-*.log` files with
no recorded command line are superseded by `baseline/b4.sh` and not counted.

## Corrected runner against the same controls

The same ELF files were run through the corrected runner, which writes a JSON
record and the stage at which each run stopped.

| Id | Target | Stage | Corrected result |
| --- | --- | --- | --- |
| A1–A3 | `aravis-open-close`, `control-aravis-project-race`, `control-glib-project-race` | admission | Rejected: `defines embedded __tsan_default_suppressions` |
| A4 | `combined-cross-backend` with `aravis_multistream_contract_tests` | admission | Rejected: wrong executable for the target |
| B1, B2 | Aravis and GLib targets with B | admission | Rejected: `not linked with the TSan runtime (uninstrumented executable)` |
| B3 | B2 (linked, not compiled) | admission | Rejected: `no TSan instrumentation calls in project code (__tsan_func_entry, __tsan_func_exit)` |
| C1, C2 | C | admission | Rejected: `defines unapproved embedded __tsan_default_options` |
| C3 | C2 | admission | Rejected: `defines sanitizer runtime hook(s): _ZN6__tsan8OnReportEPKNS_10ReportDescEb` |
| U1 / U2 | Stripped all / debug | admission | Rejected: `no static symbol table` / `no DWARF compile units` (unverifiable) |
| E1, E2 | Wrong executable for the combined or GLib target | admission | Rejected |
| W1 | `/bin/sh` | admission | Rejected: basename mismatch. A wrapper with the expected basename is rejected as `not an ELF executable` in the guard. |
| P1–P3 | Combined, `aravis-open-close`, `glib-cancel-before` | complete | PASS |

Substring, order, count and wrong-mode inputs (D1–D3, E1) are covered by exact
guard cases below, which use the same strings.

## Regression controls (`instrumented_tsan_lane_guard`)

`tests/instrumented_tsan_lane_tests.py` now has **40** cases, up from 11. All
QA-001 controls are preserved.

`CompiledAdmissionTests` builds real ELF executables with the host `g++` and
`libtsan`, in ten parallel Ninja builds of about 4 s. It runs each one through
the complete `run()` path against a fake prefix whose `PROVENANCE.txt` names the
actual runtime. The class is skipped only if `g++`, `ninja` or binutils are
missing.

| Required control | Guard case | Result |
| --- | --- | --- |
| Uninstrumented executable | `uninstrumented` (no TSan) and `linked_only` (link-time TSan only) | Rejected at admission |
| Embedded default suppressions | `suppressed`, compiled. Run directly with the race, it exits 0 with exactly `PROBE_PATH`/`PROBE_COMPLETE` and no report. The runner still rejects it. | Rejected |
| Embedded suppressions in a loaded shared object | `sdk_hook`: a clean executable loads `libhook.so` | Rejected, stage `loaded-dependencies` |
| Unapproved embedded default options | `options` (`report_bugs=0:exitcode=0`) | Rejected |
| Report callback / race-ignoring annotation | `onreport`, `ignore` | Rejected |
| Effective options / hook bindings | SDK-free: `report_bugs=false`, `exitcode=0`, `suppressions=…`, `ignore_noninstrumented_modules=true`, `halt_on_error=false`; missing flag dump; hook bound to another object; missing binding | Rejected |
| Unverifiable instrumentation | `stripped_all`, `stripped_debug` | Rejected |
| Changed executable fingerprint | `--expect-sha256` mismatch; executable modified in place between inspection and execution | Rejected |
| Out-of-date executable | Source newer than the Ninja output | Rejected |
| Wrapper / wrong executable | `#!/bin/sh` file with the right basename; executable not named by the contract | Rejected |
| Incorrect qualification mode | The same executable in a mode that prints the completion line without the path | Rejected (`path marker missing`) |
| Missing cross-backend marker | Completion only; controlled lines only; marker only as a substring | Rejected |
| Incorrect marker count | 1 and 3 occurrences | Rejected |
| Substring-only completion | `NOT <marker> (partial)`, trailing space, doubled marker, `N=2000` for `N=200` | Rejected (`substring`) |
| Completion before required paths | Completion between and before the markers | Rejected |
| Repeated completion | Two completion lines | Rejected |
| Output after completion / unexpected line | Rejected | Rejected |
| Unexpected sanitizer diagnostic | SDK-free race, CHECK, UBSan, `==pid==ERROR`, GLib CRITICAL. Compiled: the probe race is executed and exits 66. | Rejected at `functional-output` |
| Deliberate control that is not detected | Compiled probe under a control contract | Rejected (`control-undetected`) |
| Incorrect loaded dependencies | Stock or other path, missing or duplicate, unfingerprinted `libgthread`, uninstrumented library. Compiled: a build without the instrumented prefix; actual loader trace missing GLib. | Rejected |
| Changed dependency fingerprint | Rejected | Rejected |
| Timeout or abnormal termination | Compiled: a 20 s sleep with a 2 s deadline (process group killed), `abort()` | Rejected |
| Narrowed GLib-only set | Aravis absent passes; stock Aravis loaded fails; missing GIO fails | As required |
| Inherited overrides | Every name in `FORBIDDEN_ENVIRONMENT` | Rejected |
| Output retention | Child output and the launched process's loader trace written on failure | Verified |

Result: `Ran 40 tests … OK` (about 4.3 s).

## Focused requalification

All executions went through the corrected runner. There were no retries, and
every log, loader trace and JSON record is retained under
`build/qa001-r1/qual`. The executables used:

| Executable | SHA-256 | Notes |
| --- | --- | --- |
| Combined `pleora_multistream_contract` | `91eb1d90…` | Build ID `9f6e3ea6…`; build `qa001-r1/build/native-tsan-instrumented`, branch source, Debug, `GIGE_MEL_SANITIZERS=thread`, Aravis and Pleora on, instrumented pkg-config prefix |
| `aravis_gv_close` | `cd452c32…` | — |
| `glib_cancellable_lifetime` | `cdafc859…` | — |
| Combined race control | `38d914f5…` | Retained QA-001 scratch build `negctl-instrumented` (`wt/main-negctl`). Differs only by the environment-gated block after the cross-backend line. |

| Campaign | Executions | Passing | Rejected | Notes |
| --- | ---: | ---: | ---: | --- |
| `combined-cross-backend` | 20 | **20** | 0 | 5.73–5.75 s. Marker exactly 2×, completion last, 13 instrumented executable units, 20 in `libgige_mel_provider.so.0`, 68 loaded objects audited, all 10 hooks bound to the runtime |
| `aravis-open-close` | 10 | **10** | 0 | 1.73–1.80 s |
| `aravis-open-io-close` | 10 | **10** | 0 | 1.73 s |
| `glib-cancel-join` | 10 | **10** | 0 | No Aravis required or loaded |
| `glib-cancel-before` | 10 | **10** | 0 | No Aravis required or loaded |
| `control-combined-project-race` | 10 | 0 | **10** | Admitted, executed, exit 66; `data race` at `pleora_multistream_contract.cpp:584/585` in `mel_delivery` |
| `control-glib-project-fd-conflict` | 10 | 0 | **10** | Admitted, executed, exit 66; `data race` |

Every control record shows:

- full admission evidence, including the executable SHA-256 and instrumented
  units;
- `stage: functional-output`;
- `returncode: 66`;
- a reason starting with
  `sanitizer/runtime diagnostic: WARNING: ThreadSanitizer: data race`.

The controls were therefore rejected for the sanitizer report, not refused at
admission.

## Regression qualification

The tested source is correction commit `590eae19ef27fcbacd085c75da6b5292cb7af31b`
(tree `e495774d316b1afc6f861ecaaf439528493b6d25`), which the working tree
matched for every lane. Lanes that share UDP 3956 ran serially, after the
focused campaign. Sanitizer settings:

- `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`;
- `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`;
- `TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1`.

The SDK-free lanes and the combined Debug lane enable
`GIGE_MEL_TEST_CONTROL_AUTHORITY`. No test was added or removed; the guard's
additional cases run within the existing `instrumented_tsan_lane_guard`
registration, so the counts stay at 71 and 154.

| Campaign | Result |
| --- | --- |
| SDK-free GCC Debug, GCC Release, Clang Debug, GCC ASan/UBSan, GCC TSan | **71/71 each**. The guard (40 cases, compiled ELF controls included) passed in each lane in about 4.4 s. |
| Combined GCC Debug: Aravis, Pleora and GenTL | **154/154** (203.46 s) |
| Native GCC ASan/UBSan, expanded 12-test selection, stock dependencies | **12/12** (147.40 s) |
| Native GCC TSan, expanded selection, **stock** dependencies | **11/12** (148.12 s). Only `pleora_multistream_contract` failed, with one `data race` at `libglib-2.0.so.0+0xb8d09`. This is the historical boundary, unchanged and not relabelled. |
| Native GCC TSan, expanded selection, **instrumented** dependencies (`qa001-r1/build/native-tsan-instrumented`) | **12/12** (153.18 s). The dedicated Aravis executables still link their existing suppression units, so this is **not** unrestricted unsuppressed coverage. |
| Pleora-only GCC TSan (Aravis off): multistream, retirement, auxiliary payload, product optics | **4/4** (4.76 s) |
| Documentation | Doxygen 1.14.0 site validation: 1,149 pages, 50 guides, 119 source browsers. The only warning is the existing GenTL one. |
| Dependency integrity | 120 pinned MEL files and 2 JSON files. The Aravis 0.8.36 archive, GenApi 3.4.1.1 archive and GenTL header match their pinned SHA-256 values. All 1,464 eBUS manifest digests match. The instrumented prefix's five library digests were verified in every lane run. |
| Traceability and evidence index | 125 declaration dispositions; 75 evidence entries, including the new `QE-TSAN-LANE-ADMISSION` |
| Proprietary content and whitespace | Guard passed with no recognized prohibited material; `git diff --check` clean |

## Qualification boundaries (unchanged)

- **Stock-dependency expanded native TSan remains 11/12.** The FOV-002 report
  is an instrumentation boundary (Case C), not a pass.
- **Instrumented-dependency expanded native TSan (12/12) is not unrestricted
  unsuppressed coverage.** The dedicated Aravis executables keep their linked
  suppressions, and the corrected runner refuses them as lane targets.
- **The combined `pleora_multistream_contract` is unsuppressed within its
  established instrumentation scope.** The runner now establishes all of the
  following for it:
  - its 13 project units are compiled with `-fsanitize=thread`, along with the
    provider's 20;
  - no loaded object defines a hook;
  - the runtime's effective flags are the unsuppressed reporting set;
  - the cross-backend path ran exactly twice before a single final completion
    line.

  Its remaining uninstrumented code is the SDK and system libraries listed in
  the design.

## Hosted CI follow-up

Hosted CI on `ba9deb3` (Ubuntu 24.04, GCC 13.3.0) failed `sanitizers (asan)` in
one guard case, `test_unexpected_sanitizer_diagnostic_is_rejected_after_execution`
("LaneError not raised"). The compiled probe's `race` mode let the peer thread
finish its increment before the main thread's. With no overlap in time, TSan
did not observe the race on that runner. The runner had correctly reported a
clean run.

The probe was corrected to a deterministic race. The peer writes and stays
alive. Relaxed atomics order the two writes in time without creating a
happens-before edge. Local checks:

- 30/30 detections each with GCC 14.2 and GCC 12;
- the complete guard passed 6/6 consecutive times;
- the rebuilt guard passed in every local regression build tree (`reg/guard-rerun.txt`).

No runner logic changed. The qualification results above used the runner from
`590eae1`, which this follow-up commit leaves unchanged.

## Disposition

**READY_FOR_INDEPENDENT_REVIEW — NATIVE_TSAN_SCOPE.** Executable
instrumentation and the reporting configuration are established for every
counted run. Fresh independent review and hosted CI on the corrected HEAD
remain mandatory merge gates.
