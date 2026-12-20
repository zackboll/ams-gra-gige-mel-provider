# GIGE-MEL-INTEGRATE-001-R3 — Detect the compiler for the archive mismatch control

## Original R2 result: QUALIFICATION_FAILED

R2 candidate `3631e180a4d74719dfa9d8ff0c73c0ef52913df5`, tree
`d11c87f060f06c17dbf36aa79921fc92d6da7ecb`, completed with
`TERMINAL_QUALIFICATION_EXIT=1`. The sole failing gate was `relocated-native`
(exit 1). Its log, original gate results, source/tree identities, and focused
compatibility results remain under `build/integrate-001-r2/`. The original
campaign and [R1 record](GIGE-MEL-INTEGRATE-001-R1-validation.md) remain intact.

The failing command was part of CMake's compiler probe in the isolated
`standalone-flags-mismatch` configure (the working directory was the probe's
`TryCompile-us8CRZ` directory):

```text
/usr/bin/g++ -fno-aligned-allocation -o CMakeFiles/cmTC_539e2.dir/testCXXCompiler.cxx.o -c /tmp/gige-mel-integrate-r2-native.2YKCck/native/standalone-flags-mismatch/CMakeFiles/CMakeScratch/TryCompile-us8CRZ/testCXXCompiler.cxx
g++: error: unrecognized command-line option '-fno-aligned-allocation'; did you mean '-fno-sized-deallocation'?
```

The harness unconditionally supplied a Clang option to GCC 14.2.0. The matching
build had already passed. The negative control never reached the linker, and
the ordinary installed factory witness did not run. This was a test-harness
defect, not evidence of a production or archive-identity defect.

## Corrective qualification

Harness commit `3465d82fc3d710b4a986b763ffe79ec2e4a39677`, tree
`1e13019abf141cfe63bee110a9ce9cdb213098e1`. The harness reads
`CMAKE_CXX_COMPILER_ID` from the matching standalone build's CMake metadata,
not from the driver filename. It selects `-fabi-version=11` for `GNU` and
`-fno-aligned-allocation` for `Clang`; other IDs fail explicitly. No flag is
silently substituted or dropped. Configuration must succeed. The verbose
negative build must fail at the module link step with an undefined
`require_matching_profile_archive` symbol, no other undefined symbols, and
no output module. No archive or loader code changed.

| R3 gate | Result | Retained evidence under `build/integrate-001-r3/` |
| --- | --- | --- |
| GCC 14.2.0 Release matching and negative controls | PASS. The matching module linked; with `-fabi-version=11`, configuration and both object compilations succeeded, and module linking rejected the missing matching symbol. The Debug/Release, changed-header-closure, and missing-marker controls also failed at the expected link step. | `candidate/relocated-native.log` |
| Clang 19.1.7 Debug matching and negative controls | PASS. The matching module linked; with `-fno-aligned-allocation`, configuration and both object compilations succeeded, and module linking rejected the missing matching symbol. The other three archive controls also failed at the expected link step. | `clang-controls.log` |
| Complete relocated-native installation | PASS, exit 0; `INTEGRATE001_INSTALLED_FACTORY_COMPLETE` emitted. | `candidate/relocated-native.log`, `candidate/relocated-native.exit` |
| Source/input audit | PASS. Only the negative-control harness changed between the R2 and R3 executable qualification sources. Before/after identities and retained R2 checksums matched. | `affected-input-audit.log`, `r2-retained.sha256` |

The native gate rebuilt and relocated the ordinary GCC Release provider and
Cognex module with an external Aravis 0.8.36 runtime. It reproduced the agreement
admission and timestamp-blocker witnesses. The ordinary factory witness
verified explicit selection and no fallback, model and trigger admission,
policy rejection before writes, quantized readback, acquisition with publication
rejected by the unchanged timestamp gate, and retained-channel/module retirement.
The missing-runtime control still failed before factory lookup. An earlier
tool invocation was stopped by the tool's 30-second timeout before it reached
the negative controls; its partial log is retained and is not a gate result.

## Integrated qualification ledger

| Gate group | Passing result and applicability |
| --- | --- |
| Relocated SDK-free authoring | R2 exit 0. The SDK-free invocation returns before the negative controls; its matching build, tools, isolation and SDK inputs are unchanged. |
| SDK-free compiler and sanitizer suites | R2 GCC Debug/Release, Clang Debug, GCC ASan/UBSan and GCC TSan: 85/85 CTests each. Test inventory, code and build inputs are unchanged. |
| Stock Aravis suites | R2 GCC Debug/Release, Clang Debug and GCC ASan/UBSan: 100/100 each; GCC TSan: 96/96. No provider, fixture or SDK inputs changed. |
| Installed consumers and examples; package isolation | R2 installed GCC Debug/Release and Clang lanes and all five isolation gates passed, including the relocated SDK-free package. Installed executable, header and CMake inputs and R1 policy are unchanged. The validation records are documentation, not SDK inputs. |
| Unsuppressed instrumented TSan | R2 15/15 targets, zero sanitizer reports; evidence manifest verified. Matrix inputs are unchanged. |
| Relocated native and compiler-specific archive controls | R3 passing results replace the failed R2 native gate for the corrected harness. R2 itself remains failed. |
| Documentation and integrity | R2 passed; rerun for the final validation record and delivery source (logs under `build/integrate-001-r3/final-checks/`). |

**Integrated local verdict: PASS.** Hosted CI is separate; delivery disposition
is **READY_FOR_INDEPENDENT_REVIEW — HOSTED_CI_PENDING**. This qualifies the
loopback fixture, not a physical camera or production MEL Image delivery. The
integration-start timestamp gate and MEL completeness are unchanged: functional
**39/94 (41.5%)**, surface **65/94 (69.1%)**, task-specific delta **zero**.