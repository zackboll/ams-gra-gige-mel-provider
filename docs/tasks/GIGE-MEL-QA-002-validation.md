# GIGE-MEL-QA-002 — Aravis loopback fixture register concurrency: validation

Design: [GIGE-MEL-QA-002 design](GIGE-MEL-QA-002-design.md).

## Identities

- **Starting point:** `origin/main` = `10565236f9e6d646fc729fa019f858ff71b7ba69`
  (tree `d368f29de414a8d69198d09f81132e745080dbdc`), fetched 2026-12-12. This
  matches the expected baseline. It is the merge of PR #79 (QA-001/QA-001-R1),
  so the earlier local QA-001 branch head `2a7c38f` is already included and
  needs no reconciliation. Existing worktrees under `build/qa001/` and
  `build/payload-r1/` were left intact.
- **Host:** Debian 13, Linux 6.12.121+deb13-amd64, glibc 2.41-12+deb13u6,
  GCC 14.2.0-19.
- **TSan runtime:** `/usr/lib/x86_64-linux-gnu/libtsan.so.2.0.0`, SHA-256
  `d4d8d0b7b10a25c6a129e8049cff0228fa53d16d7f6f86560ad9d215402530d4`.
- **Instrumented prefix:** `build/qa001/ext/prefix-tsan-script` was reused,
  not rebuilt. Its `PROVENANCE.txt` digests were reverified against the files
  and by the runner in every lane run.

| Library | SHA-256 |
| --- | --- |
| `libaravis-0.8.so.0` (0.8.36, archive `246deaa0…51bf`) | `72e53f007b95b29a369406bcdfb0fec7c0be53d7e7ff1bf55c86400de122ce6a` |
| `libglib-2.0.so.0` (2.84.4, archive `8a9ea109…bb90`) | `51b3aaf5ae22bfe7b94eb174b30727cb93379fb1fa6c788c665562dd757c266f` |
| `libgio-2.0.so.0` | `539dae9bbeef7903a945fbcb72ee30075ccf7e9b97be9d96da9f224cf59962ab` |
| `libgobject-2.0.so.0` | `6665bf57efdbe3bf4d4a6f5c06e955199d384c4686e8684b297c51579952f30c` |
| `libgmodule-2.0.so.0` | `b3e41633fc072848028739a4f5097793a5524b429f586d1bdb45c653b95ebea1` |

Retained evidence lives under `build/qa002/` (not committed): `baseline/`,
`qual/corrected/`, `qual/negctl/`, `qual/trial*/`, `explore/`, `logs/` and
`scripts/`.

## Campaign declaration

These campaigns were declared before any result was counted. Every campaign
was run serially, and nothing else bound UDP 3956 during a loopback run.

| Campaign | Executable | Executions | Pass criterion |
| --- | --- | ---: | --- |
| B: unchanged baseline, focused unsuppressed reproduction | `baseline-nosupp/aravis_gige_loopback_contract_tests` | 3 (fixed) | The original conflicting accesses are reported |
| C: corrected focused unsuppressed fixture | `fixture-tsan/aravis_gige_loopback_unsuppressed_tests` through `aravis-loopback-fixture` | 10 consecutive | Every run is admitted, completes the declared selection and has zero reports |
| N: direct-revoke regression control | `negctl-tsan/aravis_gige_loopback_unsuppressed_tests` through `control-aravis-loopback-direct-revoke` | 10 | Every run is admitted and executed, then rejected for a TSan report |

The two exploratory runs and the runner trial runs listed below came before
the declaration. They are retained and not counted.

## Baseline reproduction (campaign B)

**Source and build:**

- `git archive 10565236` into `build/qa002/src/baseline`. The only change was
  emptying `tests/support/tsan_gige_loopback_sdk.cpp`. The fixture, test and
  every other source are unchanged.
- Configured against the instrumented prefix: Debug, `GIGE_MEL_SANITIZERS=thread`,
  Aravis on, Pleora off (`build/qa002/scripts/baseline_build.sh`).

**Executable:** `build/qa002/build/baseline-nosupp/aravis_gige_loopback_contract_tests`,
SHA-256 `a3ad5499746731aa9a2df260d0bb5ae63363321a4a3d3b19d0ec2012a6d19889`,
Build ID `e4beda10d890c03c362eec89db89bae07571b068`.

