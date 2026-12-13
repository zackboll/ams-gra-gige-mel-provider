# GIGE-MEL-QA-004 validation

Design: [GIGE-MEL-QA-004 design](GIGE-MEL-QA-004-design.md). This record
covers the local and rehearsal qualification. The hosted GitHub Actions
results (run, artifact, duration and size) are recorded on the pull request
because they come after this commit.

## Source and environment

| Item | Value |
| --- | --- |
| Starting `origin/main` | `b293fdd19dba6e1afe20b79f9f6ef32189f99128`, tree `0823bb33403a0ff753d795da0c36f691d7c65ec6` (PR #81 and QA-003-R1 corrections) |
| Tested implementation commit | `a4b70fbfc9d3c439e9316b19a5784233b3131b46`, tree `f23fc9c86f139c3e851f227a25eef4dac86942e3` |
| Later commits | This record and the evidence-index entry only (documentation) |
| Runner / matrix SHA-256 at the tested commit | `instrumented_tsan_lane.py` `31c0d2a3…6fad`; `instrumented_tsan_matrix.py` `b65d2a1b…f087` |
| Development host | Debian 13 x86-64, kernel 6.12, GCC 14.2.0-19 (`g++-14`), libtsan.so.2.0.0 `d4d8d0b7…30d4`, Python 3.13.5, CMake 3.31.6, Ninja 1.12.1, Meson 1.7.0 |
| Rehearsal image | `docker.io/library/ubuntu:24.04` (24.04.5 LTS) under Podman on the same host, limited to 4 CPUs / 16 GB like the hosted runner |

All QA-001 to QA-003-R1 evidence, dependency builds and worktrees were left in
place. New local evidence is under `build/qa004/` (untracked). The existing
qualified prefix (`build/qa001/ext/prefix-tsan-script`, unchanged PROVENANCE)
was reused for the local matrix. The QA-003 executables were not reused:
QA-004 builds a fresh tree with the workflow's exact configure line
(`build/qa004/sw-tsan`, `tsan` preset, `g++-14`; 37 s at `-j12`). No
production source changed, so nothing else needed rebuilding.

## Upstream archives

The archives were downloaded again from the official sources on 2026-12-13:

| Archive | Source | SHA-256 | Result |
| --- | --- | --- | --- |
| `glib-2.84.4.tar.xz` | `download.gnome.org/sources/glib/2.84/` | `8a9ea109…bb90` | Equal to the existing pin and to GNOME's published `.sha256sum` |
| `aravis-0.8.36.tar.xz` | GitHub release `AravisProject/aravis` `0.8.36` | `246deaa0…51bf` | Equal to the existing pin |
| `meson-1.7.0-py3-none-any.whl` | PyPI | `ae3f1295…bf85` | Pinned in `scripts/tsan_meson_requirements.txt` (`--require-hashes`) |

GLib 2.84.4 declares `meson_version: '>= 1.4.0'`. Ubuntu 24.04 ships Meson
1.3.2, so the hosted job installs the pinned 1.7.0 wheel, the same version
that built the qualified Debian prefix.

## Local complete matrix

Command (the inherited `TSAN_OPTIONS=halt_on_error=1` was set on purpose, as
in an ordinary hosted job):

```sh
TSAN_OPTIONS=halt_on_error=1 python3 -B scripts/instrumented_tsan_matrix.py run \
  --build build/qa004/sw-tsan --prefix build/qa001/ext/prefix-tsan-script \
  --output build/qa004/local-matrix
python3 -B scripts/instrumented_tsan_matrix.py verify --evidence build/qa004/local-matrix --require-pass
```

It ran on the working tree that became `a4b70fb`. The runner and matrix
digests recorded in `matrix-summary.json` equal those at `a4b70fb`. The record
shows `b293fdd` with five tracked changes because the run happened before the
commit.

| Result | Value |
| --- | --- |
| Build check | 9 executables; no suppression unit linked or compiled; E3 without a child suppression file; 13 CTest registrations equal to `CTEST_EQUIVALENTS` |
| Withheld inherited variables | `TSAN_OPTIONS` (the runner used its own `halt_on_error=1:second_deadlock_stack=1:help=1`) |
| Targets | **13/13 passed**, each at `stage=complete` with process cleanup complete and the requested evidence retained |
| Sanitizer reports | **0** across all retained root and child output |
| Full loopback | 20 transport scenarios (E3 included) plus the socket audit; 93.7 s |
| E3 children | 11 native (each with its own trace, runtime, flags, hooks and fingerprinted dependencies), 3 Python orchestration |
| Selected timing | Native producer complete; analyzer `validated` (3 reports) |
| Duration | 162 s total (9 s of it outside the 13 runs) |
| Evidence | 137 files, 126.2 MB (6.9 MB as `.tar.gz`); `verify --require-pass` passed |

## Clean Ubuntu 24.04 rehearsal

The hosted runner cannot be reached before the push, so every workflow step
was rehearsed in a clean `ubuntu:24.04` container. Steps:

1. Fresh clone of `a4b70fb` (no build trees and no untracked files).
2. The workflow's apt packages and the pinned Meson.
3. `provision_tsan_dependencies.sh --download-dir` from the official URLs with
   no cache.
4. The workflow's configure and build lines, with `TSAN_OPTIONS` exported as
   an ordinary job would.
5. `instrumented_tsan_matrix.py run` and `verify`.

Script: `build/qa004/ubuntu/rehearse-full.sh`.

The kernel is the Debian host kernel. The hosted runner's kernel,
`vm.mmap_rnd_bits` and disk are confirmed only by the hosted run.

### Hosted compatibility blocker found and corrected

The first provisioning-only rehearsal, at the uncommitted pre-fix script,
failed at the first Aravis build step (`build/qa004/ubuntu/rehearse-1-runpath-failure.log`):

```text
/work/qa/prefix/bin/glib-compile-resources: error while loading shared libraries:
libgio-2.0.so.0: cannot open shared object file: No such file or directory
```

Cause: Aravis runs the GLib tools installed in the prefix at build time. Those
tools have no RUNPATH, so they resolve `libgio-2.0.so.0` from the host. On the
Debian host they silently used the system GLib 2.84.4 (the same release).
On Ubuntu 24.04 a host GLib 2.80 would be used, and in the minimal image
there was none.

Correction, the smallest justified change: `LD_LIBRARY_PATH` points to the
prefix, for the Aravis configure, build and install only. No pin, option or
source changed. The next rehearsal provisioned successfully.

A second attempt failed in the rehearsal script itself (`git` was used before
it was installed), before anything was provisioned. That log is retained as
`rehearse-full-0-script-order.log`. The script was reordered.

### Rehearsal result at `a4b70fb`

| Step | Result |
| --- | --- |
| Packages | gcc-14/g++-14/libtsan2 14.2.0-4ubuntu2~24.04.2, CMake 3.28.3, Ninja 1.11.1, Python 3.12.3, Meson 1.7.0 (venv) |
| Prerequisites | 16 s |
| Provisioning (clean, no cache) | 28 s with 32 host cores available to Meson's Ninja inside 4 CPU quota (`TSAN_DEPS_JOBS=4`) |
| PROVENANCE | GLib/Aravis pins as above; `compiler: gcc-14 (Ubuntu 14.2.0-4ubuntu2~24.04.2)`; runtime `libtsan.so.2.0.0` `be955645…4556`; identity lines for sources, Meson, Ninja, pkg-config, options |
| Provider build (`-j4`) | 77 s |
| Matrix | **13/13 passed, 0 sanitizer reports**, 11 E3 native + 3 orchestration children, analyzer validated, cleanup and retention complete for every target; withheld `TSAN_OPTIONS` |
| Matrix duration | 157 s (full loopback 93.7 s) |
| Evidence | 137 files, 100.4 MB (6.4 MB as `.tar.gz`); manifest verified |

The hosted runner has four vCPUs, so the hosted dependency and provider
builds are expected to take several times longer than these figures. The
measured hosted durations are recorded on the PR.

## Guard and regression tests

| Suite | Result |
| --- | --- |
| `instrumented_tsan_lane_guard` (`tests/instrumented_tsan_lane_tests.py`, which includes the cleanup tests) | 82/82 passed, none skipped, compiled ELF controls included (31.5 s); 80 before QA-004 |
| `instrumented_tsan_matrix_guard` (`tests/instrumented_tsan_matrix_tests.py`) | 24/24 passed (0.4 s) |
| SDK-free development regression (`Debug`, `GIGE_MEL_TEST_CONTROL_AUTHORITY=ON`, fresh `build/qa004/dev`) | 72/72 CTest passed, including both guards (76 s configure + build + test) |

The new runner cases close the PR #81 retention finding:

- `test_passing_run_whose_requested_evidence_cannot_be_written_is_rejected`.
  A compiled TSan probe passes every execution check, but its `--log`
  directory does not exist. Before the fix, the run reported PASS and removed
  its work area. After the fix it is `REJECTED` at `evidence-retention`; the
  record has `retention.requested=true`, `complete=false` and the error; the
  work area is kept with the root output and the loader trace. The same run
  with a writable log still passes.
- `test_pass_whose_requested_copy_fails_keeps_the_work_area_and_is_incomplete`
  checks the `retain()` unit directly. The existing case
  `test_pass_or_unexecuted_run_removes_the_work_area` still holds: a pass
  without `--log` removes its work area and is complete.

The matrix guard cases and the requirement each one demonstrates:

| Requirement | Case |
| --- | --- |
| All 13 targets selected, once, in declared order; no control | `test_all_thirteen_required_targets_are_selected_once_in_declared_order`, `test_complete_valid_matrix_passes_with_every_required_count` |
| Registrations must match the fixed equivalents | `test_registrations_must_equal_the_fixed_equivalents` |
| Missing or duplicate (or unexpected) result fails | `test_missing_or_duplicate_target_result_fails_the_matrix` |
| Runner rejection cannot pass, even with a PASS-looking record; outer-bound kill fails | `test_runner_rejection_cannot_become_a_successful_result`, `test_runner_killed_at_the_outer_bound_fails`, `test_rejected_or_missing_record_fails`, `RealRunnerTests.test_actual_runner_rejection_is_not_counted` (real runner CLI) |
| Incomplete cleanup fails | `test_incomplete_cleanup_fails_acceptance` |
| Missing E3 child evidence fails (record and retained files) | `test_missing_e3_child_evidence_fails_acceptance`, `test_e3_child_with_unapproved_runtime_configuration_or_stock_glib_fails` |
| Missing selected-timing validation fails | `test_missing_selected_timing_validation_fails_acceptance` |
| Failure to retain requested evidence fails | `test_failure_to_retain_requested_evidence_fails_acceptance` |
| Existing evidence cannot supply stale passing results | `test_existing_evidence_directory_cannot_supply_stale_passing_results`, `test_runner_that_writes_no_new_record_cannot_reuse_an_older_one` |
| Diagnostics or contract failures in retained output fail despite a PASS record | `test_sanitizer_report_in_any_retained_output_fails_even_with_a_pass_record`, `test_retained_output_must_satisfy_the_target_contract`, `test_record_for_another_target_or_executable_fails` |
| Suppression units, E3 child file, wrong options or prefix are refused before execution | `BuildConfigurationTests` (4 cases) |
| Inherited sanitizer/loader options and credentials are not passed | `test_inherited_sanitizer_and_loader_options_are_not_passed_to_the_runner` |
| Published evidence is checkable | `test_manifest_detects_missing_changed_or_unlisted_evidence` |

The QA-001, QA-002 and QA-003 race investigations were not repeated. The
deliberate-race and timeout controls remain available locally
(`control-aravis-loopback-child-race`, `control-aravis-loopback-child-timeout`)
and are not part of the hosted matrix.

## Workflow and integrity checks

- The workflow YAML parses (`yaml.safe_load`). Its steps, bounds, permissions
  and pins were reviewed against `ci.yml` and `documentation.yml`. `actionlint`
  is not installed here; the hosted run is the definitive check.
- Action pins are the commits the existing workflows already use:
  `actions/checkout` v5.1.0 `fbc6f399…`, `upload-artifact` v6.0.0
  `b7c566a7…`. `download-artifact` v7.0.0 `37930b1c…` was verified as the tag
  commit through the GitHub API.
- `ci.yml`, `documentation.yml`, `CMakePresets.json`, `cmake/`, `src/`,
  `include/` and `tests/support/` are unchanged relative to `b293fdd`.
- `git diff --check`, `check_proprietary.py`, `vendor_upstream.py --verify`,
  `verify_json.py` and `check_qualification_evidence.py --self-test` passed.
- The stock-library Aravis configuration still links its suppression units, as
  before. Existing `build/aravis-tsan` and `build/aravis-dev` trees each show
  9 suppression-object references, and `cmake/` is unchanged.

## Hosted qualification

The first hosted run,
[49172140043](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49172140043)
at PR head `1aa64bc`, **failed** before provisioning, on two counts:

- `cat: /proc/sys/vm/mmap_rnd_bits: Permission denied`, because that
  setting is root-only;
- `Unable to download artifact(s): Artifact not found for name: aravis-instrumented-tsan-49172140043-1`,
  0.25 s after the upload was finalized, during a documented visibility
  delay.

[QA-004-R1](GIGE-MEL-QA-004-R1-design.md) records and corrects both. It
also corrects the matrix-level timeout cleanup and a provisioning check that
its Ubuntu rehearsal exposed. The results of the corrected job are recorded
on PR #82.

## Remaining limitations

- The scope and instrumentation boundaries are those of
  QE-TSAN-ARAVIS-SOFTWARE-UNSUPPRESSED:
  - libc, libstdc++, libxml2, libffi, pcre2 and zlib are uninstrumented;
  - the Python orchestration is recorded as uninstrumented;
  - the physical-camera test and the stock-library lane keep their
    suppressions.
- One matrix runs per CI run. Intermittent defects below that detection rate
  are not targeted. The 3- and 10-repetition campaigns were completed in
  QA-003 and QA-003-R1.
- Nothing is cached, so every run pays the clean provisioning cost.
- The rehearsal ran on the development host's kernel. The hosted kernel and
  `vm.mmap_rnd_bits` are confirmed only by the hosted run, which records them.
