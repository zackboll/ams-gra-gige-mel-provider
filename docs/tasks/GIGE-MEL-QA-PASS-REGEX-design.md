# GIGE-MEL-QA-PASS-REGEX — Exit-status-aware CTest acceptance

## Baseline and scope

Start from refreshed `origin/main` at `c3a6b98bcc96d267c74ea357d3305238ee907607`
(tree `1bcfcad3a212a74c9318b31f8e59b8119bbd8371`), the merge of PR #105, which
contains its reviewed head `50089cc53c82fd0bbb87e90b62662765c3632827`. Work is in
a separate `feature/gige-mel-qa-pass-regex` worktree. This change touches test
qualification infrastructure only. Production provider code, examples, device
configuration, error semantics, scenario assertions, public interfaces,
dependency pins, sanitizer settings and MEL completeness are unchanged.

## The false-pass mechanism

When a test has
[`PASS_REGULAR_EXPRESSION`](https://cmake.org/cmake/help/v3.31/prop_test/PASS_REGULAR_EXPRESSION.html),
CTest decides the result from the output alone and ignores the process exit
code. A test that prints its completion line and then exits 1, 66 or 23 (for
example, after an exit-time LeakSanitizer report) is credited as passed.
[SURFACE-OPTIONAL-R1](GIGE-MEL-SURFACE-OPTIONAL-R1-validation.md#p2-exit-status-ignored-by-pass_regular_expression)
reproduced this and moved one registration to `tests/run_with_marker.cmake`.

## Inventory

An audit of every tracked file found eight `PASS_REGULAR_EXPRESSION` mentions
in CMake sources. Two are not properties: the explanatory comment beside the
R1 registration and the launcher's own header. The other six are active
properties. The effective `ctest --show-only=json-v1` inventories of the
unchanged `main` confirm exactly those six, each in the configurations that
register it. No generated registration, helper script, or other backend
configuration sets the property. Mentions in documentation are historical
records. No deliberate reproduction is tracked; reproductions run only in
disposable projects.

| Registration | Source | Configuration | Producer's own verdict | Former property |
| --- | --- | --- | --- | --- |
| `provider_multi_image_timing` | `CMakeLists.txt` | all | prints the marker last, then `return 0`; any failed scenario returns 1 without it | `MSTREAM007_TIMING_COMPLETE 13 scenarios` |
| `provider_timing_health_observation` | `CMakeLists.txt` | all | same | `DEPLOY003R1_TIMING_HEALTH_COMPLETE 2 scenarios` |
| `provider_deployment_image_agreements` | `CMakeLists.txt` | all | same (`deployment_agreements::run`) | `DEPLOY003_AGREEMENTS_COMPLETE 7 scenarios` |
| `native_deployment_image_agreements` | `CMakeLists.txt` | Aravis + native factory | prints `DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE (admission only; no Image delivery or timestamp claim)`, then `return 0`; the `FAIL:` path returns 1 | `DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE` |
| `gentl_backend_example_fixture` | `cmake/GigeMelGenTLBackend.cmake` | GenTL backend + examples | prints `device <id> : <name>` lines, `return 0`; enumeration failure returns 1 | `device gentl1:9:mock-if-0mock-dev-A` |
| `gentl_backend_example_profile_refusal` | same | same | prints `open refused by profile/backend (no fallback): <reason>` and returns **3**; a successful open prints `sensor …` and returns 0 | `open refused by profile/backend \(no fallback\): .*SensorWidth` |

`provider_optional_metadata_lifecycle` already uses the launcher and stays
byte-for-byte compatible. Two other properties are out of scope because
neither credits output: `selection_example_module_no_fallback` keeps its
`WILL_FAIL`, and `deployment_modules_<adapter>` keeps its
`FAIL_REGULAR_EXPRESSION`.

## Ordinary success versus expected refusal

The five success tests must exit 0 and print their completion evidence.

The GenTL refusal test is different. The example exits with status 3 when the
unchanged default profile refuses the fixture device. That status is the
evidence that the device was refused with no fallback. The other statuses mean
something else:

- exit 0 means the device opened;
- exit 1 means enumeration or close failed;
- a signal means a crash.

`WILL_FAIL` would accept every nonzero status, including 1, 66 and signals, so
it is not used. The refusal test requires exactly 3.

## Launcher contract

`tests/run_with_marker.cmake` (still `cmake_minimum_required(VERSION 3.24)`)
accepts a test only if both of these hold.

**Exit status.** `execute_process` must report exactly the decimal status
`EXPECTED_EXIT` (0–255, default 0). A timeout, signal or launch failure
produces text instead of a number, for example:

- `Process terminated due to timeout`
- `Subprocess aborted`
- `No such file or directory`

That text can never equal a number, so it cannot satisfy any expected status.

**Evidence.** Exactly one stdout line must satisfy the evidence mode. Exactly
one of the two modes is given:

- `MARKER`: the whole line equals the marker (unchanged R1 behavior).
- `LINE_REGEX`: the whole line matches the regular expression. The expression
  is anchored as `^(…)$` and evaluated per line, so it cannot span lines or
  match part of a longer line.

Missing evidence fails. Duplicate evidence fails. Stderr is never searched.

Other properties:

- **Output.** Child stdout and stderr are echoed as they arrive, so CTest logs
  and JUnit keep late sanitizer output.
- **Timeouts.** `CHILD_TIMEOUT` is required and must be below the CTest
  `TIMEOUT`, so the launcher reports the child timeout itself.
- **Arguments.** Child arguments are passed to `execute_process` through
  `cmake_language(EVAL)` as quoted arguments. This preserves empty arguments,
  spaces, `;`, brackets, quotes, backslashes and `$`. An argument that is an
  `execute_process` keyword is refused, never reinterpreted.
- **Configuration errors.** Both modes, neither mode, or a non-numeric or
  out-of-range status fails closed.
- **Diagnostics.** They are kept as a plain string, because a marker may
  contain `;`.

The existing optional-metadata registration is unchanged: same `MARKER`,
`CHILD_TIMEOUT=25` and success line
`run_with_marker: child exit 0 and marker verified`.

## Registrations

| Test | Evidence | Expected exit | Child / outer timeout | Kept |
| --- | --- | --- | --- | --- |
| `provider_multi_image_timing` | `MARKER` (unchanged text) | 0 | 25 s / 30 s | name, mode `timing` |
| `provider_timing_health_observation` | `MARKER` (unchanged text) | 0 | 25 s / 30 s | name, mode `timing-health-r1` |
| `provider_deployment_image_agreements` | `MARKER` (unchanged text) | 0 | 25 s / 30 s | name, mode `deployment` |
| `native_deployment_image_agreements` | `MARKER` = the consumer's full completion line | 0 | 110 s / 120 s | `RESOURCE_LOCK gige_gvcp_loopback_3956`, native factory and controlled profile directory arguments, registration condition |
| `gentl_backend_example_fixture` | `LINE_REGEX device gentl1:9:mock-if-0mock-dev-A : .+` | 0 | 50 s / 60 s | `LABELS gentl`, producer argument |
| `gentl_backend_example_profile_refusal` | `LINE_REGEX open refused by profile/backend \(no fallback\): .*SensorWidth.*` | **3** | 50 s / 60 s | `LABELS gentl`, producer and composite device arguments |

**Native marker.** A whole-line requirement must use the exact line the
consumer prints, so the marker is the full completion line, not the former
prefix. It is the same line the matrix runner already uses
(`NATIVE_ADMISSION_COMPLETION`).

**GenTL expressions.** Both keep the former requirement and anchor it to one
whole line:

- The fixture form adds only the example's ` : <name>` separator, so a longer
  device identifier cannot match.
- The refusal form adds a trailing `.*`, so `SensorWidth` may still appear
  anywhere in the reason, as before.

**Timeouts.** Each child budget is below its outer CTest budget, so the
launcher reports a child timeout itself before CTest stops it:

- The three provider tests keep the existing optional-metadata form: 25 s
  child and 30 s outer, a 5 s margin.
- The native and GenTL tests use 110 / 120 s and 50 / 60 s, a 10 s margin.

No outer budget is reduced.

## Instrumented matrix

The QA-004 matrix does not run CTest commands. The runner launches each fixed
contract's executable itself and verifies, from its own records:

- the process trace and loaded libraries;
- the output contract;
- cleanup and retained evidence.

Only `check_registrations` reads CTest. It requires the 15 software
registrations to equal `CTEST_EQUIVALENTS`, and each command to run its
contract's executable, mode and build-relative arguments. A wrapped
registration would fail that check, so two small additions adapt it:

- `instrumented_tsan_lane.CTEST_LAUNCHED` names the one wrapped registration
  and its child timeout; `CTEST_LAUNCHER` names the launcher.
- `instrumented_tsan_matrix.unwrap_launcher` accepts only this exact form:
  `cmake -DMARKER=<the contract's completion> -DCHILD_TIMEOUT=110 -P
  <this repository>/tests/run_with_marker.cmake -- …`. It returns the inner
  command, which the unchanged argument and build-tree checks then verify.
  Any other launcher use, by this registration or another, is rejected.

The following are unchanged:

- target definitions, contracts and completion lines;
- executable admission and CMake/Ninja identity checks;
- loaded-library and instrumentation checks;
- supervision, cleanup and manifests;
- the 15-target count.

No suppression is added. The guards gain controls for the wrapped form. Each
of these is rejected:

- a bare consumer, with no launcher;
- a partial marker;
- a larger child timeout;
- the regex mode;
- a nonzero expected exit;
- a launcher file from another tree;
- a non-cmake command;
- a missing `--` separator;
- a wrong inner executable or argument;
- an unexpected wrapped target.

## Regression and inventory

`tests/run_with_marker_tests.py` is registered as the SDK-free CTest
`run_with_marker_contract`. It has two parts.

**Launcher controls.** A disposable CTest project (CMake 3.24 minimum)
registers deterministic Python children through the real launcher. Each case
must produce both its expected CTest verdict and the launcher's own
diagnostic, so a pass for the wrong reason fails. Three direct checks also
confirm that `execute_process` keywords in child arguments are refused.

**Effective inventory.** For its own build tree it reads
`ctest --show-only=json-v1` and checks that:

- each launcher registration is present exactly when its options enable it;
- each has its exact launcher arguments, child command, `TIMEOUT`, labels and
  resource locks. The launcher and the registered script must be in the build
  tree's configured source (`CMAKE_HOME_DIRECTORY`) and identical to the
  checked copies. A `{build}/` child argument must name that file in the build
  tree. A shared library may carry its numeric version suffix, because
  `$<TARGET_FILE>` resolves to that name. The check does not rely on symlinks
  that exist only after a build;
- each child timeout is below the CTest `TIMEOUT`;
- no test has `PASS_REGULAR_EXPRESSION`, `DISABLED` or a skip property;
- only `selection_example_module_no_fallback` has `WILL_FAIL`.

The check then mutates the real listing one property at a time, and every
mutation must be rejected. With `--baseline`, it also compares against the
same configuration before this change. The only allowed differences are the
one added test and the six recorded original values.

**Self-registration (R1).** The regression also checks its own registration.
It must be exactly the `CMakeLists.txt` form:

```
<_Python3_EXECUTABLE> -B <CMAKE_HOME_DIRECTORY>/tests/run_with_marker_tests.py
    --cmake <CMAKE_COMMAND> --ctest <CMAKE_CTEST_COMMAND> --build <CMAKE_CACHEFILE_DIR>
```

Each value comes from the checked tree's `CMakeCache.txt`. That cache
directory must be the checked build tree, and the registered script must be
identical to the running one. The only allowed properties are `TIMEOUT 60`
and a `WORKING_DIRECTORY` equal to the build tree. Any added option
(`--inventory-only`, `--reproduce-original`, `--baseline`, `--keep`) or
positional argument is rejected, since it would drop or redirect a required
control. So is any missing or substituted tool, build directory, script or
`-B`. These are mutations of the real listing, like the others.

The CTest form lists the tree with the cache's `CMAKE_CTEST_COMMAND`, never with
the `--ctest` it was given, and requires its own `--cmake` and `--ctest` to be
the cached ones. A registration that substitutes or swaps the tools therefore
fails with the self-registration reason, not an unrelated tool error, before
any control runs.

**Command-line modes (R1).** Every mode is explicit. The script refuses with
exit 2, before creating anything, an invocation that names no mode, or any
combination that would skip or ignore a requested check:

| Mode | Invocation | Runs |
| --- | --- | --- |
| controls + inventory | `--build DIR` [`--baseline JSON`] [`--keep DIR`] | command-line controls, launcher controls, keyword refusals, then the inventory (the CTest form) |
| controls | `--controls-only` [`--keep DIR`] | the controls only (qualification gates A1–A3) |
| inventory | `--inventory-only --build DIR` [`--baseline JSON`] [`--ctest C`] | inventory only (qualification lanes) |
| reproduce-original | `--reproduce-original DIR` [`--cmake C`] [`--ctest C`] | original-defect reproduction only |

`--cmake` and `--ctest` are accepted only where the mode uses them.

An invocation with no mode is refused, so a registration that loses `--build`
cannot silently skip the inventory. So are `--inventory-only` and
`--baseline` without `--build`, and the following:

- two modes together;
- `--build` or `--baseline` with `--controls-only`;
- `--keep` or `--cmake` with `--inventory-only`;
- any inventory or control option with `--reproduce-original`;
- a repeated option;
- an abbreviation;
- an extra argument;
- a `--build` without `CMakeCache.txt`;
- a missing baseline;
- an existing `--keep` or `--reproduce-original` directory.

Two further rules apply inside a build tree of this project, which is CTest's
working directory for the registration:

- Only the `--build` form may run there, so a registration edited to another
  mode is refused.
- The `--build` form must run in the tree it names. Otherwise a registration
  pointing at another, correctly configured tree would check that tree's
  registrations instead of its own.

The `--build` form checks its own registration first, then runs the controls.
The controls execute these refusals as child processes and confirm that each
valid form parses to its mode.

`--reproduce-original` writes a retained disposable project that registers the
six original property forms beside their corrected forms. It is evidence only
and is not registered as a test. The new CTest adds exactly one test to each
configured inventory.

Qualification and results are in the
[validation record](GIGE-MEL-QA-PASS-REGEX-validation.md). No MEL operation
changes, so the [completeness dashboard](../mel-completeness.md) is unchanged.