- `nm` shows `__tsan_default_suppressions` only as an **undefined** reference
  (`U`, from E3's child-file code). The executable has no embedded definition.
  The `identity.txt` count line was written by `grep -c` and is corrected
  in that file.
- The loader trace (`LD_DEBUG=libs`) of each run initialized exactly the five
  prefix libraries and `/lib/x86_64-linux-gnu/libtsan.so.2`.

Each execution was a complete default run with
`TSAN_OPTIONS=halt_on_error=0:exitcode=66:second_deadlock_stack=1`, so the
full report set was retained. The runner was not used: this executable is not
one of its named targets, and `halt_on_error=0` is needed to collect every
report.

| Run | Exit | Reports | Seconds |
| ---: | ---: | ---: | ---: |
| 1 | 66 | 9 | 93.3 |
| 2 | 66 | 9 | 93.4 |
| 3 | 66 | 9 | 93.3 |

The same nine conflicting pairs appeared in all three runs. In each pair, one
side is the fixture and the other is the `ArvGvFakeCamera` thread (`_thread`).
The address is `ArvFakeCamera` register memory allocated by
`arv_fake_camera_new_full`.

| # | Fixture access | Simulator-thread access | Scenario |
| ---: | --- | --- | --- |
| 1 | `Simulator::control_privilege()` read, CCP `0x0A00` | `_thread` write (CCP, client `take_control` packet) | E3 (`:1297`) |
| 2 | `Simulator::acquisition_status()` → `arv_fake_camera_get_acquisition_status`, `0x124` | `_thread` write | E3 |
| 3 | `Simulator::stream_port()` read, `SCP0 0x0D00` | `_thread` write | E3 |
| 4–9 | `Simulator::revoke_control()` → `arv_fake_camera_set_control_channel_privilege` write, CCP | `_thread` → `arv_fake_camera_get_control_channel_privilege` read | Q1, Q2, Q3, Q4, Q5, Q6 (one each; in Q6 TSan sometimes reports the write as the current access) |

TSan reports each racing address pair only once per process. Accesses
reached earlier, by the constructor and by observations in T–E2, are
**unordered by the same source argument** (design inventory), but TSan did
not report them while the corresponding simulator-thread write had not yet
happened. The correction therefore covers every inventoried access, not only
the nine reported ones.

**Observation (baseline stdout).** The runtime-default
`__tsan_default_suppressions()` returns `NULL`. When E3 streamed that into
`std::cout`, the stream entered `badbit`, so no later stdout line (PASS lines
and the summary) was written. Exit status 66 and the stderr reports are the
outcome. This affects only an unsuppressed build of the *ordinary*
executable. The opt-in executable excludes E3, and the ordinary build always
defines the hook.

The historical QA-001 probe (`build/qa001/qual/nosupp`, 9 reports, 93.46 s)
is consistent with these runs and is preserved unchanged.

## Corrected focused unsuppressed campaign (campaign C)

**Build.** Tree `build/qa002/build/fixture-tsan`, configured from this
repository. The campaign below ran first at the implementation commit
`0107770756343a0aef97aee3de9ab91c4f46ea72` (C-a). It was then repeated in full
at `91b2ad582ae8536bf6679d11e95a33642761f51b` (C-b, the final source commit,
tree `1291e598…`) after hosted Clang rejected an unused constant (see
[Hosted CI](#hosted-ci)). Settings: Debug, `GIGE_MEL_SANITIZERS=thread`,
`GIGE_MEL_BUILD_ARAVIS=ON`, `GIGE_MEL_BUILD_PLEORA=OFF`,
`GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK=ON`, with pkg-config resolved from the
instrumented prefix.

**Executable.** `aravis_gige_loopback_unsuppressed_tests` (C-a SHA-256
`3b4e1ad26c10ad8cc4410df8b63e7e0df2308bc679a9c8f09a60de290240be67`, Build ID
`f19ff43717e5…`; C-b below). It has 12 instrumented project units, including
`tests/aravis_gige_loopback_contract.cpp` and
`tests/support/aravis_gv_loopback.cpp`. It does **not** include
`tsan_gige_loopback_sdk.cpp`. `libgige_mel_provider.so.0.1.0` (20 instrumented
units) was audited as well.

**Selection.** The fixed, argument-free selection, in order: T, A, B, C, C2, D1,
D2, E1, E2, M1, M2, L, R, Q1, Q2, Q3, Q4, Q5, Q6 and S. That is 19 transport
scenarios and 1 socket-audit case. **E3 is excluded.** Completion line:
`QA002_LOOPBACK_FIXTURE_COMPLETE 19 transport scenarios (E3 excluded) and 1 socket-audit case`.

| Runs | Runner verdict | Reports | Exit | Child seconds | Deadline |
| ---: | --- | ---: | ---: | --- | ---: |
| C-a: 10 consecutive (`qual/corrected/run-01` … `run-10`), executable `3b4e1ad2…` | **10/10 PASS** (`stage=complete`) | **0** | 0 | 85.49–85.65 | 300 s |
| C-b: 10 consecutive (`qual/corrected-final/run-01` … `run-10`), executable `71e66499f779974f862e3012888e3f912113dd0d44c6f1cb2f1e6044a97ee23d`, Build ID `ecb363eb722a…` | **10/10 PASS** (`stage=complete`) | **0** | 0 | 85.45–85.61 | 300 s |

Every record verified all of the following:

- the same executable SHA-256 before and after execution;
- each of the 20 PASS lines exactly once, with the completion line last;
- runtime-owned hooks only (all bound to `libtsan.so.2.0.0`);
- effective flags `halt_on_error=true`, `report_bugs=true`, `suppressions=`
  (empty), `ignore_noninstrumented_modules=false`;
- exactly one instance of each of the five fingerprinted prefix libraries
  loaded from the prefix;
- 16 audited loaded objects, with no embedded hooks.

The exact command (one per run, serial):

```sh
python3 -B scripts/instrumented_tsan_lane.py --target aravis-loopback-fixture \
  --executable build/qa002/build/fixture-tsan/aravis_gige_loopback_unsuppressed_tests \
  --prefix build/qa001/ext/prefix-tsan-script --log run-NN.log --record run-NN.json
```

**Genuine control loss in the unsuppressed runs.** Q1 printed the time from
the server-side CCP readback of zero to the SDK `control-lost` emission:
809–812 ms in all 20 runs. That is within the 1 s non-fast heartbeat period,
so the signal comes from the heartbeat poll, not from the fixture. The receive
woke 0–4 ms after the signal. Q2–Q6 passed their unchanged assertions on the
same SDK signal: no writes or streams after loss, exact lease cleanup, close
overlapping an in-flight emission, MEL failure with destination bytes
unchanged, admission refusal, and open-time refusal with reservation release.

**Remaining reports.** None. No report occurred wholly inside the SDK, so no
additional SDK qualification limit is recorded for this selection.

## Concurrency regression control (campaign N)

**What it is.** The control is an untracked scratch copy of the corrected tree
(`build/qa002/src/negctl`) with **one** change, retained in
`build/qa002/logs/negctl.diff`. In that copy, `Simulator::revoke_control()`
again makes the original direct
`arv_fake_camera_set_control_channel_privilege(…, 0)` write. That write is
representative of the old unordered fixture access. It was built with the same
settings as campaign C into `build/qa002/build/negctl-tsan`. Executable SHA-256:
`77a2fbf9e0415b2c64c2bb0a5bf7b041998fa282d4342235b05c674a4e6d7c6a`.

| Runs | Admitted | Executed scenarios before the report | Report | Runner verdict |
| ---: | --- | --- | --- | --- |
| 10 | 10/10 (all admission checks; `scratch_source`) | T–R passed in every run, then Q1 | **10/10** exactly one `data race`. The current access is a main-thread `arv_fake_camera_write_memory` ← `set_control_channel_privilege` ← `Simulator::revoke_control` ← `control_loss_active`. The previous access is a simulator `_thread` read via `get_control_channel_privilege` of the same CCP word. | **10/10 REJECTED** at `stage=functional-output`, reason `sanitizer/runtime diagnostic: WARNING: ThreadSanitizer: data race`. Exit 66. Each run took about 60.7 s. |

Admission, timeouts and crashes were all ruled out as causes. Every rejection
occurred after execution and was caused by the intended conflicting access.

**What it proves.** The opt-in executable, the runner contract and the
instrumented prefix together report the class of fixture access that QA-002
removes, at its original call site. A green campaign C is therefore not an
artefact of the lane.

**What it does not prove.** It restores only the revocation write; reports 1–3
came from E3 observations, which are outside this selection. Observation
reads are covered by the same mechanism (`READMEM`) and by source reasoning,
not by a separate control.

**Pre-declaration runs (retained, not counted).** Two exploratory direct runs,
`explore/run-1.log` and `explore/run-2.log`. The first failed in A because the
first correction refused a fixture write while a controller existed; that
failure led to the controller-channel write. The second completed with zero
reports. Two runner trials followed: `qual/trial` was rejected for the
production receive-buffer advisory line before the allowed prefix was added,
with zero reports; `qual/negctl-trial` was rejected for the same intended
report.

## Ordinary and related suites

All ordinary suites below run **with** their existing suppressions where they
have them. They are functional results, not unsuppressed coverage.

| Lane | Build (`build/qa002/build/…`) | Result |
| --- | --- | --- |
| SDK-free development suite (default build, no SDKs) | `dev`: Debug, `GIGE_MEL_TEST_CONTROL_AUTHORITY=ON` | **71/71** (38.3 s) |
| Complete Aravis CTest, Debug, stock Aravis 0.8.36 (`~/sdk/aravis-0.8.36`) | `aravis-debug` | **84/84** (184.2 s), including `aravis_gige_loopback_contract` (92.5 s), `aravis_stream_contract`, `aravis_timestamp_contract`, `aravis_multistream_contract`, `aravis_selected_timing`, `aravis_auxiliary_payload`, `aravis_product_image_fov`, `aravis_mel_embedding`, mono12/16, adapter and register |
| Complete Aravis CTest, GCC ASan/UBSan, stock Aravis | `aravis-asan` | **84/84** (186.7 s), loopback 92.7 s |
| Repeated at the final source `91b2ad5` (after the Clang fix) | `aravis-clang` (Clang Debug, new), `aravis-debug`, `aravis-asan` | **84/84** each |
| Instrumented runner guard (`instrumented_tsan_lane_guard`, run directly) | — | **47/47**: the 40 QA-001-R1 cases unchanged, plus 6 SDK-free loopback-contract cases and 1 compiled-ELF case |
| Existing QA-001 instrumented targets (shared runner changed) | Retained `build/qa001-r1/build/repro-tsan` | `aravis-open-close` 3/3 PASS, `glib-cancel-join` 3/3 PASS, `control-aravis-project-race` 3/3 admitted, executed and **rejected** for the TSan report |
| Documentation (pinned Doxygen 1.14.0, `check_docs` site checks) | `docs` | Generated; 1149 pages and the link checks passed |
| Dependency integrity | — | `vendor_upstream.py --verify`: 120 pinned files; `verify_json.py`; proprietary guard |

The loopback tests ran serially (`ctest -j1`, `RESOURCE_LOCK gige_gvcp_loopback_3956`).
No other process bound UDP 3956 during any loopback run.

**Stock-library native TSan (historical).** QA-001-R1 recorded 11/12 for the
expanded native selection on stock dependencies. Only
`pleora_multistream_contract` failed, on the GLib `eventfd` boundary. That
result is unchanged and is not relabelled by this task. QA-002 changed no
Pleora or production code, so the stock-library lane was not rerun.

### Complete ordinary loopback executable (direct output)

CTest hides the output of passing tests, so the complete default executable
was also run directly. Every run printed
`20 Aravis GigE loopback transport scenarios and 1 socket-audit control case(s) passed`.
That count includes E3, so all 20 transport scenarios ran, not only the 19
selected for the unsuppressed lane.

| Build | PASS lines | Exit | Q1 heartbeat detection |
| --- | ---: | ---: | --- |
| Debug, stock Aravis | 21 (T…R, Q1–Q6, E3, S) | 0 | 801 ms |
| ASan/UBSan, stock Aravis | 21 | 0 | 804 ms |
| TSan, **suppressed** ordinary executable (`tsan_gige_loopback_sdk.cpp` linked), instrumented deps; includes E3 | 21 | 0 (no report under its existing suppressions; not unsuppressed coverage) | 809 ms |

## Preserved scenario behaviour

No assertion was weakened or removed, and no scenario was skipped. Only the
mechanism behind the following calls changed. Their observable contract stayed
the same.

| Scenario | Fixture call changed | Assertions (unchanged) |
| --- | --- | --- |
| A | `write_test_register(v, controller)` | Nonce written into server memory, read back through the client GenICam feature, twice |
| Q1 | `revoke(sim, *device)` | Blocked receiver wakes with the control-loss error (not a timeout) within 500 ms of the actual signal; the error is sticky; retained bytes are unchanged; a successful native read does not heal the latch; explicit reopen after `reset_after_control_loss()` |
| Q2 | `revoke(sim, *device)` | No configuration writes or stream creation after loss; only `AcquisitionStart` in the command log; native stream retired; the source lease outlives every owner and frees exactly once |
| Q3 | `revoke(sim, *device)`, 3 iterations | The actual emission is held in flight; close waits for stream retirement and does not return early; a fresh device does not inherit the latch |
| Q4 | `revoke(sim, *s.inner())` | MEL stream failure and diagnostic; held destinations are byte-identical; releasing a destination does not restart publication; commands are refused |
| Q5 | `revoke(sim, *device)` | A popped frame paused in decode is refused at admission; no delivered frame and no timeout |
| Q6 | `sim.revoke_control(d)` inside `after_native_open` | `open()` returns the control-loss error; exactly one native device, finalized; no stream; the reservation is released (a fresh open succeeds) |
| C2 | `sim.set_fill_pattern(…)` | Same pinned locked API |
| All | observations through `READMEM` | Same values; acquisition start/stop, cancellation, reopen, held-lease lifetime, socket audits and checked `finish()` unchanged |

The actual SDK `control-lost` signal was observed by the test's own
subscriber in Q1–Q6 in every Debug, ASan, suppressed TSan and unsuppressed TSan
run. Q1 detection took 801–812 ms, within one heartbeat period.

## Child-process boundary

E3 is **not** part of the focused unsuppressed campaign. It ran, and passed,
only in the ordinary executables above. Its diagnostic and collector child
processes still receive the embedded suppression list as a file. The ordinary
executable, E3 and its process tree are **not** described as unsuppressed.
Child-process qualification and the migration of the other Aravis
executables remain QA-003 work.

## Hosted CI

| Head | Workflow runs | Result |
| --- | --- | --- |
| `75c8185` | C++ provider (push `49046273320`, pull request `49046297636`); C++ documentation `49046297678` | **Failed (retained):** `build (clang++, dev)` failed while compiling `tests/support/aravis_gv_loopback.cpp`, `error: unused variable 'gvbs_tick_low' [-Werror,-Wunused-const-variable]`. GCC does not warn on this. All other jobs passed. |
| `91b2ad5` | C++ provider (push `49047247307`, pull request `49047251196`); C++ documentation `49047251176` | **All configured checks passed:** g++ dev and release, clang++ dev, ASan, TSan and the documentation build (`deploy`/`verify-live` skip on pull requests) |

The fix derives the low-word offset from the constant, with a `static_assert`;
the value is unchanged. A local Clang Aravis build was added. Campaign C
(C-b) and the ordinary suites were repeated at `91b2ad5`. Commits after
`91b2ad5` change only this record. The final CI state of the pushed head is
recorded in the pull request.

## Remaining coverage limits

- The unsuppressed qualification covers exactly the fixed selection: all
  scenarios except E3, in one process. E3, its child processes and the other
  Aravis executables (`aravis_multistream_contract` and its modes, the
  physical-camera test) still link `tsan_gige_loopback_sdk.cpp` (QA-003).
- The regression control restores the revocation write only. The observation
  reads are covered by the same mechanism and by the source inventory.
- Symbol/DWARF admission cannot prove that every access was instrumented
  (QA-001-R1 limit). The build model is the trusted local CMake/Ninja one.
- Software-simulated transport only. No physical camera, NIC, switch,
  exposure timing or timestamp is qualified. This is not a claim that Aravis
  or GLib is race-free.

## Disposition

- The fixture's conflicting register-memory accesses have a defensible
  ordering. All of them are executed by the simulator's owning thread, and
  controller-only writes use the controller's own channel.
- The existing functional contracts are intact: 84/84 Debug and ASan/UBSan,
  71/71 SDK-free, and 20 + 1 loopback cases including E3 and Q1–Q6.
- The declared focused campaign passed **10/10 without suppressions and with
  zero sanitizer reports**.
- The regression control was detected **10/10** for the intended access and
  rejected by the runner.

Local disposition: **READY_FOR_INDEPENDENT_REVIEW**. Hosted CI status is
recorded in the pull request.
