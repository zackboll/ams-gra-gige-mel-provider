# GIGE-MEL-QA-004: Unsuppressed Aravis TSan qualification in hosted CI

Status: implemented and corrected by
[QA-004-R1](GIGE-MEL-QA-004-R1-design.md) and
[QA-004-R2](GIGE-MEL-QA-004-R2.md) (provisioning log kept as evidence).

The first hosted run failed on two counts:

- it tried to read the root-only `vm.mmap_rnd_bits`;
- its download by name came too early, during the artifact service's
  documented visibility delay.

The review also found that the matrix's outer timeout did not retire the
runner's whole process tree. The Workflow section below describes the
corrected job.

Local qualification is in the
[validation record](GIGE-MEL-QA-004-validation.md) and the
[R1 validation record](GIGE-MEL-QA-004-R1-validation.md). Hosted results are
recorded on the pull request.

QA-004 makes the existing QA-003 software qualification a hosted CI check that
runs on every pull request and push to `main`. The qualification itself is
unchanged. A clean GitHub-hosted runner:

1. provisions TSan-instrumented GLib 2.84.4 and Aravis 0.8.36;
2. builds the provider in the unsuppressed software configuration;
3. runs the complete 13-target matrix through the fixed runner contracts;
4. publishes per-target evidence.

QA-004 also closes the evidence-retention finding from the PR #81 review.

QA-004 does not change production provider, adapter, MEL, timestamp,
camera-profile or physical-camera behavior, dependency pins or existing
functional assertions. No target, contract, mode, scenario or suppression
scope was added or removed. It is the last planned dedicated sanitizer task.
After it, sanitizer work should follow concrete defects or changes in
dependencies and requirements.

## Two TSan lanes

| | Stock-library compatibility (`ci.yml`, `sanitizers (tsan)`) | Instrumented qualification (`aravis-instrumented-tsan.yml`) |
| --- | --- | --- |
| GLib / Aravis | Ubuntu GLib 2.80, uninstrumented Aravis 0.8.36 (`provision_aravis.sh`) | TSan-instrumented GLib 2.84.4 and Aravis 0.8.36 (`provision_tsan_dependencies.sh`) |
| Suppressions | `tsan_uninstrumented_sdk.cpp`, `tsan_gige_loopback_sdk.cpp`, E3 child suppression file | None in the qualified software scope (checked before execution) |
| Execution | `ctest`, inherited `TSAN_OPTIONS=halt_on_error=1` | `scripts/instrumented_tsan_matrix.py` -> `scripts/instrumented_tsan_lane.py`, runner-owned reporting configuration |
| Claim | Project code builds and runs under TSan with the stock SDK; SDK-internal reports are suppressed | Zero sanitizer reports in the declared scope with instrumented dependencies, checked per process with retained evidence |

The stock-library job and its suppression files are unchanged. They remain the
compatibility configuration, and they serve the physical-camera test
(`GIGE_MEL_ARAVIS_HARDWARE_TESTS`). A green stock-library run is still not SDK
race coverage.

## Matrix orchestration

`scripts/instrumented_tsan_matrix.py` is the only new execution path.

### Selection

