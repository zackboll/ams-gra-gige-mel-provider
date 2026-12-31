# GIGE-MEL-QA-PASS-REGEX — Validation

**Local qualification: `QUALIFICATION_PASSED`.** The focused campaign
recorded 21 gates on one candidate with no unexpected nonzero exit. The single
nonzero row is the harness control that is designed to fail. Only test
registrations, the test launcher and its contract test, the matrix
registration check and records changed. No provider, backend, example or
build-option source changed. The [design](GIGE-MEL-QA-PASS-REGEX-design.md)
describes the inventory, the launcher contract and the matrix adaptation.

## Source identities

| Stage | Commit | Tree |
| --- | --- | --- |
| Refreshed `origin/main` (PR #105 merge) | `c3a6b98bcc96d267c74ea357d3305238ee907607` | `1bcfcad3a212a74c9318b31f8e59b8119bbd8371` |
| First candidate (preflight only, superseded) | `1f251b614ef92ec9cbad61015d19ccda482a9f86` | `7d24dd8eac2af1d23478a5ae5ded861dfe79a2a9` |
| Executable qualification candidate | `8932e2c6ed8db4ec598f13d8a831fe0e6650675a` | `6a473bc3eae5feb17213f6cbfddd0e2f71d75e44` |

The campaign ran from a clean detached worktree of the candidate. Its commit
and tree were recorded before the first gate, after each gate and after the
last gate, and every record was identical. Delivery adds only this record, the
backlog entry, the evidence index row and design wording about inventory
paths. The delivered commit and tree are in the PR body, because embedding a
commit's own hash in its contents would change that hash. The documentation
and affected-input checks run again on the delivered commit. Hosted status is
separate from these local results.

## Focused qualification

Executed 2026-12-30 00:29–00:47 EST on Debian 13 x86-64 (Linux 6.12.122) as
one transient user service. Qualification is focused on the affected inputs;
the full 26-gate SURFACE-OPTIONAL campaign is not repeated. SDK-free lanes
enabled no SDK backend, verified from each `CMakeCache.txt`. Sanitizer lanes
used the project's sanitizer options unchanged, including leak detection,
with no suppressions. Each test lane recorded its effective CTest inventory
and compared it with a baseline configured from the refreshed `origin/main`.
Each also recorded processes and UDP sockets afterwards.

| Gate | Observed result |
| --- | --- |
| Z0 harness controls | A deliberately failing gate was recorded as exit 1 without stopping the run; a passing gate was recorded as 0 |
| A1–A3 launcher controls | CTest 3.31.6, 3.24.3 and 3.28.3: 58 disposable CTest cases each (14 pass, 44 fail, each also requiring the launcher's own diagnostic) and 3 direct keyword refusals |
| A4 original defect | CTest 3.31.6: 13 original property forms credited a wrong exit status; the 13 corrected forms were rejected |
| B1 SDK-free GCC 14.2.0 Debug | 5/5 selected passed; 92 tests configured (baseline 91 + `run_with_marker_contract`) |
| B2 SDK-free GCC Release | 5/5 passed; 92 tests (baseline 91) |
| B3 SDK-free Clang 19.1.7 Debug | 5/5 passed; 92 tests (baseline 91) |
| B4 SDK-free GCC ASan/UBSan | 5/5 passed; no reports |
| B5 SDK-free GCC TSan | 5/5 passed; no reports |
| C1 native, stock Aravis 0.8.36, GCC Debug | `native_deployment_image_agreements` and `run_with_marker_contract` passed; 107 tests (baseline 106) |
| C2 native GCC ASan/UBSan | Both passed; no reports; 107 tests (baseline 106) |
| D1 GenTL, project mock producer, GCC Debug | Both examples and `run_with_marker_contract` passed; 150 tests (baseline 149) |
| D2 GenTL GCC ASan/UBSan | All three passed; no reports; 150 tests (baseline 149) |
| E0 affected-input audit | Exactly the 11 expected paths changed; nothing under `src`, `include`, `examples`, `camera_profiles`, `third_party`, `.github`, `CMakePresets.json` or the native and test support sources |
| E1 matrix and lane guards | `instrumented_tsan_matrix_tests` 49, `instrumented_tsan_lane_tests` 86 and `gentl_isolation_tests` 7, all OK |
| E2 instrumented TSan matrix | g++-14 14.2.0 after its runtime probe: 15/15 targets passed, 0 sanitizer reports, analyzer validated; the registration check accepted the 107-test instrumented tree |
| E3 independent verification | 149 evidence files (145,780,974 bytes) matched `MANIFEST.sha256`; recorded verdict PASS, 15/15, at the candidate commit |
| F1 integrity and completeness | 120 pinned upstream files and 2 nlohmann/json files verified; proprietary guard and whitespace passed; evidence index with 5 negative controls; dispositions for 125 upstream declarations against independent IR/Common checkouts; 0 active `PASS_REGULAR_EXPRESSION` (2 comment mentions) |
| F2 documentation | Doxygen site: 56 authored guides, 1,208 HTML pages, 125 source browsers; the 3 existing warnings; 120/120 rendered evidence rows link to their records |

The five selected SDK-free tests were the three affected provider tests,
`provider_optional_metadata_lifecycle` and `run_with_marker_contract`. Other
configured tests are outside the affected inputs and were not rerun; every
lane still listed and compared them in its inventory.

### Corrected registrations

No lane's inventory contained an active `PASS_REGULAR_EXPRESSION`. The
`WILL_FAIL` on `selection_example_module_no_fallback` and the
`FAIL_REGULAR_EXPRESSION` deployment-module tests were unchanged. The baseline
comparison allowed only the added test and the six recorded original values.

| Test | Launcher requirement | Child / CTest timeout | Observed |
| --- | --- | --- | --- |
| `provider_multi_image_timing` | exit 0 and the exact marker line | 25 / 30 s | Passed in B1–B5 |
| `provider_timing_health_observation` | exit 0 and the exact marker line | 25 / 30 s | Passed in B1–B5 |
| `provider_deployment_image_agreements` | exit 0 and the exact marker line | 25 / 30 s | Passed in B1–B5 |
| `native_deployment_image_agreements` | exit 0 and the full `DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE (admission only; …)` line; keeps `RESOURCE_LOCK gige_gvcp_loopback_3956` | 110 / 120 s | Passed in C1 and C2 (about 25 s) |
| `gentl_backend_example_fixture` | exit 0 and one line matching `device gentl1:9:mock-if-0mock-dev-A : .+`; `LABELS gentl` | 50 / 60 s | Passed in D1 and D2 |
| `gentl_backend_example_profile_refusal` | **exactly exit 3** and one line matching `open refused by profile/backend \(no fallback\): .*SensorWidth.*`; `LABELS gentl` | 50 / 60 s | Passed in D1 and D2 |

In D1 and D2 the refusal child printed `open refused by profile/backend (no
fallback): open 'gentl1:9:mock-if-0mock-dev-A' with profile
'mono_free_running_v1': required feature 'SensorWidth' is not present`, and
the launcher reported `child exit 3 and output line verified`.

### Launcher controls and original defect

The launcher controls were run under each of the three CTest versions. The 44
failing cases cover:

- for the marker, refusal and fixture forms: a wrong exit status after the
  correct line, a missing or wrong line, a line only on stderr, a duplicated
  line, and the expected text embedded in a longer line;
- a sanitizer-style report after the marker followed by exit 23, a timeout
  before or after the line, SIGABRT, SIGSEGV or SIGKILL after the line, and a
  missing executable;
- a different fixture device, or a longer device identifier;
- invalid configuration: both `MARKER` and `LINE_REGEX`, neither,
  `EXPECTED_EXIT=256`, or a non-numeric `EXPECTED_EXIT`;
- an argument mismatch, and each of the seven real registration forms with a
  wrong exit status.

The 14 passing cases are:

- the three forms with the correct exit and line;
- a marker without a final newline;
- verbatim transport of the native, refusal and hostile argument sets;
- each of the seven real registration forms.

Three further direct invocations confirmed that `execute_process` keywords in
the child arguments are refused.

`--reproduce-original` registered each original property form beside its
corrected form in a disposable project:

- For each of the five exit-0 tests, the original form passed after the
  marker followed by exit 1 or 66, and the corrected form failed. That is 10
  wrong statuses.
- For the refusal, the original form passed after exit 0, 1 and 66, and the
  corrected form failed. That is 3 wrong statuses.

That makes 13 credited wrong statuses. The retained
`campaign/A4-original/verdicts.json` lists each case.

### Instrumented matrix

The matrix runner does not run CTest commands, but `check_registrations` reads
the effective registrations. It now accepts `native_deployment_image_agreements`
only in the exact wrapped form, with that target's own completion line,
`CHILD_TIMEOUT=110`, the repository launcher and a `--` separator before the
unchanged consumer command. It rejects any other test that uses the launcher.
E1's negative controls reject:

- a bare consumer, a partial marker, a child timeout beyond 120 s, `LINE_REGEX`
  mode or `EXPECTED_EXIT=3`;
- another launcher file, a non-CMake executable or a missing separator;
- a different wrapped executable, or the library outside the build tree;
- an unexpected launcher registration on another target.

In E3 the native target's child was the actual consumer, run against
`libgige_mel_provider_native.so.0.1.0` and the controlled profiles.

### Preflight attempts and corrections

Disposable preflights ran the campaign script before the qualifying run. They
are retained in `build/qa-pass-regex/preflight-1f251b6/` and
`build/qa-pass-regex/preflight-8932e2c/`. None of their results are credited
above.

- **B1, first attempt** (`run-b1-attempt1`). The tests passed 5/5, but the
  runner's cache assertion treated `CMAKE_CXX_COMPILER=/usr/bin/g++` as a
  regular expression, and the `+` broke the match. The runner now compares
  cache values exactly. This was a qualification-infrastructure defect.
- **C1 on `1f251b6`**. The new effective-inventory check rejected the native
  registration. CTest resolves `$<TARGET_FILE:gige_mel_provider_native>` to
  the versioned `libgige_mel_provider_native.so.0.1.0`. The check expected
  `libgige_mel_provider_native.so` and relied on `realpath`, which makes the
  two equal only after a build creates the symlink. The earlier development
  pass came from an already-built tree, so that result depended on order.
  This was a defect in the new test, not in the registration. Review of the
  same code found that it took the launcher and its own script from the
  checkout running the check instead of the build tree's configured source.
- **E0 on `1f251b6`**. The audit compared sorted path lists, but the runner's
  locale sorted `cmake/…` before `CMakeLists.txt`. The runner now uses
  `LC_ALL=C sort`. This was a qualification-infrastructure defect.

Relative to `1f251b6`, candidate `8932e2c` changes only
`tests/run_with_marker_tests.py`:

- Each `{build}/` argument is treated as that file in the build tree. Only a
  numeric shared-library version suffix is allowed.
- The launcher and the registered script are taken from
  `CMAKE_HOME_DIRECTORY` and must be byte-identical to the checked copies.
- New listing mutations, all rejected: a foreign child executable, and a
  build argument that is outside the build tree or renamed.

Registrations did not change. A preflight of `8932e2c` passed Z0, A1–A4, B1,
C1 (from a fresh, unbuilt tree), D1, E0, E1 and F1. The qualifying campaign
then ran every gate once, and no gate was retried.

### Retained evidence

The local evidence root is `build/qa-pass-regex/campaign/` in the feature
worktree. It is not published. It contains:

- `ledger.tsv`, `terminal.txt` (`QUALIFICATION_EXIT=0`),
  `identity-before.txt` and `identity-after.txt`;
- per-gate `.log`, `.exit` and `.identity-after.txt` files;
- per-lane inventories, baseline inventories, CTest logs, JUnit XML, and
  process and UDP snapshots;
- the launcher control verdicts, the original-defect project, and the matrix
  evidence with its manifest.

The runner is `build/qa-pass-regex/qualify.sh`. Its SHA-256 at launch was
`599020b4b4807ba7394a0fece4b0ced0c5620c19a88df5b98d66ac9a9b254426`, and it
was unchanged afterwards.

### Not executed

- **Other SDK-free, native and GenTL tests.** Their registrations and
  executables are unchanged (E0), and every lane still compared their
  inventory entries.
- **The Pleora configuration.** No affected registration is Pleora-only.
- **Physical cameras.** No hardware behavior changed.
- **The historical native acceptance and relocation campaigns.** The
  instrumented matrix covers the changed registration check.
- **Hosted CI.** It is checked once on the PR and reported separately.

## Completeness

No MEL operation changed. Applicable operations remain 94: generic 32,
delegated 8, partial 18, stubbed 26 and missing 10. Functional remains
**40/94 (42.6%)** and surface **66/94 (70.2%)**.
