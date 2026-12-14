# GIGE-MEL-QA-004-R1 validation

Design: [GIGE-MEL-QA-004-R1 design](GIGE-MEL-QA-004-R1-design.md).

This record covers the local work and the container rehearsal. **A container
rehearsal is not hosted execution.** The hosted results of the corrected job
(run, artifact ID, sealed identity, durations and size) are recorded on PR #82,
because they come after this commit.

## Source

| Item | Value |
| --- | --- |
| Reviewed HEAD (QA-004) | `1aa64bcbcf1daa64e3f706027cd51255dafe0651`, tree `05f653c48b8a1f51c8cdf4b9a339a7101676d7d3` |
| Failed hosted run | [49172140043](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49172140043) (job 151265164311), merge commit `779df4377bfecb227ffd9100622646af98933233` |
| Corrected implementation | `4a5f44f134862bd561d2423a56216aa0113ceca0` (workflow, matrix supervision, publication, probe, tests) |
| Provisioning fix found by the rehearsal | `d354864d9c2e8b3c7289f1969a8af485b20e721c`, tree `7b493eb8d8043d2fdead401191df94fc46ec0f4b`: **the tested commit** of the container rehearsal |
| Later commit | This record, the R1 design and the documentation updates only |

The local matrix used the existing verified prefix, so the provisioning fix
does not affect it. The matrix and runner scripts it ran are byte-identical
at `4a5f44f` and `d354864`.

## Original hosted failure (retained)

The complete log is `build/qa004r1/hosted/run-49172140043.log` (606
lines). The artifact was downloaded again later, by its ID, with
`published_evidence.py fetch`: `build/qa004r1/hosted/fetched-16700602085/`.

Errors, exactly as logged:

```text
2026-12-13T22:24:31.1881229Z cat: /proc/sys/vm/mmap_rnd_bits: Permission denied
2026-12-13T22:24:31.1895184Z ##[error]Process completed with exit code 1.
2026-12-13T22:24:32.0213312Z Artifact aravis-instrumented-tsan-49172140043-1.zip successfully finalized. Artifact ID 16700602085
2026-12-13T22:24:32.2682843Z ##[error]Unable to download artifact(s): Artifact not found for name: aravis-instrumented-tsan-49172140043-1
        Please ensure that your artifact is not expired and the artifact was uploaded using a compatible version of toolkit/upload-artifact.
```

Hosted environment, as recorded before the failure: image `ubuntu24`
20261129.29.1; Ubuntu 24.04.5 LTS; `Linux 7.0.0-1020-azure x86_64`; 4 CPUs;
15 983 MB; gcc-14/g++-14 14.2.0-4ubuntu2~24.04.2;
`/usr/lib/x86_64-linux-gnu/libtsan.so.2.0.0`; Python 3.12.3; CMake 3.31.6;
Ninja 1.13.2; Meson 1.7.0.

| Hosted kernel observation | Status |
| --- | --- |
| `vm.mmap_rnd_bits` | **Unavailable** to the runner user (permission denied). The value was never observed. |
| All other settings | Not recorded by QA-004. R1's probe records them on the next hosted run. |

Evidence for the artifact cause:

- **The artifact existed and was intact.**
  `GET /repos/.../actions/runs/49172140043/artifacts` lists `16700602085`:
  name as above, 1160 bytes, not expired, digest
  `sha256:c0a9617769313c6bf745671c2495409cd9c16c6cc450f86dade6339d8db04415`,
  created `22:24:31Z`. The R1 retrieval by ID downloaded a zip with exactly
  that SHA-256, containing the 3 files the upload reported (`source-identity.txt`,
  `provisioning/packages.txt`, `provisioning/runner-environment.txt`).
- **The pinned actions are compatible.** Both bundle `@actions/artifact`
  5.0.1, taken from the `package-lock.json` of each pinned commit.
- **The lookup by name does not retry.** Download by name is one
  `ListArtifacts` request with a name filter, with no retry (the
  `getArtifactInternal` source in the pinned `dist/index.js`).