The plan is `instrumented_tsan_lane.SOFTWARE_TARGETS`, in declared order.
`CTEST_EQUIVALENTS` must name exactly the same targets (13 originally, 14 after
[DEPLOY-003-R1](GIGE-MEL-DEPLOY-003-R1-design.md#native-factory-in-the-matrix),
15 since [DEPLOY-005](GIGE-MEL-DEPLOY-005-design.md)). The qualified build
enables `GIGE_MEL_BUILD_NATIVE_FACTORY` and `GIGE_MEL_BUILD_NATIVE_QUALIFICATION`
but not `GIGE_MEL_INSTALL_NATIVE_FACTORY`. The orchestrator
holds no target, executable, mode or argument of its own, accepts no
caller-selected command or subset, and never selects a control target.
MSTREAM-005 extends `aravis-auxiliary-payload` in place: the fixed contract
requires the prepared-batch path marker before its existing completion line.
The earlier multipart/live-join scenarios are still run and the total remains
13 targets. See [prepared acquisition evidence](GIGE-MEL-MSTREAM-005-validation.md#aravis-loopback).
MSTREAM-007 likewise adds a third required marker,
`PASS native multi-image timing: ...`, after the MSTREAM-006 finalizer marker
in the same target; no target or registration is added. See the
[timing evidence](GIGE-MEL-MSTREAM-007-validation.md#controlled-aravis-wire-qualification).
R1 keeps those markers and adds a fourth, requiring native zero-exposure repair
and layout-drift refusal in the same target.

### Build check before execution

- **CMake cache.** `GIGE_MEL_SANITIZERS=thread`, `BUILD_TESTING=ON`,
  `GIGE_MEL_BUILD_ARAVIS=ON`, `GIGE_MEL_BUILD_PLEORA=OFF`,
  `GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE=ON`,
  `GIGE_MEL_ARAVIS_HARDWARE_TESTS=OFF`, and an Aravis prefix equal to the
  given instrumented prefix.
- **Executables.** All nine are present.
- **`build.ninja`.** None of the nine executables links either suppression
  unit, and neither unit is compiled at all. E3's object carries
  `GIGE_LOOPBACK_UNSUPPRESSED_SOFTWARE=1` and not `GIGE_EVIDENCE_TSAN`, so E3
  writes no child suppression file.
- **`ctest --show-only=json-v1`.** The software Aravis registrations made in
  `cmake/GigeMelAravis.cmake` are exactly `CTEST_EQUIVALENTS`, and each runs
  its contract's executable and arguments.

The runner then admits each executable as before: instrumentation,
runtime-owned hooks, no embedded options or suppressions, an up-to-date build
and dependencies from the prefix.

### Execution

- The runner CLI runs once per target, serially. Loopback targets are
  therefore serial too, and the runner's GVCP port lock stays in force.
- Output goes to a fresh directory. An existing directory is refused before
  anything runs. Every target's files must be absent before it runs, and its
  record must be newer than its launch.
- The runner bounds each test itself. The orchestrator adds an outer backstop
  (contract deadline + 180 s) that kills the runner's process group.
- The runner receives only `PATH`, `HOME`, `LANG`, `LC_ALL`, `LC_CTYPE`,
  `TMPDIR`, `USER` and `LOGNAME`. Inherited `TSAN_OPTIONS`, loader and
  sanitizer variables, `ARV_DEBUG` and any credentials are withheld, and the
  withheld names are recorded. The runner sets its own approved reporting
  configuration. Its admission check is unchanged and still refuses those
  variables.

### Independent acceptance

The runner's verdict is necessary but not sufficient. For each target the
orchestrator checks:

- runner exit 0 and a `PASS:` line for the target;
- a `PASS` record at `stage=complete` for the target and the planned
  executable, carrying the fixed output contract;
- complete process cleanup with no survivors, and UDP 3956 free where it
  applies;
- complete retention: `retention.complete`, no errors, the work area removed
  and `L.children/` present;
- the provenance TSan runtime, runtime-owned hook bindings and exactly the
  approved effective flags;
- every required library loaded from the prefix with its provenance
  fingerprint;
- the output contract, re-checked from the retained log;
- the retained root loader trace;
- zero sanitizer diagnostic lines in any retained root or child output.

Some targets have additional checks:

- **Full loopback.** The contract has 20 transport scenarios plus the socket
  audit.
- **E3.** All 11 native invocations are present in their fixed roles. Each
  has a runtime, flags, hooks, fingerprinted dependencies, exit status,
  functional output and a retained loader trace. The three Python
  orchestration invocations are present, as are all retained launch logs and
  collected stdout/stderr.
- **Selected timing.** The analyzer outcome is `validated` with exit 0 and the
  expected summary, and it is recorded as uninstrumented. The three analyzed
  files are retained.

The matrix needs exactly one accepted result per required target. A missing,
duplicate or unexpected result fails it, and `run` exits nonzero unless every
required target passes (15/15 since DEPLOY-005).

### Evidence directory

| Path | Content |
| --- | --- |
| `targets/<target>.json`, `.log`, `.runner` | Runner record, complete root output, runner stdout/stderr |
| `targets/<target>.log.ld.<pid>` | Loader trace of every examined process |
| `targets/<target>.log.children/` | The runner work area: traces, E3 launch records and logs, collected bundle, selected-timing outputs |
| `e3-native-children.json` | E3 native and orchestration child records |
| `selected-timing-analyzer.json` | Analyzer invocation record |
| `provenance/PROVENANCE.txt` | Dependency fingerprints, runtime and identities |
| `matrix-summary.json` / `.md` | Identity (commit, tree, host, compiler, runtime, prefix, runner and matrix digests, withheld variables), build check, aggregate and per-target results |
| `MANIFEST.sha256` | SHA-256 of every other file. `verify --evidence DIR` re-checks a downloaded copy |

## Evidence-retention correction

This closes a finding from the PR #81 review. Previously, `retain()` removed
the work area of a **passing** run even when the requested `--log` copy had
failed, and the record and exit status still said `PASS`.

Now:

- `retain()` records `requested` and `complete`. When a requested copy fails,
  it keeps the work area for a pass too.
- `run()` turns an otherwise passing run with incomplete retention into
  `REJECTED` at stage `evidence-retention`, with the copy errors in `reason`.
  It writes that record and raises, so the CLI exits 1.
- A pass without `--log` still removes its work area and stays valid.
- Failure paths still copy what they can and keep the only copy.

Regression tests:

- `test_pass_whose_requested_copy_fails_keeps_the_work_area_and_is_incomplete`
  (a `retain()` unit test);
- `test_passing_run_whose_requested_evidence_cannot_be_written_is_rejected`
  (a compiled TSan ELF through `run()`).

## Hosted dependency provisioning

`scripts/provision_tsan_dependencies.sh` is reused. Versions, SHA-256 pins and
Meson options are unchanged. The script changes as follows:

- `--download-dir DIR` downloads a missing archive from its official source:
  `https://download.gnome.org/sources/glib/2.84/glib-2.84.4.tar.xz` and the
  Aravis GitHub release `0.8.36`. Both checksums are verified **before**
  extraction, as before.
- It uses `CC`/`CXX` (default `gcc`/`g++`). Both must resolve to the same
  `libtsan.so.2`, and that runtime is recorded.
- It requires Meson >= 1.4.0 before configuring, because GLib 2.84.4 declares
  `meson_version: '>= 1.4.0'`.
- While Aravis is configured and built, `LD_LIBRARY_PATH` points to the
  prefix. The installed GLib tools that Aravis runs at build time (for
  example `glib-compile-resources`) have no RUNPATH. Without this they load
  the host's libgio: GLib 2.80 on Ubuntu 24.04, or none on a minimal image.
  The first clean Ubuntu rehearsal failed for exactly this reason; see the
  [validation record](GIGE-MEL-QA-004-validation.md#clean-ubuntu-2404-rehearsal).
  The Debian host only built because its system libgio 2.84.4 happened to be
  ABI-compatible. This is a build-tool environment fix. No source is patched.
- It verifies that pkg-config selects the prefix and that libgmodule is
  instrumented too.
- `--log-dir` keeps the Meson logs, pass or fail.
- It appends `identity:` lines to `PROVENANCE.txt`: archive sources, compiler
  paths and versions, runtime path and SHA-256, Meson, Ninja, pkg-config, host
  and Meson options. The runner reads only the existing fingerprint and
  runtime lines, so earlier prefixes remain valid.

| Item | Debian 13 qualification host | `ubuntu-24.04` hosted runner | Handling |
| --- | --- | --- | --- |
| Meson | 1.7.0 | apt 1.3.2 (too old for GLib 2.84) | Meson 1.7.0 wheel from PyPI, `--require-hashes` (`scripts/tsan_meson_requirements.txt`), in a provisioning-only venv |
| Compiler | GCC 14.2.0 | default GCC 13; `gcc-14`/`g++-14` 14.2.0 packaged | `CC=gcc-14`, `CXX=g++-14` for dependencies and provider |
| TSan runtime | `libtsan.so.2.0.0`, GCC 14.2.0-19 | `libtsan2` 14.2.0-4ubuntu2~24.04 | Recorded by path and SHA-256 in every process record |
| System GLib | 2.84.4 | 2.80 | Instrumented prefix only; host GLib never loaded (runner-checked) |
| Python | 3.13 | 3.12 | Orchestration only, recorded as uninstrumented |
| `vm.mmap_rnd_bits` | 32 (works with this runtime) | 28 on current images | Recorded; lowered to 28 only if larger |

No pin was changed and no SDK source is patched. CMake configuration still
downloads nothing and never builds a dependency.

Nothing is cached in this first integration. Every run provisions from
scratch, which also proves that a clean build works without a cache. If
caching becomes useful later:

- cache the verified archives first;
- cache a compiled prefix only under a key that covers compiler, runtime,
  source digests, options and image, and re-verify the prefix after restoring
  it;
- never cache qualification results.

## Workflow

The workflow is `.github/workflows/aravis-instrumented-tsan.yml`. Its job,
`Aravis instrumented TSan`, runs on `ubuntu-24.04` for `pull_request`, `push`
to `main` and `workflow_dispatch`.

Configuration:

- `contents: read` and `persist-credentials: false`. The job also has
  `actions: read`, used to read its own artifact back by ID (QA-004-R1).
- Action pins are the same commits used by the existing workflows.
- No `continue-on-error`.
- The job is bounded at 90 minutes. Steps are bounded at 10 minutes
  (prerequisites), 5 (TSan probe), 30 (provisioning), 40 (build) and 30
  (matrix). The matrix has a 25-minute `--deadline` of its own.
- `JOBS=4` for the 4 vCPU / 16 GB runner.

Steps, as corrected by [QA-004-R1](GIGE-MEL-QA-004-R1-design.md):

1. Record the tested commit and tree.
2. Install the prerequisites (recorded with `dpkg-query`) and the pinned
   Meson. Record the runner image, kernel, compiler and runtime.
3. Run the TSan runtime compatibility probe
   (`scripts/tsan_runtime_probe.py`). It compiles and runs a small
   instrumented program, which must run cleanly, and a race control, which
   must be reported. Kernel settings such as the root-only
   `vm.mmap_rnd_bits` are recorded as verified or unavailable and are never
   changed.
4. Provision into `$RUNNER_TEMP/aravis-instrumented-tsan/prefix`. Partial
   provisioning evidence is kept if this fails.
5. Configure from the `tsan` preset with `-DCMAKE_CXX_COMPILER=g++-14`, the
   required options and `PKG_CONFIG_PATH` set to the prefix. Then build.
6. Run `instrumented_tsan_matrix.py run`.
7. Always seal `$RUNNER_TEMP/aravis-instrumented-tsan/artifact`, a
   dedicated directory with no source tree, credentials or user data.
   `EVIDENCE.sha256` lists every file. Its SHA-256, the original identity,
   becomes a step output.
8. Upload the sealed directory (`if-no-files-found: error`, 14 days).
9. Retrieve the exact artifact by its uploaded ID through the REST API,
   checking its name, run, digest and zip SHA-256. Absence after
   finalization is retried a bounded number of times.
10. Verify the whole published directory against the sealed identity and
    the retained original. After a successful matrix, also require PASS.
11. Write the job summary, including the probe report. The job fails when
    the upload or verification failed, so an unpublished qualification
    cannot pass.

`ci.yml` and `documentation.yml` are unchanged.

## Coverage and remaining boundaries

The coverage is exactly QE-TSAN-ARAVIS-SOFTWARE-UNSUPPRESSED, now run on every
pull request:

- 13 registered software Aravis tests, through nine executables, plus (since
  [DEPLOY-003-R1](GIGE-MEL-DEPLOY-003-R1-design.md#native-factory-in-the-matrix))
  `native_deployment_image_agreements` through `native_agreement_consumer`:
  14 targets, ten executables before DEPLOY-005;
- `native_qualification_image_delivery` through `native_qualification_consumer`
  verifies real plain and multipart callbacks, exact pixels, test-time
  semantics, fail-closed controls and retirement: 15 targets, eleven executables;
- the full loopback: 20 transport scenarios including E3, plus the socket
  audit;
- E3's 11 native diagnostic invocations, each qualified individually;
- the selected-timing native producer and its analyzer.

Not covered by the claim:

- libc, libstdc++, libxml2, libffi, pcre2 and zlib are not instrumented.
- The Python orchestration (E3 collector and verifier, selected-timing
  analyzer, the runner itself) is recorded as uninstrumented orchestration.
- The physical-camera test and the stock-library lane keep their
  suppressions.
- The deliberate-race and timeout controls do not run in hosted CI. They
  remain available for targeted local qualification (QA-003-R1).

This is not a claim that Aravis or GLib is race-free. It is not a hardware,
timestamp or Pleora claim.

## Registering a new software Aravis test

A new `add_test(NAME aravis_...)` in `cmake/GigeMelAravis.cmake` needs:

1. a fixed `Contract` in `SOFTWARE_TARGETS`: executable, arguments, exact
   completion line, ordered path markers, allowed prefixes, libraries,
   `required_options=_SOFTWARE` and deadline;
2. a `CTEST_EQUIVALENTS` entry;
3. no suppression unit linked in the unsuppressed configuration (use
   `gige_mel_aravis_tsan_suppression`).

Until these exist, the guards and the hosted matrix fail:

- `instrumented_tsan_lane_guard` fails
  (`test_every_registered_software_test_has_one_fixed_equivalent`);
- the hosted matrix refuses the build tree with a registration mismatch.

Update the expected counts (15 targets, eleven executables since DEPLOY-005)
in the guards and these documents in the same change. A qualified
registration made outside `cmake/GigeMelAravis.cmake` also needs a
`CTEST_SOURCES` entry naming its file; the matrix counts it only from there.

## Running the same matrix locally

```sh
# Once: the instrumented prefix (official archives, checksum-verified).
scripts/provision_tsan_dependencies.sh "$PWD/build/tsan-deps/prefix" \
  --download-dir "$PWD/build/tsan-deps/archives"
# The qualified software build (same compiler family as the prefix).
PKG_CONFIG_PATH="$PWD/build/tsan-deps/prefix/lib/pkgconfig" cmake --preset tsan -B build/aravis-instrumented-tsan \
  -DGIGE_MEL_BUILD_ARAVIS=ON -DGIGE_MEL_BUILD_PLEORA=OFF \
  -DGIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE=ON -DGIGE_MEL_ARAVIS_HARDWARE_TESTS=OFF \
  -DGIGE_MEL_BUILD_NATIVE_FACTORY=ON -DGIGE_MEL_INSTALL_NATIVE_FACTORY=OFF \
  -DGIGE_MEL_BUILD_NATIVE_QUALIFICATION=ON
cmake --build build/aravis-instrumented-tsan --parallel 4
# One complete matrix into a fresh directory, then re-check the evidence.
python3 -B scripts/instrumented_tsan_matrix.py run --build build/aravis-instrumented-tsan \
  --prefix build/tsan-deps/prefix --output build/aravis-instrumented-tsan-evidence
python3 -B scripts/instrumented_tsan_matrix.py verify --evidence build/aravis-instrumented-tsan-evidence
```

On Debian 13, the distribution Meson (1.7) and GCC 14 work as they are. On
Ubuntu 24.04, use `CC=gcc-14 CXX=g++-14`, add `-DCMAKE_CXX_COMPILER=g++-14`,
and install the pinned Meson as the workflow does. An inherited `TSAN_OPTIONS`
does not need to be unset, because the orchestrator withholds it.

To inspect a hosted run, download the `aravis-instrumented-tsan-<run>-<attempt>`
artifact from the run page and start with `qualification/matrix-summary.md`.
Then run `instrumented_tsan_matrix.py verify --evidence <dir>/qualification`.
Per-target details are in `qualification/targets/<target>.json`. E3 children
are in `e3-native-children.json` and the analyzer in
`selected-timing-analyzer.json`. The dependency build is under `provisioning/`
and the configure and build logs are under `build/`.
