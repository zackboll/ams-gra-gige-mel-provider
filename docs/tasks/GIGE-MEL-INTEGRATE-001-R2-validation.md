# GIGE-MEL-INTEGRATE-001-R2 — Isolated tools and archive compatibility

Reviewed PR #96 HEAD: `eba2794206e3347c4c7caa692e1482eda1504649`.
Incorporated main: `74da88832c249d5275664def9ebbcfa066cdb1e0`.
The [original and R1 records](GIGE-MEL-INTEGRATE-001-R1-validation.md)
are historical and unchanged. R2 evidence is under `build/integrate-001-r2/`.

## Review baselines

- The [PR GCC Debug job](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/50652881968/job/156298187042)
  and [push GCC Debug job](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/50652878959/job/156298178046)
  passed their 85 SDK-free CTests and failed standalone authoring with
  `bwrap: execvp cmake: No such file or directory`. Both logs are retained.
  The recorded Ubuntu 24.04 image, `20261129.29.1`, preloads CMake 3.31.6
  into `/usr/local` (the image recipe uses `/usr/local/bin` and
  `/usr/local/share`). The sandbox deliberately uses `/usr/bin:/bin`.
  Local Debian used `/usr/bin/cmake` and `/usr/share/cmake-3.31` and passed.
  The corrected hosted job installs distro `cmake`/`cmake-data` and uses
  system Ninja and the selected provider compiler. The isolated preflight
  executes the tools and builds/runs a C++20 standard-library probe before
  touching the standalone build. Checkout exclusion and network isolation
  remain required. No new runner-wide security exceptions were added.
- The reviewed helper configured and linked a Release external module
  against the original relocated Debug SDK archive. The generated imported
  location and actual link command are retained in `reviewed-mismatch.log`.
  This demonstrates a missing archive check at build time, not a native
  failure: the old module-to-provider comparison still had its own checks.

## Correction and qualification scope

The [design](GIGE-MEL-INTEGRATE-001-design.md#matching-ownership-and-testing)
describes the link-time archive check and independent loader check. The
standalone camera source is unchanged (56 nonblank lines). The installed
profile interfaces, R1 isolation exceptions, dependency pins and camera
behavior are unchanged. The identity format and compiled archive/module
inputs changed, so the original binary, relocation and sanitizer witnesses
are retained as historical records, not reused as passes for the R2 build.
The corrective campaign reruns the affected build and install suites and
the existing 15-target TSan matrix, not a new sanitizer campaign.

R2 does not qualify physical cameras, production MEL Image delivery or
integration-start timestamps, and does not promise a stable binary ABI.
MEL completeness is unchanged: 94 applicable, 31 generic, 8 delegated,
19 partial, 26 deliberately stubbed, 10 unimplemented; functional 39/94
(41.5%), surface 65/94 (69.1%), task-specific delta zero.

## Retained R2 result

Candidate `3631e180a4d74719dfa9d8ff0c73c0ef52913df5`, tree
`d11c87f060f06c17dbf36aa79921fc92d6da7ecb`, finished with
`TERMINAL_QUALIFICATION_EXIT=1`. The only failed gate was `relocated-native`:
the flags control supplied a Clang-only option to GCC and stopped during
CMake's compiler probe, before module linking and the ordinary factory witness.
The [R3 record](GIGE-MEL-INTEGRATE-001-R3-validation.md) records the correction
and which R2 results still apply. The original R2 result remains failed.