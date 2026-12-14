# GIGE-MEL-QA-004-R1: Correct the hosted qualification integration

Status: implemented. See the [validation record](GIGE-MEL-QA-004-R1-validation.md).
This corrects [GIGE-MEL-QA-004](GIGE-MEL-QA-004-design.md), PR #82.

R1 is a targeted CI integration correction. Nothing in the qualification
itself changed:

- the qualified software matrix;
- the runner's contracts and admission;
- the instrumentation checks;
- the dependency pins and the suppression lists;
- production code and ordinary CI.

R1 adds no target, mode or assertion. Acceptance gains only rejections that
come from the matrix's own supervision of each runner.

R1 also fixes one provisioning check that its own Ubuntu rehearsal exposed:
a SIGPIPE-dependent instrumentation check. See section 5.

## The failed hosted run

[Run 49172140043](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49172140043),
job 151265164311. Event `pull_request`, merge commit
`779df4377bfecb227ffd9100622646af98933233`, PR head
`1aa64bcbcf1daa64e3f706027cd51255dafe0651`. The complete log is retained
locally in `build/qa004r1/hosted/run-49172140043.log`.

| Step | Result |
| --- | --- |
| Install build prerequisites | **Failed** after recording the environment: `cat: /proc/sys/vm/mmap_rnd_bits: Permission denied`, then `##[error]Process completed with exit code 1.` |
| Provision, configure, build, matrix | Skipped |
| Publish the qualification evidence | Succeeded: 3 files, `Artifact ID 16700602085`, `Final size is 1160 bytes`, zip SHA-256 `c0a96177…4415` |
| Download the published evidence | **Failed** 0.25 s after the upload was finalized: `##[error]Unable to download artifact(s): Artifact not found for name: aravis-instrumented-tsan-49172140043-1` |
| Job summary | Failed (upload `success`, verification `skipped`) |

The other checks on the PR passed.

## 1. Hosted kernel compatibility

### Cause

`/proc/sys/vm/mmap_rnd_bits` is mode `0600`, owned by root, on the hosted
kernel (`Linux 7.0.0-1020-azure`). The Debian 6.12 development kernel uses
the same mode. The runner user therefore cannot read it.

QA-004 read it with `cat`, without `sudo`, under `bash -e`. The step
treated a failed informational read as a job failure. It established
nothing about TSan: no TSan code ever ran in that job.

### Correction

`scripts/tsan_runtime_probe.py` establishes compatibility by execution, as
its own step before provisioning.

**The probe program.** It is compiled with the qualification compiler
(`$CXX -fsanitize=thread`): two threads each make 100 000 increments, then
the program reads `/proc/self/maps` and `/proc/self/personality`. Inherited
`TSAN_OPTIONS` and loader variables are not passed to it. It is run twice:

1. **Synchronized** (with a mutex). The runtime must initialize and the
   program must complete with exit 0 and the exact count. The runtime
   mapped into the process must be the compiler's own `libtsan.so.2`. No
   sanitizer or runtime diagnostic line is allowed.
2. **Race control** (no mutex). The runtime must report
   `WARNING: ThreadSanitizer: data race` and exit 66. This shows that the
   runtime that initialized also reports races.

**Genuine runtime failures remain failures.** An initialization failure
fails the probe, the step and the job, together with its output. Examples
are `FATAL: ThreadSanitizer: unexpected memory mapping`, or the allocator
`CHECK failed` reproduced locally under an address-space limit. The process
personality is recorded, so a runtime re-execution with `ADDR_NO_RANDOMIZE`
would be visible rather than hidden.

**Kernel settings are only observed.** The probe records
`kernel.randomize_va_space`, `vm.mmap_rnd_bits`, `vm.mmap_rnd_compat_bits`,
`vm.overcommit_memory` and the kernel identity. Each setting is recorded
either as:

- `verified <value>`, saying how it was read (unprivileged, or as root
  through `sudo -n cat`, read-only); or
- `unavailable`, with the error, mode and owner.

An unavailable observation never fails anything.

**Nothing is changed or weakened.**

- The QA-004 `sysctl -w` (which depended on the unreadable value) is
  removed. No sysctl or other host security setting is written.
