# GIGE-MEL-QA-004-R2: Complete hosted evidence publication

This record covers both design and validation. It corrects
[QA-004-R1](GIGE-MEL-QA-004-R1-design.md) on PR #82. R2 changes only the
provisioning step of the workflow so that it keeps its log, plus a test that
the workflow and the publication verifier agree. The sanitizer qualification
itself is complete and is not reopened.

## Hosted run at 88a4a11

[Run 49181510612](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49181510612),
job 151295263735. It ran as a `pull_request` run on merge commit
`e9c2aa71d941c23589960682d3ddd41b68a98419`, tree
`5d4435430ac2a4530cb83cf4adbf7db11fc9ab3e`, PR head `88a4a11`. Image
`ubuntu24` 20261129.29.1 (Ubuntu 24.04.5 LTS), kernel `7.0.0-1018-aws`, 4
CPUs, g++-14 14.2.0-4ubuntu2~24.04.2. The job took 6 min 58 s.

The log is retained in `build/qa004r2/hosted/run-49181510612.log` (2753
lines). The artifact was downloaded again later by its ID:
`build/qa004r2/hosted/artifact-16704835783.zip`, SHA-256 `a7ca5e47…f78c`,
which equals the upload digest.

| Step | Hosted result |
| --- | --- |
| TSan runtime probe | **COMPATIBLE** (1 s). Synchronized: PASS (exit 0, 0 diagnostic lines). Race control: PASS (race reported, exit 66). |
| Kernel observations | `kernel.randomize_va_space` **verified 2** (unprivileged). `vm.mmap_rnd_bits` unavailable to the runner user (0600, root), **verified 28** as root through `sudo -n cat`. `vm.mmap_rnd_compat_bits` **verified 16** the same way. `vm.overcommit_memory` **verified 0**. Nothing was written. |
| Provisioning (clean, official archives, checksums verified) | Exit 0, 50 s. GLib archive `8a9ea109…bb90`, Aravis archive `246deaa0…51bf`. |
| Unsuppressed software build | 140 s |
| Matrix | **13/13 PASS, 0 sanitizer reports**. 11 E3 native diagnostics, each qualified; 3 Python invocations accounted for. Selected-timing analyzer `validated`. Cleanup and retention complete. Matrix-level retirement signalled 0 processes. UDP 3956 free after each of its 5 users. No fallback evidence, no outer bound reached. 173.1 s; 137 files, 120 029 211 bytes. Qualification `MANIFEST.sha256` `4f3ceab1…f7e`. |
| Seal | 151 files, 120 429 971 bytes; `EVIDENCE.sha256` `0476f5c64ef512288617c930da34c419fea181ad8c78f59b03c64e938b1140e3` |
| Upload | Artifact **16704835783**, `aravis-instrumented-tsan-49181510612-1`, 6 912 007 bytes, digest `a7ca5e4736fc11501109a836c81bdba320a7abdd41e071100a74fa8c08e4f78c` |
| Retrieval by ID | Succeeded with no retry needed (11 s). Zip SHA-256 equals the upload digest; 152 files extracted. |
| Verification | **Failed**: `FAIL: published evidence: required evidence absent: ['provisioning/provision.log']` |
| Job summary | Failed, as designed, because verification failed |

`ci.yml` also had one transient failure in the same push. Its
`sanitizers (tsan)` job (run 49181510537, the `pull_request` event) failed
in `Install Aravis build prerequisites`:
`E: Failed to fetch https://packages.microsoft.com/ubuntu/24.04/prod/dists/noble/InRelease 403 Forbidden`.
That is a third-party apt source on the runner image and is unrelated to this
PR. The `push` run of the same commit (49181506959) passed every job,
including `sanitizers (tsan)`.

## Cause

`published_evidence.py` lists `provisioning/provision.log` in
`REQUIRED_RECORDS`, which `verify --require-pass` demands. No workflow step
wrote that file: the provisioning script's output went only to the job log.

The R1 container rehearsal did not catch this. It was a hand-written copy of
the steps, and that copy redirected the provisioning output to
`provision.log` itself (`rehearse-r1.sh`, line 28). It therefore validated
the script rather than the workflow.

`provisioning/PROVENANCE.txt` was written, by `cp … provisioning/`. A
path-exact check could not see that, so the copy now names its target
explicitly.

Every other required record was present. Apart from the missing log, the
published evidence verified completely:

- the sealed identity;
- all 151 files identical to the original;
- the qualification manifest;
- PASS recomputed.

This was checked by re-running `verify` on the retrieved artifact (see
Validation).

## Correction

### Workflow

The provisioning step now runs:

```sh
scripts/provision_tsan_dependencies.sh ... 2>&1 \
  | tee "$QA_ROOT/artifact/provisioning/provision.log" || status=$?
```

- The complete output, stdout and stderr, is kept as evidence and still
  appears in the job log.
- `tee` reads to EOF, so there is no early-reader SIGPIPE.
- Under `pipefail` the step status remains the provisioning script's. This
  was checked with stand-in scripts exiting 0 and 3: the status was 0 and 3,
  and both streams were captured.
- The partial-evidence handling on failure is unchanged, and the log is kept
  then too.

Nothing else changed: no pin, option, verifier rule or required record.

### Test: workflow and verifier agree

`WorkflowContractTests` in `tests/published_evidence_tests.py` now runs in
`instrumented_tsan_matrix_guard`. It reads the workflow as text, with no YAML
dependency. Every `REQUIRED_RECORDS` entry must be written by its exact path
(`tee`, `>`, `cp`, `--output`) before the seal step.

