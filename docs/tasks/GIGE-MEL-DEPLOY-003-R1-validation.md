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

Pre-commit run (working tree), then repeated from the committed source; see
Committed-source qualification.

| Item | Pre-commit result |
| --- | --- |
| Matrix | 14/14 PASS, 0 sanitizer reports, E3 11 native children, analyzer validated, 143 evidence files |
| Native target | `native-deployment-image-agreements`: PASS at `stage=complete`, exit 0, 28.3 s, cleanup complete, UDP 3956 free, 17/17 path markers in order, completion line observed |
| Consumer | `native_agreement_consumer`, 2 instrumented project units, `main` calls `__tsan_func_entry` |
| Provider DSO | `libgige_mel_provider_native.so.0.1.0`, 33 instrumented project units, 34 TSan constructors |
| Profile modules | `libcontrolled_two_gvsp_profile.so` and `libcontrolled_mono16_gvsp_profile.so`, 2 instrumented units each |
| Loaded Aravis/GLib | `libaravis-0.8.so.0.8.36`, `libglib/gio/gobject/gmodule-2.0.so.0.8400.4`, all from the QA-001 instrumented prefix, fingerprints equal to `PROVENANCE.txt` |
| Runtime | `/usr/lib/x86_64-linux-gnu/libtsan.so.2.0.0` (`d4d8d0b7…`), runtime-owned hooks, effective `suppressions=''` |
