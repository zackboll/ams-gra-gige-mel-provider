# GIGE-MEL-SURFACE-OPTIONAL-R1 — Fail-closed regression qualification

## Scope and identities

Independent review of PR #105 accepted the six production registration
corrections ([original record](GIGE-MEL-SURFACE-OPTIONAL-validation.md)). It
raised two findings against the regression itself. This correction changes
only the test registration and the regression. Production code, public
interfaces, capability advertisement, dependency pins, sanitizer settings and
completeness classifications are unchanged.

| Role | Commit | Tree |
| --- | --- | --- |
| Baseline `main` (PR #104 merge) | `452075e33399ff80089dcd83515b2d09d35363a9` | `d8a0fd39a1e32fb85dfddce9288dc72f7c01a22f` |
| Previously qualified candidate | `10febcff3743c463bcd755a3ed881cc44969226d` | `c5f461024c4b4f188c7df8253edb2878a2129e4d` |
| Reviewed HEAD | `e80e51f7055d0a77afa6a40db83fc4b9ac369578` | `a0d063fc58c88dbbd0c754100af3aa58727ebf13` |
| Corrected test candidate | `1ec57bacbcc680529aaa9465e373bf935f56ee6f` | `f6988f0112d856b6832b53c7499dbd4a55ff20c4` |
| Frozen recovery candidate (documentation committed) | `dd1e3c9bcb302a08e2f8bc7244e03aaba24c5e0f` | `51be4f676f4729d1161639b9ce829ab4e60bc71e` |
| Recovery-02 final-check candidate (failed) | `6a982e0ef4a80dba6100dc7954bebd08d956af1a` | `ef03502f901c09826db4808b5d510d74b622ab9b` |
| Recovery-03 final-check candidate (failed) | `ad43f1014d12c55e6f25fb02f150bc8d205127ce` | `711b0bbe21535581566bf13bfc02e97aa2260fe0` |

The recovery candidate differs from the corrected test candidate only in
documentation. `CMakeLists.txt`, `tests/run_with_marker.cmake` and
`tests/provider_optional_metadata_tests.inc` are byte-identical in both. The
delivered HEAD descends from the recovery candidate through documentation-only
commits; its identity is in the PR, and the final checks verify that these
three inputs are still byte-identical there. Evidence is retained under
`build/surface-optional-r1/` in the task worktree (not committed). Before any
R1 work, the complete earlier evidence under `build/surface-optional/` was
hashed: 5,570 files, all verified, in `previous-evidence.sha256` (SHA-256
`dc6dc27e…`). That excludes 38 CMake build trees, listed in
`previous-evidence-excluded-build-trees.txt`.

## P2: exit status ignored by PASS_REGULAR_EXPRESSION

The reviewed registration required only
`PASS_REGULAR_EXPRESSION "SURFACE_OPTIONAL_METADATA_COMPLETE 4 scenarios"`.
[CMake 3.31 documents](https://cmake.org/cmake/help/v3.31/prop_test/PASS_REGULAR_EXPRESSION.html)
that the process exit code is then ignored. Because the original mutants
failed before printing the marker, none of them could detect this.

**Reproduction** (`p2-reproduction/`, disposable CTest project; CMake/CTest
3.31.6, no tracked files changed). The project registers four shell children
with exactly the reviewed properties:

| Child | Child exit | CTest exit | JUnit |
| --- | --- | --- | --- |
| Marker, exit 0 | 0 | 0 | `run` (pass) |
| Marker, exit 1 | 1 | **0** | **`run` (pass)** |
| Marker, exit 66 | 66 | **0** | **`run` (pass)** |
| No marker, exit 0 | 0 | 8 | `fail` |

A marker followed by a nonzero exit, as an exit-time sanitizer or leak report
would produce, was credited as a pass.

**Correction.** `provider_optional_metadata_lifecycle` keeps its name and
its 30 s CTest `TIMEOUT`. It now runs
`cmake "-DMARKER=SURFACE_OPTIONAL_METADATA_COMPLETE 4 scenarios"
-DCHILD_TIMEOUT=25 -P tests/run_with_marker.cmake --
$<TARGET_FILE:provider_multistream_tests> optional-metadata`, with no
`PASS_REGULAR_EXPRESSION`. The launcher's behavior:

- It runs the child through `execute_process` with `TIMEOUT 25`, inside the
  outer 30 s budget.
- It echoes stdout and stderr as they arrive, so CTest logs and JUnit keep the
  child's output, including sanitizer reports.
- It passes only if `RESULT_VARIABLE` is exactly the string `0` *and* the exact
  marker appears once as a whole stdout line.
- Anything else (a nonzero status, signal text such as `Segmentation fault`,
  `Process terminated due to timeout`, or a launch error) ends in
  `message(FATAL_ERROR)`, so the test fails.

**Controls** (`wrapper-controls/run/`). The disposable project registers each
child exactly like the real test: the same launcher file from a `git archive`
of the corrected candidate, the same `MARKER`, `CHILD_TIMEOUT=25` and outer
`TIMEOUT 30`. The two timeout cases use `CHILD_TIMEOUT=2` so they stay fast.
Each case also requires the launcher's own diagnostic.

| Child behavior | CTest exit | Result | Launcher diagnostic |
| --- | --- | --- | --- |
| Marker, exit 0 | 0 | Pass | child exit 0 and marker verified |
| Marker, exit 1 | 8 | Fail | `result: 1` |
| Marker, exit 66 | 8 | Fail | `result: 66` |
| Marker, LeakSanitizer report on stderr, exit 23 | 8 | Fail | `result: 23`; report retained in the log |
| Wrong marker (`… 3 scenarios`), exit 0 | 8 | Fail | marker absent |
| Marker embedded in a longer line, exit 0 | 8 | Fail | marker absent |
| No marker, exit 0 | 8 | Fail | marker absent |
| Marker on stderr only, exit 0 | 8 | Fail | marker absent from stdout |
| Marker printed twice, exit 0 | 8 | Fail | printed more than once |
| Marker, then SIGSEGV | 8 | Fail | `result: Segmentation fault` |
| Marker, then SIGABRT | 8 | Fail | `result: Subprocess aborted` |
| Marker, then hang | 8 | Fail, 2.1 s | `Process terminated due to timeout` |
| Hang before marker | 8 | Fail, 2.1 s | `Process terminated due to timeout` |
| Missing executable | 8 | Fail | `No such file or directory` |

These were run with CMake/CTest 3.31.6 (host), 3.24.3 (the project minimum)
and 3.28.3 (the Ubuntu 24.04 CI release); all 14 cases were accepted under each
(`cmake-compat/run2-*`). The first matcher compared the diagnostic
case-sensitively, which rejected 3.24.3/3.28.3's `No such file or directory`.
The verdicts were already correct; that run is kept as `run-matcher-v1/` and
`cmake-compat/run-*`.

## P3: gate failures ignored by the witnesses

`Gate::block()` waits at most 4 s and throws on timeout. In the reviewed code
the reentry-under-detach callback ran `try { consumer.block(); } catch (...) {}`,
and the `control_retiring` stop hook swallowed the same way.

**Root cause found while correcting.** With the reviewed swallow removed, the
first corrected run (`focused-dev-attempt1/`, CTest exit 8) failed in
`control_retiring` with `std::future_error: Promise already satisfied`.
Diagnostic instrumentation, applied to a disposable copy and retained in
`p3-stop-diagnosis/`, showed why. Control retirement invokes the recording
fixture's stop operation (`Stream::stop()`) twice for the first Image: once
while held, and again after the gate opens. The reviewed fixture hook tried to
reuse its one-shot gate on the second call and silently swallowed the resulting
exception. This is a test-fixture defect, not a production Stack or Control
retirement defect. The corrected hook gates only the first stop and records any
genuine gate error.

**Correction.**

- A small `Recorded` holder keeps the first original barrier exception and the
  first witness exception under a mutex. The callback and the hook run on
  provider and fixture threads (the hook inside the noexcept `Stream::stop()`),
  so neither throws there.
- The main-thread witness steps run inside `try`; the scenario then releases
  its gates, waits (bounded) for the send, detach and retirement workers, and
  only then reports. A barrier failure takes precedence and is reported as
  `optional metadata [barrier]: <scenario>: <original diagnostic>`.
- A failed consumer gate returns before any reentry check, so it can never be
  credited. The callback now also records whether detach drain had already been
  observed when it was released (`under_detach`), and the scenario requires
  that, `observed`, `pending` and a completed check.
- The release guards, existing bounded waits and test budgets are unchanged; no
  sleeps were added.

**Controls** (`barrier/`, separate from the lifecycle regression). Each run
builds a `git archive` copy with one test-only `Gate::block()` fault selected
by `OPTIONAL_GATE_FAULT`: `<role>:early` throws immediately, without holding;
`<role>:late` holds and is released, then throws. The only other edit tags the
two gates.

| Revision | Fault | Exit | Marker | Diagnostic |
| --- | --- | --- | --- | --- |
| Reviewed `e80e51f` | none | 0 | yes | — |
| Reviewed | consumer late | **0** | **yes** | none (finding reproduced) |
| Reviewed | stop late | **0** | **yes** | none (finding reproduced) |
| Reviewed | consumer early / stop early | 0 / 0 | yes / yes | none |
| Corrected `1ec57ba` | none | 0 | yes | — |
| Corrected | consumer early | 1 | no | `[barrier]: reentry under detach: … injected gate failure before hold` |
| Corrected | consumer late | 1 | no | `[barrier]: reentry under detach: … injected gate failure after hold` |
| Corrected | stop early | 1 | no | `[barrier]: control retiring: … injected gate failure before hold` |
| Corrected | stop late | 1 | no | `[barrier]: control retiring: … injected gate failure after hold` |

Every corrected faulted run finished in at most 0.03 s, with orderly cleanup
and no hang. The unfaulted corrected run still observes detach drain entry while
the consumer callback is held, and Control expiry before the later attachments
are individually retired (`retirement` still pending).

## Original negative controls

The original runner (`build/surface-optional/negative-controls.py`, SHA-256
`11dc6698…`) was first rerun unchanged on the corrected candidate
(`negative-attempt1/`). Its verdict check required the passing output to be
exactly the marker. The corrected launcher appends its own success line, so the
runner rejected the passing case. That is a runner limitation, not a test
failure, and the evidence is retained.

The adapted runner (`negative-controls-r1.diff`) separates the child's output
from the launcher's verdict. It still requires the child's output to be exactly
the marker, or exactly the intended assertion, and it now also requires:

- the launcher's success line on the passing runs;
- on each mutant, the exact failure `result: 1` with the marker absent.

The original nine self-test rejections are unchanged. Four were added, and each
is rejected: marker then nonzero exit (as positive and as mutant), pass without
the launcher's verdict, and a signal instead of the assertion exit.

| Run | CTest exit | Child output |
| --- | --- | --- |
| positive | 0 | marker |
| unconditional-helper | 8 | `[reentry]: mel::CalibrationConfiguration empty registration returned NotSupported, expected Fail` |
| unconditional-image | 8 | `[reentry]: ir::CandidateObjectMessage empty registration returned NotSupported, expected Fail` |
| retained-callable | 8 | `[non-retention]: ir::NUC_TempData callable invoked 0 times, use_count 2` |
| restored | 0 | marker, after byte-identical restoration (`source-before.sha256` = `source-restored.sha256`) |

## Focused compiler and sanitizer qualification

In every configuration from the previous full campaign, `focused-lanes.sh`
reconfigured with the same preset, compiler and options. It then checked six
things before running:

- the registered CTest names are identical to the previous campaign's inventory
  for that lane;
- the key cache values are identical: compiler, build type, sanitizers,
  Aravis, native factory/qualification, control authority, warnings-as-errors
  and the stock Aravis library;
- the new registration has `TIMEOUT 30`;
- it has no `PASS_REGULAR_EXPRESSION`, `WILL_FAIL` or `DISABLED`;
- its command is exactly the launcher form above;
- the working tree is clean.

It then rebuilt `provider_multistream_tests` and ran the test through CTest in
an isolated loopback namespace, with `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`,
`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` and `TSAN_OPTIONS=halt_on_error=1`.
A lane passes only with CTest exit 0, JUnit `run`, child output exactly the
marker plus the launcher's success line, and no sanitizer report text.

### First focused campaign (failed; retained)

The first campaign (`lanes/`, systemd unit `gige-optional-r1-lanes`,
2026-12-29 00:30:27–00:43:39) ran on `1ec57ba` and ended with
`FOCUSED_LANES_EXIT=1`. It remains **QUALIFICATION_FAILED**, even though all ten
individual lane rows reported passing results.

The clean-worktree before/after identity requirement detected documentation
edits made during the campaign: this record, the evidence index, the backlog
and the original validation record. Executable and build inputs did not change,
but the campaign's immutability contract was violated, so no lane result from
that run is credited. The evidence is kept: `lanes/` (54 files hashed in
`lanes-evidence.sha256`, SHA-256 `135556ce…`) and `lanes-FAILED.txt`
(`e1ba9e4f…`).

### Recovery campaign

The documentation was committed first, freezing the recovery candidate. A
single authorized recovery campaign then ran on that commit, with the tree left
untouched, in `recovery-02/`.

The supervisor was the durable user service
`gige-surface-optional-r1-recovery-02` (2026-12-29 20:41:31–20:47:38;
invocation `1908f3a2…`). Before launch it checked:

- no qualification unit or process was active;
- the compilers, CMake/CTest and stock Aravis 0.8.36 were present;
- the frozen identity and a clean worktree;
- the registration appears exactly once in the source;
- the output paths were new.

The supervisor also refused to start unless HEAD and tree matched the frozen
identity. It recorded the source identity before and after every lane and
required each to match the campaign start. It ended with
`FOCUSED_LANES_EXIT=0`, the same identity at start and end, and a clean tree.

`verify-lanes.py` then re-derived every requirement from the saved
artifacts, independently of the supervisor's exit status, and reported
`VERIFY_LANES ACCEPTED 10`. For each lane it checked the inventory size and
exact names against the original full campaign, and that the registration
appears exactly once. It checked the launcher command and `TIMEOUT 30`, with no
`PASS_REGULAR_EXPRESSION`, `FAIL_REGULAR_EXPRESSION`, `WILL_FAIL` or `DISABLED`.
It checked the configured compiler, build type, sanitizers, Aravis and native
options against both the expected values and the original cache, and the
successful build. On the run itself it required CTest exit 0 and JUnit `run`,
child output of exactly one marker line plus the launcher's success line, no
sanitizer text, and matching per-lane identities.

| Lane | Registered CTests | Compiler / build | Sanitizers | CTest exit | Test time |
| --- | --- | --- | --- | --- | --- |
| SDK-free GCC Debug (`dev`) | 91 | g++ 14.2 Debug | — | 0 | 0.014 s |
| SDK-free GCC Release (`release`) | 91 | g++ 14.2 Release | — | 0 | 0.011 s |
| SDK-free Clang Debug (`clang`) | 91 | clang++ 19.1.7 Debug | — | 0 | 0.012 s |
| SDK-free ASan/UBSan (`asan`) | 91 | g++ 14.2 Debug | address,undefined; leak detection on | 0 | 0.073 s |
| SDK-free TSan (`tsan`) | 91 | g++ 14.2 Debug | thread | 0 | 0.028 s |
| Stock Aravis/native GCC Debug (`stock-dev`) | 106 | g++ 14.2 Debug | — | 0 | 0.013 s |
| Stock Aravis/native GCC Release (`stock-release`) | 106 | g++ 14.2 Release | — | 0 | 0.012 s |
| Stock Aravis/native Clang Debug (`stock-clang`) | 106 | clang++ 19.1.7 Debug | — | 0 | 0.012 s |
| Stock Aravis/native ASan/UBSan (`stock-asan`) | 106 | g++ 14.2 Debug | address,undefined; leak detection on | 0 | 0.054 s |
| Hosted-equivalent stock Aravis TSan (`stock-tsan`) | 102 | g++ 14.2 Debug | thread | 0 | 0.026 s |

Only `provider_optional_metadata_lifecycle` was run in these lanes; the other
registered tests are counted only as an unchanged inventory, not as rerun
qualification. Evidence: `recovery-02/lanes/`, `verify-lanes.log`, and
`recovery-02/lanes-evidence.sha256` (83 entries).

## Affected-input audit and integrated ledger

`recovery-02/affected-input-audit-final.txt` compares the previously
qualified candidate, the reviewed HEAD and the corrected candidate with the
recovery candidate. The earlier `affected-input-audit.txt` is retained. Apart from documentation,
the only changes are:

- `CMakeLists.txt`: one hunk, the `provider_optional_metadata_lifecycle`
  registration inside `if(BUILD_TESTING)`;
- `tests/provider_optional_metadata_tests.inc`, included only by the uninstalled
  `provider_multistream_tests`;
- the new `tests/run_with_marker.cmake`, referenced only by that registration.

The corrected-to-recovery delta is documentation only.

The following are unchanged since the qualified candidate: `src`, `include`,
`cmake`, `examples`, `third_party`, `scripts`, `.github`, `CMakePresets.json`,
`tests/support`, `tests/provider_multistream_tests.cpp`, the installed task
consumer, controlled profile module, native agreement and qualification
consumers, and `docs/traceability/completeness.json`. No target, source list,
option, `install()` rule or instrumented-matrix registration changed, and
`provider_multistream_tests` is not one of the 15 matrix executables. Neither
the matrix runner nor its lane script refers to the launcher, so no matrix
target consumes the modified test or wrapper.

The installed package does include `docs/`. Package isolation skips the
documentation tree, and native installation qualification allows Markdown under
`share/doc`. The only new installed content is therefore Markdown: this record
and the backlog entries. On that basis the gates below are retained from the
previous campaign. They were produced by `10febcf`, not by any R1 revision.
That campaign's ledger shows all 26 gates at exit 0, and its terminal result is
`TERMINAL_QUALIFICATION_EXIT=0`. Its full-lane JUnit files show 91/91, 106/106
and 102/102 passing, and its 149-file matrix manifest still verifies. The
integrated ledger is `recovery-04/integrated-ledger.tsv`, which extends
`recovery-02/integrated-ledger.tsv` with the failed recovery-02 and recovery-03
final checks.
`verify-integrated-ledger.py` checks every row against its evidence and
revision, and rejects any result credited to a documentation-only commit.

| Gate | Evidence | Commit | Basis |
| --- | --- | --- | --- |
| P2 reproduction | `p2-reproduction/` | reviewed property | new |
| Wrapper controls (14 cases; 3 CMake releases) | `wrapper-controls/`, `cmake-compat/` | `1ec57ba` | new |
| Barrier controls (10 runs) | `barrier/` | `e80e51f`, `1ec57ba` | new |
| Original negative controls (adapted runner) | `negative/` | `1ec57ba` | replacement |
| First focused campaign, 10 lanes | `lanes/` | `1ec57ba` | **failed** (identity contract); not credited |
| Focused regression, 10 lanes | `recovery-02/lanes/` | `dd1e3c9` | replacement for this test |
| Remaining tests in the 10 full lanes (91/106/102) | `build/surface-optional/candidate/*-results.xml` | `10febcf` | retained: inputs unchanged |
| Installed consumers/examples, profile SDK, static defects | `build/surface-optional/candidate/` | `10febcf` | retained: inputs unchanged |
| Package isolation (4), relocated native | `build/surface-optional/candidate/` | `10febcf` | retained: inputs unchanged; docs-only package delta |
| Instrumented 15-target matrix and independent verification | `build/surface-optional/candidate/matrix-evidence/` | `10febcf` | retained: no matrix input changed |
| Final checks, first run | `recovery-02/final/` | `6a982e0` | **failed** (`FINAL_CHECK_EXIT=1`, wrong comparison baseline); not credited |
| Final checks, second run | `recovery-03/final/` | `ad43f10` | **failed** (`FINAL_CHECK_EXIT=1`, check-script defects); not credited |
| Scope, integrity, traceability, completeness, documentation, evidence links, whitespace | `recovery-04/final/` | delivered HEAD | run once after this record was committed; result in the external ledger and PR |

## Final-check recovery

### Recovery-02 final checks (failed; retained)

The first final-check run (`recovery-02/final/`, unit
`gige-surface-optional-r1-recovery-02-final`) ran once on `6a982e0` with a clean
tree before and after, and ended with `FINAL_CHECK_EXIT=1`. It remains
**QUALIFICATION_FAILED**.

The integrity step stopped at this command:

```sh
git diff --exit-code 452075e HEAD -- third_party .github src include cmake \
    examples scripts CMakePresets.json tests/support
```

That assertion used the wrong reference. It compared the nine paths with
`main` (`452075e`), but the reviewed feature deliberately changes `src/provider`
(`c2_channel.cpp`, `channel_core.hpp`, `image_channel.cpp`, and the deleted
`unsupported_callbacks.hpp`) and the recording fixture
`tests/support/recording_multistream_backend.hpp` relative to `main`. The diff
it printed is exactly those intended feature changes. They were reviewed and
qualified on `10febcf`, and all nine paths are byte-identical between `10febcf`
and `6a982e0`. Forbidden post-qualification changes are changes to those paths
after `10febcf`; there were none. The original `qualify.sh` compared only
`third_party`, `tests/aravis_stream_contract.cpp` and `.github` with `main`, and
allowed the feature files explicitly.

In that run, documentation generation passed: exactly the 3 unchanged Doxygen
warnings, and 120/120 rendered evidence links at their exact expected URLs.
The integrity checks after the failing command did not execute, so no result
for them is claimed from recovery-02. Those were the remaining scope and
placeholder checks, the vendor, JSON, proprietary-content, traceability and
completeness checks, and the retained-evidence manifests. Evidence:
`recovery-02/final/`, `final-FAILED.txt`, `final-evidence.sha256` (15
entries).

### Corrected assertion (recovery-03)

`recovery-03/scope-check.sh` replaces that one command with three separate
comparisons, each using full commit identities:

- **A, relative to `main` `452075e`:** the original `qualify.sh` invariants.
  `third_party`, `tests/aravis_stream_contract.cpp` and `.github` must be
  unchanged, and there must be no whitespace errors. Every non-documentation
  change must be in the original feature allowlist plus
  `tests/run_with_marker.cmake`.
- **B, relative to the qualified implementation `10febcf`:** `third_party`,
  `.github`, `src`, `include`, `cmake`, `examples`, `scripts`,
  `CMakePresets.json` and `tests/support` must be unchanged. The
  non-documentation changes must be exactly `CMakeLists.txt`,
  `tests/run_with_marker.cmake` and `tests/provider_optional_metadata_tests.inc`.
- **C, relative to the recovery-qualified candidate `dd1e3c9`:** those three
  inputs must be byte-identical blobs. Only documentation may change after
  `1ec57ba` and `dd1e3c9`.

In `final-check.sh`, the same nine-path `git diff --exit-code` now uses
`10febcf`, and the `main` comparison of the original three paths is kept
separately. No other assertion was removed. The new checks add the scope step,
verification of the retained recovery-02 evidence and the integrated ledger,
and an identity comparison before and after the run.

Preflight (`recovery-03/preflight/`, `PREFLIGHT_SCOPE ACCEPTED 29/29`) ran only
on disposable clones and read the qualified worktree without changing it:

- The old assertion still rejects the candidate (exit 1, the five feature
  files).
- The corrected check accepts the candidate and a documentation-only child.
- It rejects unexpected production source, header, public include, fixture,
  other-test, new-file, CMake-module, script, preset, example, dependency-pin,
  workflow and `aravis_stream_contract.cpp` changes. It also rejects changes
  to each of the three R1 inputs and deletion of the launcher. Each was
  rejected by exactly the expected comparisons, with the expected diagnostic.
- It fails closed on an invalid, abbreviated or non-ancestor reference, an
  unresolvable candidate, a missing path, a malformed path set, a
  non-repository and a failing `git diff`.

Three earlier preflight attempts (21/29, 24/29, 27/29) are retained under
`recovery-03/preflight-attempt{1,2,3}/`. They rejected every mutation but did
not yet show the intended diagnostic for each comparison. Two causes were in
the check itself: it stopped at the first failing comparison, and it checked
the documentation-only delta before the blob and ancestry checks. The others
were control-construction errors: a whitespace-producing mutation, a
reference that was in fact an ancestor, and a mistyped expected string.

### Recovery-03 final checks (failed; retained)

The recovery-03 run (`recovery-03/final/`) ran once on `ad43f10`, with matching
identity and a clean tree before and after. It ended with `FINAL_CHECK_EXIT=1`
and remains **QUALIFICATION_FAILED**. Both failures were in the check script;
no production or qualified test-input defect was observed.

- **Scope step.** `sha256sum -c .../recovery-03/scope-check.sha256` reported
  `scope-check.sh: No such file or directory`. The manifest lists a relative
  name, but the step ran from the worktree root. The scope script itself
  therefore did not run in that campaign.
- **Integrity step.** `absent git grep -n -E 'catch \(\.\.\.\) \{\}'`
  rejected two empty catch-all handlers that predate R1: the detach-observation
  hook's promise notification and the `Retire` destructor's best-effort cleanup.
  The check forbade every such handler in the file, which is broader than P3.
  P3 named two swallows, the `consumer.block()` reentry callback and the
  Control-retirement stop hook. Both are absent, and both sites now record the
  barrier failure. This check had never run before, because recovery-02 stopped
  earlier.
- The integrity checks after that command did not run, and no result is
  claimed for them. Documentation passed: exactly the 3 unchanged Doxygen
  warnings, and 120/120 rendered evidence links at their exact URLs.

Evidence: `recovery-03/final/`, `final-FAILED.txt`, `final-evidence.sha256`.

### Recovery-04 corrections

The three-reference scope contract (A `452075e`, B `10febcf`, C `dd1e3c9`) and
its 29/29 preflight are unchanged. Recovery-04 changes the check script only
(`recovery-04/final-check-from-recovery-03.diff`):

- The scope manifest is verified from its own directory, before the scope
  script runs.
- The catch-all check is narrowed to the two P3 sites. Neither reviewed swallow
  may remain, and each corrected handler that records the barrier failure must
  be present. The handlers that predate R1 are left unchanged; that is a scope
  decision, not a claim that they are qualified. The principal P3 evidence
  remains the byte-identical qualified input and the four corrected
  barrier-failure controls (exit 1).
- The `PASS_REGULAR_EXPRESSION` count excludes the explanatory comment beside
  the R1 registration. That leaves 4 lines in `CMakeLists.txt` and 2 in the
  GenTL module. The R1 registration is checked for the marker, the 25 s child
  timeout, the launcher and the 30 s test timeout.
- Command substitutions are captured by assignment, so a failing Git command
  cannot produce an empty, passing comparison.

`recovery-04/controls/` holds 11/11 lightweight controls. These are:

- the recovery-03 manifest form fails from the root, and the corrected form
  passes;
- a deliberately modified checksum is rejected;
- the narrowed P3 check matches `e80e51f` and passes `dd1e3c9`;
- a Git error fails an absence check;
- a failed assignment stops execution.

Earlier preflight runs of the check script, and the control harness's own
errexit mistake, are retained under `*-attempt1/`.

The final acceptance result for this documentation commit is recorded
separately, in the recovery-04 evidence ledger and the PR description.

## Retained development failures

- `focused-dev-attempt1/`: the first corrected Debug run, before the
  double-stop finding (CTest exit 8,
  `[barrier]: control retiring: std::future_error: Promise already satisfied`),
  plus the diagnosis in `p3-stop-diagnosis/`.
- `negative-attempt1/`: the original runner's exact-output check rejecting the
  launcher's success line.
- `wrapper-controls/run-matcher-v1/` and `cmake-compat/run-*`: case-sensitive
  diagnostic matching.

Hashes for all of these are in `retained-development-failures.sha256`. The
failed first focused campaign is described above.

## Remaining PASS_REGULAR_EXPRESSION registrations

The audit found six other registrations, unchanged here and recorded as
`GIGE-MEL-QA-PASS-REGEX` in the [backlog](../mel-completion-backlog.md):

- `provider_multi_image_timing`, `provider_timing_health_observation`,
  `provider_deployment_image_agreements` and the instrumented-matrix target
  `native_deployment_image_agreements` (`CMakeLists.txt`);
- `gentl_backend_example_profile_refusal` (expects exit 3) and
  `gentl_backend_example_fixture` (`cmake/GigeMelGenTLBackend.cmake`).

## Completeness and limitations

Completeness is unchanged: 94 applicable, 32 generic, 8 delegated, 18 partial,
26 stubbed, 10 unimplemented; functional 40/94 (42.6%), surface 66/94 (70.2%).

- `GIGE-MEL-SURFACE-CAMERA-RESP-LIFECYCLE` remains open and separate.
- The focused lanes rerun only the affected regression. The other suite results
  and the installed, isolation, relocated and instrumented gates come from
  `10febcf` under the audit above.
- The barrier controls inject faults in disposable copies; they do not
  reproduce a natural 4 s scheduler stall.
- The launcher runs through `cmake -P`; `CROSSCOMPILING_EMULATOR` and
  `TEST_LAUNCHER` are not applied automatically (neither is used here).
- No physical or production camera was contacted, and nothing here qualifies
  calibration, protection, NUC or detection. The Track, Instrumentation,
  Cognex timestamp provenance, physical calibration and hardware Health/BIT
  blockers are unchanged.