| Check | Result |
| --- | --- |
| Current workflow | Nothing missing |
| Negative control: provisioning log removed | Reports `provisioning/provision.log` |
| Negative control: a record written only after the seal | Reports that record |
| Reviewed workflow at `88a4a11` | Reports `provisioning/provision.log` (the hosted failure) and `provisioning/PROVENANCE.txt` (the directory-target `cp`) |

### Rehearsal generated from the workflow

The R2 rehearsal (`build/qa004r2/rehearsal/generate.py`) no longer copies the
steps by hand. It executes the workflow's own `run:` blocks, in order, with
the workflow's shell (`bash --noprofile --norc -euo pipefail`), job
environment, step environments, `GITHUB_ENV` and `GITHUB_OUTPUT`, and the
`if:` gating. It runs as an unprivileged `runner` user with passwordless
`sudo`, as on the hosted image.

Only the steps that need GitHub are substituted:

- checkout becomes a clean clone;
- upload becomes a zip of the evidence files, as upload-artifact builds it;
- REST retrieval becomes `safe_extract` of that zip.

Seal, verify (`--require-pass`) and the job summary run unchanged.

## Validation

### Hosted evidence re-checked

Re-checked locally on the retrieved artifact 16704835783:

- `published_evidence.py verify --require-pass` reproduces the hosted error
  exactly.
- `verify` without `--require-pass` passes: the sealed identity
  `0476f5c6…40e3` holds, all 151 files are present, and the qualification
  manifest `4f3ceab1…f7e` (137 files) holds.
- `instrumented_tsan_matrix.py verify --require-pass` passes: 137 files,
  recorded verdict PASS.
- With only `provision.log` exempted, `--require-pass` passes, with PASS
  recomputed from the target records.

So the hosted run's only defect was the missing provisioning log.

### Workflow-generated container rehearsal (not hosted execution)

The rehearsal ran the workflow at `6833a19b958aeb8f3bfadf6642778c38dcb978fd`
(tree `b56918fa…`) in `docker.io/library/ubuntu:24.04` under Podman, limited
to 4 CPUs and 16 GB, as the `runner` user. Its logs and outputs are in
`build/qa004r2/rehearsal/`: `rehearse.log`, the generated `steps/`, and
`out/` with the artifact zip/tgz and job summary.

| Workflow step | Result |
| --- | --- |
| Record source, install prerequisites | Exit 0 (12 s) |
| TSan runtime probe | COMPATIBLE. Container kernel observations: `vm.mmap_rnd_bits` unavailable both directly and through `sudo` (a user namespace: the file belongs to the overflow uid, so even container root gets `Permission denied`). This is recorded and does not fail the step. |
| Provisioning | Exit 0, 35 s. **`provisioning/provision.log` written by the workflow step itself** (1946 lines, from the download lines to the final "instrumented GLib 2.84.4 and Aravis 0.8.36" line). |
| Configure, build | Exit 0; build 103 s |
| Matrix | 13/13 PASS, 0 sanitizer reports, 11 + 3 E3, analyzer validated, cleanup and retention complete; 167 s |
| Seal | 152 files, 120 646 141 bytes; `EVIDENCE.sha256` `fc1adabaea92f40f897e4e53e5e1c7fc551de3ab2ad0656e2b9546ab94f81a51` |
| Upload and retrieval (zip substitute) | 153 members extracted (the evidence plus the seal) |
| **Verify, the workflow's own command with `--require-pass`** | **Exit 0.** The sealed identity holds; all 152 files are identical to the original; the qualification `MANIFEST.sha256` `98963e3d…ef82` (137 files) holds; recorded verdict PASS. |
| Job summary | Exit 0: `Verdict: PASS`, `retained and verified` |

The hosted run has already established the steps that the rehearsal
substitutes, upload and REST retrieval by ID. Only the next hosted run can
establish the complete hosted job.

### Tests and checks

| Check | Result |
| --- | --- |
| `tests/published_evidence_tests.py` | 15/15 (13 from R1 + 2 workflow-contract cases) |
| `instrumented_tsan_matrix_guard` | 47/47 |
| SDK-free development regression (`build/qa004r1/dev`, rebuilt) | 72/72 |
| `actionlint` 1.7.7 on all workflows | Clean |
| `git diff --check`, proprietary guard, `vendor_upstream.py --verify`, `verify_json.py`, `check_qualification_evidence.py --self-test` | Pass |

**Not repeated.** The local sanitizer matrix, the runner guard and the
QA-001 to QA-003 campaigns. R2 changes neither the matrix, the runner, the
provisioning script nor any source. The rehearsal above did run the complete
matrix again, through the workflow.

## Hosted qualification

**HOSTED_CI_PENDING.** The `Aravis instrumented TSan` run at the final
HEAD must show clean provisioning, the build, 13/13 with 0 reports,
`provisioning/provision.log` in the artifact, a successful by-ID retrieval,
and `verify --require-pass` passing. Its results are recorded on PR #82.

## Scope

Unchanged:

- production code and public interfaces;
- camera profiles and timestamp admission;
- dependency pins and suppression lists;
- `ci.yml`, `documentation.yml`, `provision_tsan_dependencies.sh`, the
  runner and the matrix orchestrator;
- `published_evidence.py` and its `REQUIRED_RECORDS`.

Branch protection is not modified. With this correction, the planned
sanitizer campaign is complete once the hosted job passes.