- **The failure matches a documented delay.** The lookup failed 0.25 s
  after finalization. This matches
  [actions/download-artifact#505](https://github.com/actions/download-artifact/issues/505):
  same action versions, same error, 0.2 to 0.9 s after finalization, and
  the issue is open.
- **The retrieval refuses a mismatch.** Asking for the same artifact with a
  different run fails: `FAIL: published evidence: artifact belongs to run 49172140043, not 1`.

## Local complete matrix

Debian 13 x86-64, kernel 6.12.121, `g++-14` 14.2.0-19, libtsan.so.2.0.0
`d4d8d0b7…`.

**Reuse of existing artifacts.** The qualified prefix
`build/qa001/ext/prefix-tsan-script` was reused: its PROVENANCE SHA-256
`cf489746…eec2` is unchanged since QA-004. The QA-004 build tree
`build/qa004/sw-tsan` was reused after re-validation:

- R1 edited `CMakeLists.txt` (the guard timeout only), which makes
  `build.ninja` older than its input. The runner's up-to-date admission
  check correctly refused 7 targets on that ground.
- That invalid first attempt is retained:
  `build/qa004r1/local-matrix-0-invalid-stale-buildninja{,.log}` (6/13 PASS,
  `executable is out of date with its build tree`).
- The tree was reconfigured and rebuilt. No executable was relinked, and all
  nine qualification executables are byte-identical before and after
  (`build/qa004r1/logs/executables-{before,after}.sha256`).

**Script identity.** The matrix ran the committed scripts: its recorded
`instrumented_tsan_matrix.py` SHA-256 `a0e9679c…5133` and runner SHA-256
`31c0d2a3…6fad` equal `4a5f44f`. Its source identity shows the parent
 commit plus 4 tracked edits, because it ran before the commit.

Command:

```sh
TSAN_OPTIONS=halt_on_error=1 python3 -B scripts/instrumented_tsan_matrix.py run \
  --build build/qa004/sw-tsan --prefix build/qa001/ext/prefix-tsan-script \
  --output build/qa004r1/local-matrix --deadline 1500
```

| Result | Value |
| --- | --- |
| Targets | **13/13 PASS** |
| Sanitizer reports | **0** |
| E3 | 11 native diagnostics, each individually qualified; 3 Python orchestration invocations accounted for |
| Selected-timing analyzer | `validated` |
| Cleanup and retention | Cleanup complete and requested evidence retained for every target |
| Inherited `TSAN_OPTIONS` | Withheld |
| Matrix supervision, every target | `timed_out=false`. Matrix-level retirement complete, with **0 processes signalled** (0.05 to 0.16 s): no runner left a process behind. Fallback evidence: none. UDP 3956 free after each of its 5 users. |
| Outer bounds | 210 to 780 s per target, none reached. Full loopback: 96.8 s. |
| Duration and evidence | 183.9 s; 137 files, 126 174 393 bytes |
| `verify --require-pass` | Passed |
| Leftovers | No `gige-tsan-matrix-*` or `gige-tsan-lane-*` left in `/tmp` |

**Local publication round trip** (`build/qa004r1/roundtrip/`). The local
matrix was placed in a workflow-shaped directory with probe, provisioning
and build records, then:

1. sealed: 150 files, 126 193 094 bytes; `EVIDENCE.sha256` SHA-256
   `5136e9fe…e321`;
2. zipped as upload-artifact does (files only): 7 005 434 bytes;
3. extracted with `safe_extract`: 151 files, the evidence plus the seal;
4. verified with `--require-pass`: the sealed identity, all 150 files
   identical to the original, and the qualification `MANIFEST.sha256`
   `2390d417…62bf41` (137 files) all hold. Recorded verdict PASS.

## Runtime probe (local)

The probe ran as `zboll` on the Debian host, with an inherited
`TSAN_OPTIONS`:

- `kernel.randomize_va_space`: verified 2.
- `vm.mmap_rnd_bits` and `vm.mmap_rnd_compat_bits`: unavailable, for two
  reasons. As the user: `PermissionError`, mode 0600, owner uid 0. Through
  `sudo -n`: `a password is required`.
- `vm.overcommit_memory`: verified 0.
- Synchronized run: PASS (exit 0; the compiler's runtime mapped;
  personality `00000000`; 0 diagnostic lines).
- Race control: PASS (data race reported; exit 66).
- Verdict COMPATIBLE; `TSAN_OPTIONS` withheld.

A genuine runtime failure is not hidden. Under a 4 GB virtual-memory limit,
the same probe binary aborts with
`ThreadSanitizer: CHECK failed: sanitizer_allocator_primary64.h:131 ...` and
exit 139. The probe classifies such output as `FAIL`, as the probe test
`test_runtime_initialization_failure_fails_the_probe` shows.

## Guard and regression tests

| Suite | Result |
| --- | --- |
| `tests/instrumented_tsan_matrix_supervision_tests.py` (new) | 8/8 |
| `tests/published_evidence_tests.py` (new; the probe cases compiled with the host `g++`/libtsan, none skipped) | 13/13 |
| `instrumented_tsan_matrix_guard` (24 QA-004 cases plus the 21 above) | 45/45, three consecutive direct runs (16.6 / 20.4 / 14.0 s); 15.6 s within CTest |
| `instrumented_tsan_lane_guard` (runner, unchanged) | 82/82 (40.6 s direct; 50.6 s within CTest) |
| SDK-free development regression (`dev`, `GIGE_MEL_TEST_CONTROL_AUTHORITY=ON`, fresh `build/qa004r1/dev`) | **72/72** |

**Failures during development.** Two failures were corrected before the
three passing runs above.

1. The QA-004 environment case expected the runner environment to hold
   exactly `PATH` and `HOME`. R1 deliberately adds the matrix's dedicated
   `TMPDIR`. The case now requires that `TMPDIR` is a dedicated directory,
   distinct for each of the 13 runners, never the inherited value, and
   removed afterwards. The failing log is retained as
   `build/qa004r1/logs/guard/matrix-guard-tmpdir-assertion-failure.log`.
2. A fixture start-up race. The bound of
   `test_outer_bound_retires_runner_and_independently_grouped_descendants`
   was 2 s. On a host loaded by the concurrent local matrix, the
   three-interpreter fixture had not written its PID marks within those
   2 s, so the case raised `FileNotFoundError` for `runner.pid`. This was
   not a supervision defect. That log was overwritten by the reruns and is
   recorded here from the session output. The bound is now 8 s, and the case
   first asserts that the fixture reported `RUNNER_READY` within it. The
   QA-004 reproduction case now waits for the runner's mark before it
   kills.

The three passing runs are retained as
`build/qa004r1/logs/guard/matrix-guard-run-{1,2,3}.log`.

**Original defect shown on the same fixture.**
`test_process_group_kill_alone_leaves_independently_grouped_descendants` runs
the QA-004 `killpg` behaviour against the runner, native root and diagnostic
(three sessions). Both descendants survive. Under `supervise()`, all three
are retired and reaped, the earlier unrelated sleeper is untouched, and the
independent 40 s watchdog never fires.

## Workflow and integrity checks

- `actionlint` 1.7.7 (release archive SHA-256 `023070a2…0757` checked
  against the published checksums) on all three workflows: no findings.
  shellcheck is not installed, so the shell integration was disabled
  (`-shellcheck=`).
- Every `run:` block of the new workflow passes
  `bash -n -euo pipefail`. `yaml.safe_load` passes. Every `| head` left in
  the workflow reads `--version`/`free` output, which is too short for
  SIGPIPE to matter.
- The upload pin is unchanged. `download-artifact` is no longer used.
  Permissions are `contents: read` plus `actions: read` for this job only.
- Unchanged relative to `b293fdd`: `ci.yml`, `documentation.yml`,
  `CMakePresets.json`, `cmake/`, `src/`, `include/`, `tests/support/`,
  `scripts/instrumented_tsan_lane.py` (SHA-256 `31c0d2a3…6fad`, as in
  QA-004), dependency pins and suppression files.
- `git diff --check`, `check_proprietary.py` (including the commit hook),
  `vendor_upstream.py --verify` (120 files), `verify_json.py` and
  `check_qualification_evidence.py --self-test` all pass.

## Not repeated

The QA-001 to QA-003-R1 campaigns, the deliberate-race and timeout
controls, and multi-run sanitizer repetitions were not repeated. R1 changes
none of the runner's contracts, and the runner guard suite is unchanged and
passes.

## Clean Ubuntu 24.04 container rehearsal (not hosted execution)

The rehearsal ran `docker.io/library/ubuntu:24.04` (24.04.5 LTS) under
Podman, limited to 4 CPUs and 16 GB, on the Debian 6.12 host kernel. The
script is `build/qa004r1/ubuntu/rehearse-r1.sh`. It reproduces the workflow
steps up to and including seal:

1. a fresh clone of the commit under test;
2. apt and the hash-pinned Meson;
3. the probe, run as an unprivileged user with `TSAN_OPTIONS` set;
4. provisioning from the official URLs without a cache;
5. configure and build at `-j4`;
6. the matrix with `--deadline 1500`, as the unprivileged user;
7. seal.

The upload and REST retrieval need GitHub. They are replaced by a local zip
of the files (as upload-artifact builds it), `safe_extract` and
`verify --require-pass`. Only the hosted run exercises the real
upload/retrieval path.

### Attempts

Every attempt is retained in `build/qa004r1/ubuntu/`.

| # | Commit | Outcome |
| --- | --- | --- |
| 0 | `4a5f44f` | Stopped by the operator after the launch shell's `REV` variable appeared empty. The container actually had the correct `REV`. No result. |
| 1 | `4a5f44f` | The probe was COMPATIBLE. Provisioning exited 1. The rehearsal script then stopped at a `cp` of the missing `PROVENANCE.txt` before printing the reason. It now preserves partial evidence exactly as the workflow step does, plus an `EXIT` trap that archives the evidence directory. |
| 2 | `4a5f44f` | The probe was COMPATIBLE. Provisioning failed: `provision_tsan_dependencies: libgio-2.0.so.0 is not TSan-instrumented`. The partial evidence (9 files, including `provision.log` and the probe report) was kept by the trap. The cause was the SIGPIPE-dependent check ([design section 5](GIGE-MEL-QA-004-R1-design.md#5-provisioning-check-found-by-the-r1-rehearsal)), fixed in `d354864`. |
| 3 | **`d354864`** | **Passed.** See below. |

### Result at `d354864`

Tree `7b493eb8d8043d2fdead401191df94fc46ec0f4b`, no tracked changes.

| Step | Result |
| --- | --- |
| Packages | gcc-14/g++-14/libtsan2 14.2.0-4ubuntu2~24.04.2, CMake 3.28.3, Ninja 1.11.1, Python 3.12.3, Meson 1.7.0 |
| Prerequisites | 27 s |
| TSan runtime probe (as the unprivileged `runner` user) | **COMPATIBLE**, 1 s. Synchronized run: PASS (exit 0, 0 diagnostic lines). Race control: PASS (data race reported, exit 66). Runtime `libtsan.so.2.0.0` `be955645…4556`. `TSAN_OPTIONS` withheld. |
| Kernel observations | `kernel.randomize_va_space` **verified 2**. `vm.overcommit_memory` **verified 0**. `vm.mmap_rnd_bits` and `vm.mmap_rnd_compat_bits` **unavailable**: `PermissionError`, mode 0600, and `sudo -n` also failed (`a password is required`). The probe still passed, which is exactly the situation that failed QA-004 on the hosted runner. |
| Provisioning (clean, no cache) | Exit 0, 62 s. PROVENANCE holds identity lines and archive digests. Provenance SHA-256 `e9e59135…`. |
| Provider build (`-j4`) | 150 s |
| Matrix | **13/13 PASS, 0 sanitizer reports**. All 11 E3 native diagnostics qualified individually; 3 Python invocations accounted for. Analyzer `validated`. Cleanup and retention complete. |
| Matrix supervision | No outer bound reached. 0 processes signalled in matrix-level retirement. No fallback evidence. UDP 3956 free after each of its 5 users. |
| Matrix duration | 169 s (full loopback 94.8 s) |
| Seal | 152 files, 100 930 957 bytes. `EVIDENCE.sha256` SHA-256 `78eb76ce3ebb66f7e40567eafc89211a998dcffb5dd0686ef3cfb6864d2977d7` |
| Round trip | Zip of 6 500 162 bytes; 153 members extracted, the evidence plus the seal. `verify --require-pass`: the sealed identity holds, all 152 files are identical to the original, and the qualification `MANIFEST.sha256` `79f45929…1c` (137 files) holds. Verdict PASS. |
| Leftovers | No `gige-tsan*` entry in the container's `/tmp` |

The hosted runner has 4 vCPUs and its own disk and kernel
(`7.0.0-1020-azure` at the failed run), so its durations will differ.

## Hosted qualification

The corrected job's first hosted run, 49181510612 at `88a4a11`, qualified
the matrix (13/13, 0 reports). It failed evidence verification only because
`provisioning/provision.log` was missing, which
[QA-004-R2](GIGE-MEL-QA-004-R2.md) corrects and records. The original
plan for this section follows.

**HOSTED_CI_PENDING** (at R1). It is reported there, not here:

- whether it passed;
- the probe report, including which observations were verified or
  unavailable on the hosted kernel;
- the provisioning, build and matrix durations;
- the artifact ID, size and sealed `EVIDENCE.sha256` identity;
- the state of the existing checks.

The container rehearsal above is **not** hosted execution.

## Remaining limitations

- **Retrieval.** The real upload/retrieval path (REST API, `actions: read`,
  the visibility delay and bounded retry) runs only on GitHub. Locally it is
  covered by the fake-service tests and by retrieving the original failed
  run's artifact by ID.
- **Retry budget.** The bound is 80 s over 6 attempts, which covers the
  reported 0.2 to 0.9 s delay many times over. An absence longer than that
  fails the job, as it must.
- **Hosted kernel settings.** If the hosted runner does not allow
  passwordless `sudo -n cat`, they are recorded as unavailable. Hosted runners
  normally allow it. Compatibility rests on the probe's execution, not on
  these values.
- **Unchanged from QA-004.** The QE-TSAN-ARAVIS-SOFTWARE-UNSUPPRESSED scope:
  - libc, libstdc++, libxml2 and Python orchestration are uninstrumented;
  - stock-library and physical-camera configurations keep their
    suppressions;
  - the controls are local-only;
  - one matrix per CI run;
  - no cache.
