# GIGE-MEL-QA-PASS-REGEX-R1 — Fail-closed regression command line

**Local qualification: `QUALIFICATION_PASSED` (attempt 2).** Independent
review of PR #106 accepted the six registration corrections. It found that
`tests/run_with_marker_tests.py` could silently skip a requested check, and
that its own `run_with_marker_contract` registration was not validated. This
correction changes only that script and the
[design](GIGE-MEL-QA-PASS-REGEX-design.md). The six registrations,
`tests/run_with_marker.cmake`, `CMakeLists.txt`, the instrumented matrix,
production code, sanitizer settings, dependency pins and MEL completeness are
unchanged. The [original record](GIGE-MEL-QA-PASS-REGEX-validation.md) still
covers the registration corrections.

## Source identities

| Stage | Commit | Tree |
| --- | --- | --- |
| Refreshed `origin/main` (PR #105 merge) | `c3a6b98bcc96d267c74ea357d3305238ee907607` | `1bcfcad3a212a74c9318b31f8e59b8119bbd8371` |
| Reviewed PR #106 head | `d0403ca5756c424847cfe2ff5a949b88e1cb06eb` | `82d72e81e10cfb05bb1cad9cf5330ded00de73a8` |
| Attempt 1 candidate (failed G1, superseded) | `d4c69cb1fca17609eb74a8c99b8f33ebd8cbd52f` | `f5b67a94d5b3a9e2e48a1ab88e4a1bc14b901449` |
| Qualified candidate (attempt 2) | `e6dc8e8150308859adeec79869bb346e373f87ee` | `c5c98a2404fde5a06abe5c014a597686ebcf75c5` |

The candidate differs from the reviewed head only in
`tests/run_with_marker_tests.py` and the design. Delivery adds only this
record, the backlog entry and the evidence index row. The delivered commit is
identified in the PR, for the same reason as in the original record.

## Findings and correction

**Reviewed defect (gate R0, reviewed head).** Each of these exited 0 having
checked nothing it was asked to check:

- `--inventory-only` without `--build`: no output;
- `--baseline FILE` without `--build`: ran the launcher controls only, with
  no baseline comparison;
- `--inventory-only --build DIR --keep DIR --cmake /nonexistent/cmake`: the
  `--keep` and `--cmake` options were silently ignored.

On the reviewed head, these registrations of `run_with_marker_contract`
still passed through CTest (G1):

- the registration without `--build`;
- `--cmake` replaced by `--inventory-only`, which drops the launcher controls;
- `--build` naming another configured tree.

**Command-line modes.** Every mode is explicit:

| Mode | Invocation |
| --- | --- |
| Controls + inventory (the CTest form) | `--build DIR` |
| Controls only | `--controls-only` |
| Inventory only | `--inventory-only --build DIR` |
| Original-defect reproduction | `--reproduce-original DIR` |

The script exits 2 before creating anything if:

- no mode is named, or two are;
- `--inventory-only` or `--baseline` is given without `--build`;
- an option is given that the chosen mode would ignore;
- an option is repeated or abbreviated, or there is an extra argument;
- a path is invalid, a baseline is missing, or an output directory already
  exists;
- a mode other than `--build` is run inside a build tree of this project.

The `--build` form exits 1 unless it runs in the tree it checks.

**Self-registration.** The `--build` form first checks its own registration
against the configured cache (`SELF_REGISTRATION_ACCEPTED`). The command must
be exactly:

`_Python3_EXECUTABLE -B <CMAKE_HOME_DIRECTORY>/tests/run_with_marker_tests.py
--cmake CMAKE_COMMAND --ctest CMAKE_CTEST_COMMAND --build CMAKE_CACHEFILE_DIR`

- The registered script must be byte-identical to the running script.
- The properties must be exactly `TIMEOUT 60` and `WORKING_DIRECTORY` equal to
  the build tree.
- The tree is listed with the cached CTest, and the invocation's own
  `--cmake` and `--ctest` must equal the cached tools.

**Controls in every CTest run.**

- 27 refused command lines, each run as a child process and required to exit 2
  with its reason and no side effects;
- 7 valid command lines, each parsed to its mode;
- 24 rejected mutations of the real self-registration listing;
- the existing 58 launcher cases, 3 keyword refusals and inventory mutations.

**Timeout wording.** The design now states the actual margins between the
child timeout and the CTest timeout:

| Tests | Child / CTest timeout | Margin |
| --- | --- | --- |
| Provider | 25 s / 30 s | 5 s |
| Native | 110 s / 120 s | 10 s |
| GenTL | 50 s / 60 s | 10 s |

## Attempt 1 (failed, retained)

Attempt 1 ran on `d4c69cb` on 2026-12-30, 23:20–23:27 EST. Its result was
`QUALIFICATION_EXIT=1`: 22 of 23 gates passed and G1 failed.

The CTest form had listed the tree with the `--ctest` it was given. A
registration with `--cmake` and `--ctest` swapped therefore failed with
`ctest --show-only failed: CMake Error: Unknown argument
--show-only=json-v1` rather than the stated self-registration reason. The
weakened registration was not accepted. However, G1 requires the stated
reason, so the gate failed as designed.

Commit `e6dc8e8` lists the tree with the cached `CMAKE_CTEST_COMMAND` and
compares `--cmake` and `--ctest` with the cache. A development check
(`r1-dev-fix/`) confirmed the change before attempt 2:

- the unmodified registration passed;
- the swapped and `--ctest ctest` registrations failed with `own registration`
  and the command and invocation mismatches.

Attempt 1's evidence is unchanged under `build/qa-pass-regex/r1/campaign/`.

## Focused qualification

Attempt 2 ran on 2026-12-31, 14:28–14:34 EST, on Debian 13 x86-64 (Linux
6.12.122). It ran as one transient user service from a clean detached
worktree of the candidate. The result was `QUALIFICATION_EXIT=0`: 23 gates,
and the only nonzero row is the harness control that is designed to fail.

The commit and tree of both the candidate and the reviewed head were the same
before the first gate, after each gate and after the last. Sanitizer lanes
used the project's options unchanged, with no suppressions. Each lane's CTest
log contained no ASan, LSan, UBSan or TSan report.

Each test lane:

- compared its effective inventory with a baseline configured from
  `origin/main`, which differs only by `run_with_marker_contract`;
- ran `run_with_marker_contract` in its registered CTest form.

| Gate | Observed result |
| --- | --- |
| Z0 harness controls | A deliberately failing gate was recorded as exit 1 without stopping the run; a passing gate was recorded as 0 |
| R0 reviewed defect | On `d0403ca`: `--inventory-only` alone, `--baseline` without `--build`, and ignored `--keep`/`--cmake` each exited 0 having skipped the requested check |
| A1–A3 controls only | CMake/CTest 3.31.6, 3.24.3 and 3.28.3: 27 refused and 7 valid command lines; 58 launcher cases (14 pass, 44 fail) and 3 keyword refusals |
| A4 original defect | 13 original property forms credited a wrong exit status; the 13 corrected forms were rejected |
| A5 direct refusals | 14 invocations, independent of the script's own table: each exited 2 with its reason and created nothing, or exited 1 for "runs in the build tree it checks" or for tools other than the configured ones |
| B1–B3 SDK-free GCC 14.2 Debug, GCC Release, Clang 19.1.7 Debug | 5/5 selected passed; 92 tests (baseline 91); self-registration accepted; 64 inventory mutations rejected |
| B4–B5 SDK-free GCC ASan/UBSan, GCC TSan | 5/5 passed; no sanitizer report |
| C1–C2 native, stock Aravis 0.8.36, GCC Debug and ASan/UBSan | `native_deployment_image_agreements` and `run_with_marker_contract` passed; 107 tests (baseline 106); 78 inventory mutations rejected |
| D1–D2 GenTL, project mock producer, GCC Debug and ASan/UBSan | Both examples and `run_with_marker_contract` passed; 150 tests (baseline 149); 88 inventory mutations rejected |
| G1 registration mutants | 16 `git archive` copies, each with one edit to the real registration, configured with the `dev` preset and run through CTest (below) |
| E0 affected-input audit | Only `tests/run_with_marker_tests.py` and the design differ from the reviewed head; nothing changed under the production, profile, pin or CI paths since `origin/main` |
| E1 matrix and lane guards | `instrumented_tsan_matrix_tests` 49, `instrumented_tsan_lane_tests` 86 and `gentl_isolation_tests` 7, all OK |
| E2 instrumented configuration | The matrix's g++-14 TSan configuration: inventory accepted, 107 tests, 78 mutations rejected (configured, not run) |
| F1 integrity and completeness | Pins (120 upstream, 2 nlohmann/json), proprietary guard, whitespace, evidence index self-test, traceability and completeness against independent IR/Common checkouts; 0 active `PASS_REGULAR_EXPRESSION`; the 5 s and 10 s margins present |
| F2 documentation | 1,208 HTML pages and 125 source browsers verified at the candidate; the 3 existing warnings |

The five SDK-free tests were the three affected provider tests,
`provider_optional_metadata_lifecycle` and `run_with_marker_contract`.

### Registration mutants (G1)

Each mutant edits only the `run_with_marker_contract` registration in a
disposable copy. The candidate must fail each mutant through CTest with the
stated reason, and pass the unmodified copy. The "Reviewed head" column shows
the same edit applied to `d0403ca` (witness forms only).

| Mutant | Candidate (reason required) | Reviewed head |
| --- | --- | --- |
| Unmodified | Passed | Passed |
| No-op: `--build` removed | Failed: no mode | **Passed** |
| `--inventory-only` added | Failed: would be ignored in inventory mode | — |
| `--cmake` replaced by `--inventory-only` (launcher controls dropped) | Failed: inventory mode refused in a build tree of this project | **Passed** |
| `--build` replaced by `--controls-only` (inventory dropped) | Failed: controls mode refused in a build tree of this project | — |
| `--reproduce-original` added | Failed: would be ignored in reproduce-original mode | — |
| `--build` naming another configured tree | Failed: runs in the build tree it checks | **Passed** |
| `--build` naming the source tree | Failed: not a configured CMake build tree | — |
| `-B` dropped | Failed: `run_with_marker_contract: command` | — |
| `--cmake cmake` (not the configured tool) | Failed: `run_with_marker_contract: command` | — |
| `--cmake` missing | Failed: `run_with_marker_contract: command` | — |
| `--ctest` missing | Failed: `run_with_marker_contract: command` | — |
| `--cmake` and `--ctest` swapped | Failed: `run_with_marker_contract: command`, plus both invocation mismatches | — |
| `--keep` added | Failed: `run_with_marker_contract: command` | — |
| `--baseline` added | Failed: `run_with_marker_contract: command` | — |
| `TIMEOUT 120` | Failed: `run_with_marker_contract: properties` | — |

### Retained evidence

The local evidence is not published. It is in the feature worktree under
`build/qa-pass-regex/r1/`:

- **`attempt2/campaign/`** (this result):
  - `ledger.tsv`, `terminal.txt` (`QUALIFICATION_EXIT=0`), `gate-count.txt`
    and the identity records;
  - per-gate logs, exit codes and identity records;
  - per-lane inventories, baselines, CTest logs, JUnit XML, and process and
    UDP snapshots;
  - the launcher controls;
  - `G1-mutants/` with each mutant's `mutation.diff`, `ctest.log` and
    `verdicts.json`.
- **`campaign/`**: the failed attempt 1, unchanged.

The runners are `build/qa-pass-regex/qualify-r1.sh` and `r1-mutants.py`.
Their SHA-256 at launch, in `attempt2/tooling.sha256`, were:

- `qualify-r1.sh`: `5a818dfc3bf38c75675a6515c38e4443bde6dd024dbc02f1642f56168694f854`
- `r1-mutants.py`: `d6639653f1520ed396a4a5a7f701d3f0e1e597fb90a468b49e4a1335dcf45560`

Both were unchanged afterwards.

### Not executed

- **The full instrumented TSan matrix.** Its inputs are byte-identical to the
  reviewed head (E0): the registrations, the launcher, the matrix and lane
  scripts, and all production and test sources. The original record shows it
  passed 15/15 on those inputs, and hosted CI on `d0403ca` passed the
  instrumented job. R1 changes only the Python contract test, which the matrix
  does not execute. E1 reran the guards and E2 configured the matrix's TSan
  tree and accepted its inventory.
- **Other SDK-free, native and GenTL tests.** Their registrations and
  executables are unchanged, and each lane still compared their inventory
  entries.
- **Pleora configurations, physical cameras and historical native campaigns.**
  No affected input is involved.
- **Hosted CI.** It is checked once on the PR and reported separately.

## Completeness

No MEL operation changed. Applicable operations remain 94: generic 32,
delegated 8, partial 18, stubbed 26 and missing 10. Functional remains
**40/94 (42.6%)** and surface **66/94 (70.2%)**.
