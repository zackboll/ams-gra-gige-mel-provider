# GIGE-MEL-DEPLOY-003-R1 validation

[Design](GIGE-MEL-DEPLOY-003-R1-design.md) ·
[DEPLOY-003 validation](GIGE-MEL-DEPLOY-003-validation.md)

Raw logs are retained in the ignored `build/deploy-003-r1/` directory. The
DEPLOY-003 evidence in `build/deploy-003/` is untouched. No SDK artifacts or
captures are published.

## Hosted failure evidence

| Item | Value |
| --- | --- |
| Run | [49724214502](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49724214502), event `push`, head `956c9d32b2fb8da5456e58b27e349906e8e840e4` |
| Failed job | `sanitizers (asan)`, [153174774753](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49724214502/job/153174774753) |
| Other jobs | `sanitizers (tsan)`, `build (g++, dev)`, `build (g++, release)`, `build (clang++, dev)`: success |
| Retained log | `build/deploy-003-r1/hosted/job-153174774753.log`, SHA-256 `079a24668d48190a4aeed9e3769fde8cfdf4e3340ce4d1ef422ce2ff4fb696cc` |
| Retained run metadata | `build/deploy-003-r1/hosted/run-49724214502.json`, SHA-256 `7040305b4394193ab43175ab81df22de568bacf48ba6b09b04a2d7ca6c2ded72` |
| SDK-free ASan/UBSan | 79/79 passed |
| Aravis ASan/UBSan | 89/90; `provider_multi_image_timing` failed at `524: h["gige_mel.image_timing_state"] == "applying"`; completion line absent; no sanitizer diagnostic |

## Deterministic reproduction

Reviewed source: commit `956c9d32b2fb8da5456e58b27e349906e8e840e4`, tree
`bcf3281616a6e26838112b05b90e4eaaef1b224b`, in the disposable worktree
`build/deploy-003-r1/repro-src`. The only change is a test-only patch,
`build/deploy-003-r1/logs/repro-instrumentation.patch` (SHA-256
`bf068fba91abbc69d7b1ebb5621e02e08f97ae971e839df9e7816eb99ca2e300`). It adds:

- a hold in the reviewed observer's callback, which holds one sample after
  capture and before it is recorded;
- a hook in the reviewed `next()` that releases the hold after `next()` has
  taken its starting count.

The reproduction then runs the reviewed `concurrency()` steps up to line 524
unchanged. The order is:

1. the worker captures a valid `current` snapshot (generation 1) and is held
   in its dispatch;
2. the transaction enters its apply barrier;
3. `next()` takes its count, and the held sample is released and recorded;
4. the reviewed assertion evaluates that sample.

| Configuration | Result (reviewed test) |
| --- | --- |
| GCC Debug | `REPRO next() sample: image_timing_state=current generation=1 100.frame_rate_hz=10`, then `FAIL timing-repro: 618: h["gige_mel.image_timing_state"] == "applying"` (the reviewed line-524 assertion) |
| GCC ASan/UBSan | Same sample, same failure, no sanitizer report |
| GCC TSan | Same sample, same failure, no sanitizer report |

The sample is a complete, valid snapshot of the state before the transaction.
The assertion is invalid under this legal ordering. Production publication is
unchanged.

For context only, 40 unforced runs of the reviewed `timing` mode each under
GCC Debug and ASan/UBSan passed locally (0/80 natural recurrences). That is
not used to classify the failure.

**Cleanup defect.** The same patch also adds `timing-cleanup-repro`. It throws
inside a reviewed `HealthObserver` scope and then prompts the channel that the
observer left behind:

| Configuration | Result (reviewed observer) |
| --- | --- |
| GCC Debug | The channel stays attached; `enable()` returns `Success` (worker still running); the leaked worker dispatches after the observer is destroyed |
| GCC ASan/UBSan | `ERROR: AddressSanitizer: stack-use-after-scope` in the observer's callback, on the Health worker started by `HealthChannelImpl::enable()` |
| GCC TSan | `WARNING: ThreadSanitizer: heap-use-after-free` in the observer's sample storage |