- No TSan option, suppression or reporting change is added. The runner keeps
  its fixed reporting configuration and still refuses overrides.

## 2. Artifact publication and verification

### Cause

The evidence comes from the hosted log and from the source of both pinned
actions, fetched and read for R1: `upload-artifact` v6.0.0 `b7c566a7…` and
`download-artifact` v7.0.0 `37930b1c…`.

- **Not a version incompatibility.**
  - Both pins bundle `@actions/artifact` 5.0.1 (per `package-lock.json`).
  - The REST listing of the run later returned the artifact with the same
    ID, name, size and digest.
  - `GET .../actions/artifacts/16700602085/zip` downloaded bytes with the
    upload's SHA-256, `c0a96177…4415`.
- **Download by name is a single immediate lookup.** With `name:`,
  download-artifact v7 calls `getArtifactInternal()`. That is one
  `ListArtifacts` request with a name filter, and an empty answer raises
  `ArtifactNotFoundError` at once, with no retry.
- **Documented publication delay.**
  [actions/download-artifact#505](https://github.com/actions/download-artifact/issues/505)
  (open since 2026-11-24) reports that a finalized artifact can be briefly
  absent from the next lookup.
  - The reports include the same action pair (v6/v7) and the same error
    0.2 to 0.9 s after finalization, on hosted runners.
  - Lookup by ID is affected too (`No artifacts found for ID`).
  - The proposed fix with bounded retries,
    [#506](https://github.com/actions/download-artifact/pull/506), is not
    released.

Conclusion: publication succeeded, and the immediate lookup in the same job
met the documented visibility delay. Our failure appeared 0.25 s after
finalization.

### Correction

**1. Seal.** `scripts/published_evidence.py seal` writes `EVIDENCE.sha256`
over every regular file of the dedicated evidence directory:

- the source identity;
- provisioning: probe report, packages, environment, PROVENANCE, archive
  digests, logs and duration;
- build: configure and build logs, cache options, duration;
- the complete qualification directory: its `MANIFEST.sha256`, matrix
  summary, target records, runner output, logs, loader traces, child
  evidence and any fallback evidence.

The SHA-256 of `EVIDENCE.sha256` is the original manifest identity. It is
printed in the job log and held outside the artifact as the step output
`seal-sha256`. Sealing refuses symbolic links and special files. It also
refuses paths that differ only in case: artifact paths are case-insensitive,
so such files could not be published unambiguously.

**2. Upload.** The pinned `upload-artifact` (`if-no-files-found: error`)
publishes that directory and nothing else.

**3. Retrieve the exact artifact.** `published_evidence.py fetch` uses the
upload's `artifact-id` with the documented REST API, the job token and
`actions: read`:

- `GET /repos/{repo}/actions/artifacts/{id}` for the metadata, which must
  match the ID, name and workflow run, must not be expired, and must carry
  the upload's `artifact-digest`;
- `GET /repos/{repo}/actions/artifacts/{id}/zip` for the content, whose
  SHA-256 must equal that digest.

Members are extracted only as regular files and directories strictly below a
fresh destination. The token is an unredirected header, so it is never sent
to the signed storage URL.

**Bounded retry, only for the documented delay.**

- Retried: HTTP 404, 5xx and connection errors. At most 6 attempts, with
  5, 10, 15, 20 and 30 s between them (80 s in total).
- Final at once: any other status (for example 401 or 403), a metadata or
  digest mismatch, and an unsafe zip member.
- Persistent absence fails after the last attempt.

**4. Verify the whole directory against the original.**
`published_evidence.py verify` requires all of:

1. The SHA-256 of the published `EVIDENCE.sha256` equals the sealed
   identity, and so does the retained original's.
2. Every listed file is published with its listed bytes, and nothing is
   unlisted.
3. The retained original still matches the listing, so the published copy
   is identical to it.
4. The qualification directory matches its own `MANIFEST.sha256`.

After a successful matrix step, `--require-pass` additionally requires:

- the provisioning and build records (`REQUIRED_RECORDS`);
- a qualification manifest that passes
  `instrumented_tsan_matrix.verify_manifest`;
- the recorded PASS verdict, also recomputed from the per-target results.

The job summary step fails unless upload and verification both succeeded.

`upload-artifact` publishes files and skips directories, so the evidence is
the set of regular files. Empty work-area subdirectories such as `tmp/` are
not evidence and are not compared.

### Partial evidence

Seal, publish, retrieve and verify run under `always()`. A failure in
provisioning, build or the matrix therefore still publishes and verifies
what exists:

- a provisioning failure keeps any archive digests and PROVENANCE that
  exist, plus the duration and exit status;
- a failed build records its duration.

Without a successful matrix step `--require-pass` is not applied, but every
integrity check is.

## 3. Matrix-level timeout cleanup

### Finding

In QA-004, `launch_runner()` started each runner in a new session. When the
matrix's outer deadline expired, it called `killpg(runner)` and then
`process.wait()`.

That cannot retire the qualification tree. Native test roots run in their
own session (the runner starts them with `start_new_session=True`), and so
do collector-launched diagnostics. Neither is in the runner's process
group. Killing the runner only orphaned them: they were never retired and
could keep UDP 3956 occupied.

### Correction

`supervise()` reuses the accepted QA-003-R1 retirement code from
`instrumented_tsan_lane.py` unchanged: `set_child_subreaper`,
`preexisting`, `retire_tree`, `emergency_retirement` and `cleanup_failure`.
The matrix now plays the role for each runner that the runner plays for its
test root.

1. **Become a subreaper.** For the runner's lifetime the matrix is a child
   subreaper. It records its pre-existing descendants (PID and start time)
   so they are never treated as members.
2. **Wait with the outer bound.** `process.wait(timeout=bound)`. If the
   runner dies, its orphans are re-parented to the matrix, whatever their
   session or group.
3. **Always retire.** `retire_tree()` runs in a `finally`: after an expiry,
   after a normal exit, and on an interruption of the matrix.
   - SIGTERM goes to the runner and every member, then SIGKILL after the
     grace period.
   - Members are signalled through a pidfd after their membership is
     re-verified, so recycled or unrelated PIDs are never signalled.
   - The runner is reaped through Popen, and adopted members by their own
     PID (never `waitpid(-1)`).
   - The whole retirement is bounded by `CLEANUP_BOUND` (15 s). If it
     raises, `emergency_retirement()` takes over, bounded by
     `ROOT_REAP_BOUND`.
4. **Check UDP 3956.** A UDP 3956 target runs under the runner's
   cross-invocation lock, which the matrix takes with a 60 s bound. After
   retirement the port must be free within 5 s.

Each of the following rejects the target and so the matrix:

- the outer bound expired;
- matrix-level retirement was incomplete (the survivors are named);
- the runner exited but left processes that the matrix had to retire;
- UDP 3956 is still bound.

The matrix's retirement notes are appended to `<target>.runner`. The full
outcome is under `supervision` in `matrix-summary.json`.

**Whole-matrix bound.** `run --deadline 1500` (25 min):

- each runner's outer bound is cut to the time remaining;
- a target that cannot start with at least 30 s left fails as `not run`;
- the summary and manifest are still written within the 30-minute step
  bound.

The accepted native runner is unchanged.

## 4. Fallback evidence

The runner keeps its work area (`gige-tsan-lane-*`) as the only copy of the
evidence in two cases: when it cannot retain requested evidence, and when it
is killed. In QA-004 that work area sat in the shared `/tmp`, outside the
artifact.

R1 gives each runner a dedicated, empty `TMPDIR`
(`gige-tsan-matrix-<target>-*`, created by the matrix). Targets run
serially, so everything in it belongs to that target. After the runner's
tree is retired, `retain_fallback()` handles each entry:

1. The entry is copied into `qualification/fallback/<target>/`, which is
   covered by the manifest and published in the artifact.
2. Only directories and regular files are copied. Symbolic links are not
   followed and special files are not opened. Both are listed in
   `fallback/<target>.not-copied.txt`. Nothing outside the work area, and no
   host data, is read.
3. The entry is removed from the scratch directory only after a complete
   copy.

The runner's own UDP 3956 lock file in that directory is ignored. The
matrix holds the lock in its own temporary directory.

Outcomes:

- **Fallback evidence present:** the target is rejected, with retention
  recorded as incomplete.
- **Fallback evidence that cannot be retained:** the entry is left in place,
  its path and the errors are recorded, and the target is rejected with
  `fallback evidence NOT completely retained`.

## 5. Provisioning check found by the R1 rehearsal

The hosted run never reached provisioning. R1's clean Ubuntu 24.04
rehearsal did reach it, and failed there:

```text
provision_tsan_dependencies: libgio-2.0.so.0 is not TSan-instrumented
```

The library was instrumented. The check ran
`nm -D --undefined-only lib | grep -q __tsan_func_entry` under
`set -o pipefail`. `grep -q` exits at the first match. With Ubuntu 24.04's
binutils 2.42, `nm` is still writing at that point and is killed by SIGPIPE
(status 141), so the pipeline reports failure. This was measured on the same
instrumented `libgio`:

| `nm` | False failures |
| --- | --- |
| Ubuntu binutils 2.42 | 251 of 300 |
| Debian's binutils | 0 of 300 |

The Debian figure explains why the QA-004 rehearsal passed.

The check now captures the listing first. A failure of `nm` itself is still
fatal, and the requirement is unchanged: each library must import
`__tsan_func_entry`. With the fix, in Ubuntu 24.04:

- there were no false failures in 300 trials;
- all five prefix libraries are accepted;
- an uninstrumented `libz` and a missing file are rejected.

The pins, options and the provisioned bytes are unchanged.

## Tests

### Supervision

`tests/instrumented_tsan_matrix_supervision_tests.py` uses harmless Python
sleepers that record their PIDs, and `tearDown` SIGKILLs them. An
independent 40 s watchdog thread kills every recorded fixture process if
supervision does not return, and the case then fails.

| Case | Demonstrates |
| --- | --- |
| `test_outer_bound_retires_runner_and_independently_grouped_descendants` | The runner, native root and diagnostic are in three separate sessions. After the outer bound expires, all three are retired and reaped (`ESRCH`), and the matrix reaps the adopted ones. An unrelated session-leader sleeper started earlier is not signalled. The case takes less than the bound plus `CLEANUP_BOUND`. |
| `test_process_group_kill_alone_leaves_independently_grouped_descendants` | Reproduces the QA-004 defect on the same fixture: `killpg` alone leaves the native root and diagnostic running. |
| `test_runner_that_exits_but_leaves_its_tree_running_is_rejected_and_retired` | The orphans are retired, and the target is rejected. |
| `test_clean_runner_is_not_signalled` | A clean runner gets no signal and no note. |
| `test_incomplete_retirement_rejects_the_target_explicitly` | Survivors, or UDP 3956 still bound, reject the target. |
| `test_kept_work_area_is_retained_in_the_evidence_and_rejects_the_target` | The fallback work area is retained. Its symbolic link and FIFO are listed, not read. |
| `test_unretainable_fallback_evidence_is_left_in_place_and_reported` | A retention failure is explicit. |
| `test_targets_that_cannot_start_before_the_deadline_fail_as_not_run` | The whole-matrix deadline; a dedicated `TMPDIR` per runner, removed afterwards. |

### Publication and probe

`tests/published_evidence_tests.py` runs against an in-process fake of the
REST endpoints. It covers:

- retrieval by ID after a brief 404;
- bounded failure on persistent absence;
- 403 not retried;
- refusal of a wrong name, run, expiry or digest, and of wrong bytes;
- refusal of unsafe zip members;
- detection of a changed, missing or unlisted file;
- detection of a consistently rewritten manifest, through the sealed
  identity;
- detection of an original changed after sealing;
- the PASS requirements;
- refusal of a symbolic link, resealing and a case collision.

The probe is compiled when g++ and libtsan are available. Its tests cover a
pass with the race detected, a runtime initialization failure kept as a
failure, and an unreadable setting recorded as unavailable.

Both files run in the `instrumented_tsan_matrix_guard` CTest, whose timeout
is raised to 180 s. They can also be run directly.
