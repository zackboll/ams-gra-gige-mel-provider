# GIGE-MEL-DEPLOY-003-R1 — Hosted ASan timing failure and native factory qualification

Corrects PR #88 ([DEPLOY-003 design](GIGE-MEL-DEPLOY-003-design.md)). Results
are in the [R1 validation record](GIGE-MEL-DEPLOY-003-R1-validation.md).

| Identity | Value |
| --- | --- |
| Reviewed commit / tree | `956c9d32b2fb8da5456e58b27e349906e8e840e4` / `bcf3281616a6e26838112b05b90e4eaaef1b224b` |
| Base (`origin/main`) | `7eaf28b8759a5b87e255d497e58756d8205f6d67` (tree `3328a8bfd91c80b19446944f40caf10c24029789`) |

R1 changes no production source. The DEPLOY-003 parser, agreement ownership,
factory composition, native topology admission, dynamic profile loading,
Health publication and timing authorization are unchanged.

## Hosted failure

Branch-push run
[49724214502](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49724214502),
job `sanitizers (asan)`
[153174774753](https://github.com/zackboll/ams-gra-gige-mel-provider/actions/runs/49724214502/job/153174774753),
head `956c9d3`. SDK-free ASan/UBSan passed 79/79. The Aravis ASan/UBSan suite
passed 89/90:

```text
21 - provider_multi_image_timing (Failed)
FAIL timing concurrency, Health during apply/readback and callback reentry:
524: h["gige_mel.image_timing_state"] == "applying"
```

The completion line `MSTREAM007_TIMING_COMPLETE 13 scenarios` was absent. No
sanitizer diagnostic appeared, and every other scenario passed in the same
process.

## Root cause: a test observation-ordering defect

The reviewed test assumed that the first Health sample *recorded* after the
apply barrier was entered had also been *captured* after it.

The Health worker (`src/provider/health_channel.cpp`, `run()` and `publish()`)
repeats these steps:

1. clear `prompted`;
2. capture one snapshot under `state_mutex` (`health_snapshot()`);
3. dispatch Status, Detailed, then BIT and subsystem callbacks, holding no
   provider lock;
4. wait up to 100 ms or for a prompt.

`configure_timing_locked()` sets `timing_in_progress` under `state_mutex`
before `apply_image_timing()`. It clears it under `state_mutex` together with
the new generation and snapshot. Each snapshot is therefore consistent, but it
describes the instant of step 2, not the instant of dispatch.

The reviewed `HealthObserver::next()` took the sample count and waited for it
to grow. Suppose the worker captured a snapshot just before the transaction
entered the barrier and was still dispatching it. That sample was then the
next one recorded. It correctly reported `current` at the earlier generation,
and line 524 failed. Lines 553–555 (readback barrier) have the same defect.
Line 561 (after completion) could likewise have accepted a snapshot captured
during the transaction.

ASan's slower execution and hosted scheduling widen the gap between capture and
record, which explains why it appeared there. That does not make it a flake:
the ordering is legal under the published contract, and R1 reproduces it
deterministically on GCC Debug, ASan/UBSan and TSan.

The production behavior is correct. Every captured snapshot is either
`applying` with no values or one complete authoritative snapshot. Making the
reviewed assertion hold in production would have required suppressing valid
samples, or holding `state_mutex` across dispatch (a callback under a provider
lock, which the repository forbids).

### Second defect: observer and barrier cleanup

The reviewed `HealthObserver` disabled its channel only in `stop()`. Any
exception before `stop()` destroyed the observer (mutex, condition variable,
sample storage) while its channel stayed attached and enabled with a callback
that captured `this`. The next dispatch then used freed memory.

The `Gate`s were stack objects while an asynchronous `send()` was blocked in
them. A failed assertion between `wait()` and `open()` destroyed the promise
that the blocked task waited on. The task was left to fail its own 4 s bound
instead of completing, and the future's destructor then waited for it.

## Correction (test-only)

### Causal observation

`HealthObserver` (`tests/provider_timing_tests.inc`) records every Detailed
sample in capture order and provides:

- `fence()`: the current sample count;
- `after_fence(mark)`: the first sample recorded after `mark`, and the one
  after it. The second was captured after the fence, because one worker
  captures the next snapshot only after the previous dispatch returns. The
  first may predate the fence;
- `hold_next()`, `await_held()` and `release()`: a bounded, test-only gate in
  the observer's own callback. It holds one already-captured sample before
  that sample is recorded.

`concurrency()` uses them in both barrier phases:

1. `hold_settled()` waits for a sample captured after the previous transaction
   completed and checks it is the complete authoritative snapshot. It then
   holds the worker in the dispatch of the next sample, which is also captured
   before the transaction.
2. The transaction enters its barrier (apply, or readback).
3. The held sample is released. `after_fence()` returns it (`in_flight`) and
   the next sample (`during_apply` or `during_read`).
4. `in_flight` must be the complete `current` snapshot of the earlier
   generation. `during_*` must be `applying` at that generation, with
   `image_timing_products=0` and no current or historical value.
5. Before the barrier opens, the transaction is confirmed still blocked
   (`wait_for(0s)` times out), so `during_*` was captured while it was closed.
6. After completion, the first sample captured after the completion fence must
   be `current`, with the exact new values at the next generation.
7. After the channel is retired, every recorded sample is checked. It is
   either `applying` at a generation whose transaction was in progress, or
   `current` with exactly the authoritative values of its generation.
   Generations never decrease.

The hosted ordering is therefore forced on every run, in both phases. Nothing
is retried, discarded or slept on. The bounded waits (3 s) only detect a
missing sample. The racing Enable, last-disable, callback-reentry, detach and
Control-retirement checks are unchanged.

### Retirement guarantees

- `HealthObserver` owns its channel through a last-declared `Attachment`. On
  every exit it releases any held dispatch, disables the channel (joining the
  worker) and detaches it (draining callbacks) before the samples and
  synchronization members are destroyed. `close()` does the same and checks
  the results; a failed detach is retried by the destructor.
- `health_detail()` uses the same observer.
- `Concurrent` owns both gates and every asynchronous task. It is declared
  after the objects the tasks use. On every exit it opens both gates, joins
  every task, and then clears the fixture hooks under the fixture mutex.
- `nested`, written by a listener hook, is declared before the fixture, so it
  outlives every receiver.

### Regression registration

`provider_timing_health_observation` runs `provider_multistream_tests
timing-health-r1` and requires `DEPLOY003R1_TIMING_HEALTH_COMPLETE 2
scenarios`:

- `failure_cleanup` throws while the Health worker is held in the observer's
  callback and a transaction is blocked in its apply barrier. It then requires
  that the transaction completed (joined), the hooks are cleared, the Health
  channel is detached (`enable()` fails and `detachChannel` returns
  `BadPointer`), and configuration and Health remain usable.
- `concurrency` is the corrected scenario. It also runs as the seventh of the
  13 `provider_multi_image_timing` scenarios, which still require
  `MSTREAM007_TIMING_COMPLETE 13 scenarios`.

## Native factory in the matrix

Independent review finding P2: `native_deployment_image_agreements` was outside
the QA-004 unsuppressed matrix. That test covers the actual exported
`getAPI_Manager`, version 3 deployments, two test-only matched profile
modules, and native Aravis initialization and admission over the controlled
loopback camera.

R1 extends the fixed matrix from 13 to 14 targets. It does not add a separate
lane.

| Item | Change |
| --- | --- |
| `SOFTWARE_TARGETS` | Adds `native-deployment-image-agreements` (`native_agreement_consumer`). It requires 17 ordered path markers (every PASS line of the consumer, exactly once) and the exact completion line. Allowed prefixes cover identity and geometry lines and exactly the three expected composition diagnostics. `single_process`, `udp_3956`, 300 s deadline |
| Runner-owned arguments | New `build_arguments` (`libgige_mel_provider_native.so`, `controlled-profiles`). The runner resolves them inside the admitted build tree; no caller argument is accepted |
| Dynamically loaded objects | New `required_project_objects`. The provider DSO and both profile modules must each be initialized exactly once, from the admitted build tree, with instrumentation evidence (`-fsanitize=thread` DWARF producers, TSan constructors, no sanitizer hooks) |
| `CTEST_EQUIVALENTS`, `CTEST_SOURCES` | The registration counts only when made in `CMakeLists.txt`, and its arguments must equal the runner's resolved paths |
| Build admission | Requires `GIGE_MEL_BUILD_NATIVE_FACTORY=ON` and `GIGE_MEL_INSTALL_NATIVE_FACTORY=OFF`; the DSO and module directory must exist |
| Matrix acceptance | Independently re-checks the arguments and project-object evidence in the record |
| Hosted workflow | Builds the native factory (not installed); the step is renamed to 14 targets |

Every other QA-004 contract applies unchanged to the new target: approved
flags, runtime-owned hooks, fingerprinted dependencies, output contract,
cleanup, port, retention and evidence sealing. No contract was weakened.

The consumer printed three admission lines that duplicated earlier ones: the
differential `two-color` control, and the version 2 and version 3 `integer`
admissions. The exact-once marker rule would reject them, so the consumer now
labels those lines. Its checks are unchanged.

The native factory is not installed, and installation with instrumented SDK
libraries is still refused (`gige_mel_validate_deployment_sdk`).

## Out of scope

- Production timestamp, pixel representation, acquisition and retirement
  behavior, dependency versions and upstream declarations are unchanged.
- The intermittent `gvcp_single_owner` failure recorded in DEPLOY-003 is
  separate and remains a follow-up.
- Native evidence remains admission only.