## Corrected regression

The corrected `concurrency()` forces the same in-flight sample in both barrier
phases on every run, and `failure_cleanup()` is a new scenario. Both run in
`provider_timing_health_observation`; `concurrency()` also runs inside
`provider_multi_image_timing`.

### Timing stress campaign

`build/deploy-003-r1/stress.sh`: every iteration recorded, nothing retried or
discarded; a pass needs exit 0 and no sanitizer line. Run against the
corrected working tree before commit.

| Configuration | `timing-health-r1` | `timing` (all 13 scenarios) |
| --- | --- | --- |
| GCC Debug | 40/40 | 30/30 |
| GCC ASan/UBSan | 40/40 | 30/30 |
| GCC TSan | 40/40 | 30/30 |

## Native factory instrumented qualification

Pre-commit run against the uncommitted working tree. The counted run is the
committed-source matrix in
[Committed-source qualification](#committed-source-qualification).

| Item | Pre-commit result |
| --- | --- |
| Matrix | 14/14 PASS, 0 sanitizer reports, E3 11 native children, analyzer validated, 143 evidence files |
| Native target | `native-deployment-image-agreements`: PASS at `stage=complete`, exit 0, 28.3 s, cleanup complete, UDP 3956 free, 17/17 path markers in order, completion line observed |
| Consumer | `native_agreement_consumer`, 2 instrumented project units, `main` calls `__tsan_func_entry` |
| Provider DSO | `libgige_mel_provider_native.so.0.1.0`, 33 instrumented project units, 34 TSan constructors |
| Profile modules | `libcontrolled_two_gvsp_profile.so` and `libcontrolled_mono16_gvsp_profile.so`, 2 instrumented units each |
| Loaded Aravis/GLib | `libaravis-0.8.so.0.8.36`, `libglib/gio/gobject/gmodule-2.0.so.0.8400.4`, all from the QA-001 instrumented prefix, fingerprints equal to `PROVENANCE.txt` |
| Runtime | `/usr/lib/x86_64-linux-gnu/libtsan.so.2.0.0` (`d4d8d0b7…`), runtime-owned hooks, effective `suppressions=''` |

## Committed-source qualification

| Item | Value |
| --- | --- |
| Tested commit | `9ef2fac57bc12e69ae47ab69d7bcd2e0c9118b65` |
| Tested tree | `9fbe84db3e254436b0b6aefc34e6f8f4803292d0` |
| `origin/main` and merge-base | `7eaf28b8759a5b87e255d497e58756d8205f6d67` (tree `3328a8bfd91c80b19446944f40caf10c24029789`) |
| Source | Clean detached worktree `build/deploy-003-r1/final-src`; every lane recorded `HEAD`, tree and an empty `git status --porcelain` |
| Execution | One serialized chain (`build/deploy-003-r1/final/chain.sh`, `lane.sh`), one lane at a time; stock Aravis suites, the relocation qualifier and the matrix each held the host network lock |
| Acceptance | `build/deploy-003-r1/final/verify_lanes.py` checks each lane: exit file `0`, identity, CTest count with zero failures, both timing completion markers, both timing tests passed, and no sanitizer diagnostic line |

The R1 change set relative to the reviewed commit `956c9d3` touches no path
under `src/`, `include/`, `third_party/`, `cmake/`, `camera_profiles/` or
`examples/`, nor `CMakePresets.json`, `scripts/qualify_native_install.py`,
`docs/traceability/` or the `ci.yml`/`documentation.yml` workflows. The only
`CMakeLists.txt` changes are the new test registration and a comment.

| Lane | Executed result |
| --- | --- |
| SDK-free GCC Debug | 78/78 |
| SDK-free GCC Release | 78/78 |
| SDK-free Clang Debug (`clang++`, compiler ID `Clang`) | 78/78 |
| SDK-free GCC ASan/UBSan (`-fsanitize=address,undefined`) | 78/78, zero sanitizer lines |
| SDK-free GCC TSan (`-fsanitize=thread`) | 78/78, zero sanitizer lines |
| Stock Aravis 0.8.36 Debug | 91/91 |
| Stock Aravis 0.8.36 ASan/UBSan | 91/91, zero sanitizer lines |
| Stock Aravis 0.8.36 + native factory Debug | 94/94, including `native_deployment_image_agreements` (25.1 s) and its `DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE` marker |
| Unsuppressed Aravis/GLib instrumented TSan matrix | 14/14 PASS, zero sanitizer reports, 11 E3 native child records, selected-timing analyzer validated, 143 evidence files (140,126,345 bytes); `tracked_changes` 0 |
| Matrix evidence verification (`instrumented_tsan_matrix.py verify --require-pass`) | Passed: all 143 files match `MANIFEST.sha256` (`96c8dff6…`), recorded verdict PASS |
| Documentation (Doxygen 1.14.0, `docs` target) | Passed: 1195 HTML pages verified at `9ef2fac`; the only warning is the existing GenTL `with_registers` one |
| Release relocated native installation (`qualify_native_install.py --agreement-admission`) | Passed. Stock Aravis `libaravis-0.8.so.0.8.36` (`bf5667c7…`) copied to a separate runtime directory. The agreement consumer printed all 17 PASS lines and the completion marker, and loaded both test-only modules from the qualifier's temporary directory, never from the installed prefix. The common DSO isolation negative failed at `dlopen` of `libaravis-0.8.so.0`, as required |

### Timing regression coverage

In all eight CTest lanes, both tests were reported `Passed`. Each is
registered with a `PASS_REGULAR_EXPRESSION`, so a pass requires its
completion line:

- `provider_multi_image_timing` requires `MSTREAM007_TIMING_COMPLETE 13
  scenarios`.
- `provider_timing_health_observation` requires
  `DEPLOY003R1_TIMING_HEALTH_COMPLETE 2 scenarios`.

The raw `LastTest.log` of the release, clang, asan, tsan, aravis-asan and
aravis-native lanes contains both lines.

For dev and aravis, the raw log no longer holds the test output. After both
lanes had finished, an inventory listing (`ctest -N`) overwrote their
`LastTest.log`. The counted lane logs and exit files were not affected, and no
lane was rerun. See `build/deploy-003-r1/final/logs/note-lasttest-overwrite.txt`.

### Test inventory

Each CTest inventory equals the DEPLOY-003 qualification inventory plus
`provider_timing_health_observation`; no registration was removed. Those
DEPLOY-003 runs used `6715140`. The reviewed `956c9d3` changes only
`docs/tasks/GIGE-MEL-DEPLOY-003-validation.md` relative to it.

| Configuration | DEPLOY-003 (`6715140`/`956c9d3`) | R1 (`9ef2fac`) |
| --- | --- | --- |
| SDK-free | 77 | 78 |
| Stock Aravis | 90 | 91 |
| Aravis + native factory | 93 | 94 |

### Native target in the committed-source matrix

Record: `build/deploy-003-r1/final/instrumented-evidence/targets/native-deployment-image-agreements.json`.

| Item | Result |
| --- | --- |
| Verdict | PASS, `stage=complete`, exit 0, 25.6 s; 0 sanitizer diagnostics; `negative_control` false |
| Output contract | All 17 path markers exactly once, in order, including the three labelled lines. Exact completion line `DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE (admission only; no Image delivery or timestamp claim)` |
| Runner-owned arguments | `final/instrumented/libgige_mel_provider_native.so.0.1.0` and `final/instrumented/controlled-profiles`, resolved inside the admitted build tree |
| Consumer | `native_agreement_consumer`, 2 instrumented project units |
| Provider DSO | `libgige_mel_provider_native.so.0.1.0`, SHA-256 `a6545977…`, 33 instrumented project units, 34 TSan constructors |
| Profile modules | `libcontrolled_two_gvsp_profile.so` (`2e9e1463…`) and `libcontrolled_mono16_gvsp_profile.so` (`752edb87…`), 2 instrumented units and 2 TSan constructors each, loaded from the build tree |
| Loaded dependencies | `libaravis-0.8.so.0.8.36` (`72e53f00…`), `libglib`, `libgio`, `libgobject` and `libgmodule-2.0.so.0.8400.4`, all from `build/qa001/ext/prefix-tsan-script`; every SHA-256 appears in the retained `provenance/PROVENANCE.txt` |
| Runtime | `libtsan.so.2.0.0` (`d4d8d0b7…`); TSan hooks bound to the runtime; effective `suppressions=''` |
| Cleanup | Root exited before cleanup; no signalled, adopted or surviving descendants; retention complete; UDP 3956 free afterwards |
| Other 13 targets | All PASS, unchanged contracts |

### Integrity and guards

Run on the clean committed worktree. Logs:
`build/deploy-003-r1/final/logs/integrity-*.log`.

| Check | Result |
| --- | --- |
| MEL traceability | 125 upstream declarations verified; 13 negative controls rejected |
| Qualification evidence index | 94 entries, outcomes, tracked paths and anchors verified; 5 negative controls |
| Upstream (`vendor_upstream.py --verify`) | 120 pinned files |
| JSON (`verify_json.py`) | nlohmann/json 3.12.0, 2 pinned files |
| Proprietary content | Tree: 671 entries. History since `7eaf28b`: 687 entries. Full history from the root commit: 2277 entries. Nothing prohibited |
| Whitespace (`git diff --check 7eaf28b HEAD`) | Clean |
| Guard suites (`unittest`) | Lane 85, matrix 49, supervision 8, lane cleanup 15, published evidence 15, proprietary guard 2: all OK |
| R1 source boundary (`956c9d3..9ef2fac`) | No production, upstream, dependency-pin, preset, traceability or other-workflow path changed |

## Hosted CI

Runs on tested commit `9ef2fac`:

| Workflow | Event | Run | Result |
| --- | --- | --- | --- |
| Aravis instrumented TSan | `pull_request` | [49969692021](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49969692021) | Success. The 14-target matrix passed 14/14 with 0 sanitizer reports, and `native-deployment-image-agreements` passed. The published evidence was verified against the original: `EVIDENCE.sha256` `545c7b58…`, 158 files, and `MANIFEST.sha256` `ae22b6c7…`, 143 files |
| C++ documentation | `pull_request` | [49969692019](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49969692019) | `build` success; `deploy` and `verify-live` skipped (main-only) |
| C++ provider | `push` | [49969687177](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49969687177) | In progress when this record was written. `sanitizers (asan)` (the job that failed on `956c9d3`): success. SDK-free was 80/80 and Aravis 91/91; both timing tests passed. `sanitizers (tsan)` and `build (g++, release)`: success. Job log retained in `build/deploy-003-r1/hosted-final/` |
| C++ provider | `pull_request` | [49969692097](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49969692097) | In progress when this record was written. `sanitizers (tsan)`, `build (g++, dev)`, `build (g++, release)` and `build (clang++, dev)`: success |

The hosted SDK-free count (80) differs from the local count (78). The same
difference existed before R1: the reviewed hosted run had 79 against 77
locally. `ci.yml` configures SDK-free lanes with
`-DGIGE_MEL_TEST_CONTROL_AUTHORITY=ON`, which adds `control_authority_contract`
and `control_authority_stale_gvcp_ack`. Otherwise the hosted ASan inventory
equals the local one; both include `provider_timing_health_observation`.

This record is committed after `9ef2fac` as a documentation-only commit, which
triggers new runs. The PR states the hosted outcome for the final HEAD.

## Remaining limitations

- Native evidence is admission only: no native Float32 Image delivery,
  cadence, production timestamp, Pleora or physical detector qualification.
  The two profile modules are test-only and never installed.
- The instrumented matrix leaves libc and libstdc++ uninstrumented.
- The R1 correction is test-only. It shows that the hosted assertion was
  invalid under a legal ordering; it does not change or newly qualify
  production Health or timing behavior.
- The intermittent `gvcp_single_owner` failure recorded in DEPLOY-003 is
  separate follow-up work and is not addressed here.
