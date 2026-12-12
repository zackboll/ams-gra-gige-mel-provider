# GIGE-MEL-QA-001 — Validation

See the [baseline audit, lifecycle trace and decision rules](GIGE-MEL-QA-001-design.md).
No physical camera, detector, production timestamp or optical calibration was
used. All native runs used the in-process Aravis `ArvGvFakeCamera` or the
controlled loopback fixtures, and the controlled eBUS fixture. Raw logs, loader
traces, experimental dependency builds and SDK artifacts are retained outside
Git under `build/qa001/`.

## Environment and identities

Debian 13 x86-64, Linux 6.12.121, glibc 2.41, 32 CPUs (affinity 0–31). GCC
14.2.0-19 with `libtsan.so.2` (SHA-256 `d4d8d0b7…30d4`, build ID
`99ef8859…1624`), and Clang 19.1.7 for the SDK-free Clang lane. Every native TSan
build used Debug, `-fsanitize=thread -fno-omit-frame-pointer`, the same
configuration as FOV-002 (Aravis and Pleora ON, GenTL OFF, control authority
OFF), eBUS Pv 6.5.3.7155 and external GenApi 3.4.1 headers.

| Library | Stock (system / provisioned) SHA-256, build ID | Experimental TSan build SHA-256 |
| --- | --- | --- |
| `libaravis-0.8.so.0.8.36` | `bf5667c7…bda1`, `e30405cd…43f1` (`~/sdk/aravis-0.8.36`, uninstrumented) | `72e53f00…ce6a` (with TSan GLib); `2e98f11c…4088` (Aravis only, stock GLib) |
| `libglib-2.0.so.0.8400.4` | `980ab64e…fd5e1d`, `4b881c2e…ffb4` (Debian `2.84.4-3~deb13u5`) | `51b3aaf5…266f` |
| `libgio-2.0.so.0.8400.4` | `ada55aa7…fd35`, `3ce72665…3567` | `539dae9b…62ab` |
| `libgobject-2.0.so.0.8400.4` | `ea1b3b14…abebe`, `765f13ef…4d00` | `6665bf57…2f30c` |

Sources: the Aravis 0.8.36 release archive `246deaa0…51bf`, which
`provision_aravis.sh` already pins; and the upstream GLib 2.84.4 archive
`8a9ea109…bb90`. That GLib archive is byte-identical to the Debian
`glib2.0_2.84.4.orig.tar.xz` that the stock library was built from. The Debian
patch set does not touch `gcancellable.c`, `gwakeup.c` or `gthread-posix.c`.
Stock-frame offsets were symbolized with the matching Debian debug file for
build ID `4b881c2e…`. The experimental libraries were built by
`scripts/provision_tsan_dependencies.sh` into an isolated prefix with the same
GCC and runtime. They were never installed system-wide or committed. Production
pins are unchanged.

## Exact-source reproduction

Detached worktrees of `abb1e38` (tree `ba1cc9d3…`), `e296280` (tree
`b187b1fb…`) and `c1c7f49` (tree `704309db…`) were configured identically. The
unchanged CTest `pleora_multistream_contract` ran 20 times each, serially, with
`TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1`, and with port 3956
checked free before every run. Every outcome is retained; there was no retry
until success.

| Source | Executions | Failing | Report |
| --- | ---: | ---: | --- |
| `abb1e38` (pre-FOV base) | 20 | **20** | 20 × the FOV-002 report |
| `e296280` (FOV executable source) | 20 | **20** | 19 × the FOV-002 report; 1 × GVCP `poll` report (below) |
| `c1c7f49` (current main) | 20 | **20** | 19 × the FOV-002 report; 1 × GVCP `poll` report |

The FOV-002 report reproduced exactly. It is a `data race` in which the main
thread's `write` (`libtsan+0x5a713`, `libglib+0xb8d09` = `g_wakeup_signal`,
`gwakeup.c:256`) is reached through `unique_ptr<ArvDevice>::reset` in
`close_impl` (`aravis_backend.cpp:398/399`) ← `~AravisDevice` ← `mel_delivery`.
The other access is the earlier `eventfd` (`libtsan+0x526ae`, `libglib+0xb8afa` =
`g_wakeup_new`, `gwakeup.c:147`) on `arv_gv_heartbea`. That thread was created
by `libglib+0x8e818` (`g_system_thread_new`) under `AravisBackend::open`. The
location is "file descriptor N created by" that heartbeat thread, and the summary
is `libglib-2.0.so.0+0xb8d09`. Under halt-on-error the test stops at the first
report, before its completion line (exit 66 directly, CTest status 8). The
current-main expanded 12-test selection also reproduced FOV-002 exactly: 11/12,
failing only `pleora_multistream_contract`, in 159.79 s.

The first report in 2/60 runs was a different SDK-internal one: `poll` inside
`_send_cmd_and_receive_ack` on the heartbeat thread versus a main-thread GVCP
register write, on the `io_data` `GPollFD`. Both sides are inside libaravis
while holding `io_data->mutex` (a `GMutex`). This is the existing GIGE-MEL-011
"`recv`/`poll`" family, not the investigated descriptor report.

Diagnostic `halt_on_error=0:exitcode=66` collection on current main (10 runs,
all **completing** the full functional test, exit 66) found eight reports per
run in two classes, with no project-owned or other access:

- **Descriptor class (36 reports):** `write` versus `eventfd` on a GCancellable
  eventfd. There is one per Aravis device close: four per run, three on some
  runs. These are the four opens in the cross-backend block and the singleton
  and identity paths.
- **GVCP I/O class (44 reports):** GIO `recv` (`libgio+0xab6e3`) or Aravis
  `poll` on the shared GVCP buffer, versus the heartbeat thread, all under
  `io_data->mutex`.

None are GenApi lock-order diagnostics. Pleora is not involved in either class,
and the GenApi exception runner is not used by this CTest. None is a known SDK
buffer-handoff report: no `memcpy`/`g_queue_pop_tail` and no GVSP stream
frames. None is a GVCP timing-budget failure or a sanitizer startup/runtime
failure, and there is no project-owned race (no project frame at the top of
either access).

## Minimal reproduction

The independent sources are in [`tests/repro/aravis_glib_tsan`](../../tests/repro/aravis_glib_tsan/README.md).
They use only public SDK interfaces and contain no project or suppression code.
Each cell below is 20 fresh processes with `halt_on_error=1`, and the actual
loaded libraries were verified from the loader trace on **every** run.

| Reproducer | Stock Aravis + stock GLib | TSan Aravis + stock GLib | TSan Aravis + TSan GLib |
| --- | --- | --- | --- |
| `aravis_gv_close open-close 5` | 20/20 report: **identical** `write +0xb8d09` / `eventfd +0xb8afa` / heartbeat creation frames | 20/20 same report | **20/20 clean, complete** |
| `aravis_gv_close open-io-close 5` | 20/20 same report | 20/20 same report | **20/20 clean, complete** |
| `glib_cancellable_lifetime cancel-join 200` | 20/20 report: worker `close` (`+0xb8d2e`, `g_wakeup_free`) versus main `write` (`+0xb8d09`) on the eventfd | 20/20 same | **20/20 clean, complete** |
| `glib_cancellable_lifetime cancel-before 200` (no cross-thread signal) | 20/20 clean | 20/20 clean | 20/20 clean |

The Aravis reproducer is the smallest program that produces the **same**
conflicting accesses and frames as the original. It also shows `As if
synchronized via sleep`: its fixed 120 ms wait lets TSan observe the sleep,
not a real happens-before edge. The pure-GLib reproducer reaches the same
descriptor and the same signalling `write`. Because no Aravis frame sits
between the threads, TSan pairs the `write` with the worker's later
`g_wakeup_free` `close` instead of the `eventfd` creation. This distinction is
expected; the synchronization at issue is identical. The first GLib harness
used a `GMutex`/`GCond` start handshake, which itself produced unrelated
uninstrumented-futex reports. It was replaced by `std::mutex`/
`std::condition_variable`, and those superseded runs are retained but not
counted. All modes completed in uninstrumented builds (5 runs each).

## Instrumented dependency comparison

The **unchanged** current-main `pleora_multistream_contract` binary (build ID
`baddde90…`) was run with libraries selected only through `LD_LIBRARY_PATH`. Every
run checked the actual loaded paths of all four libraries from `LD_DEBUG=libs`.
There were no suppressions, and `halt_on_error=1` was used throughout.

| Configuration | Purpose | Executions | Result |
| --- | --- | ---: | --- |
| Instrumented project, stock SDK libraries | Original boundary | 20 | **20 fail**: same report, test incomplete |
| Instrumented project and Aravis, stock GLib | Effect of instrumenting the adapter dependency | 20 | **20 fail**: same report, now with symbolized `g_object_unref` and `arv_gv_interface_open_device` frames |
| Instrumented project, Aravis and GLib/GIO/GObject | Missing synchronization visibility | 20 | **20/20 clean, complete, exit 0** |
| Same, `halt_on_error=0` diagnostic | Hidden-warning check | 10 | **0 warnings in all 10**, complete |
| Historical `abb1e38` and `e296280` binaries, instrumented deps | Exact-source confirmation | 20 + 20 | **40/40 clean, complete** |

With instrumented GLib, both the descriptor class and the GVCP `io_data` class
disappear. That matches the design's hypothesis for both: each is ordered by a
`GMutex` that is only visible when GLib itself is instrumented (an instrumented
`g_mutex_lock` performs `__tsan_atomic32_compare_exchange_strong`, confirmed by
disassembly). Instrumenting Aravis alone changes nothing, because the hidden
ordering is in GLib, not Aravis.

Disappearance alone is not the proof. The causal chain is:

1. `g_cancellable_make_pollfd` creates the eventfd while holding the
   cancellable's private `GMutex`.
2. `g_cancellable_cancel` signals it while holding the same mutex, after a
   compare-and-exchange on `cancelled`.
3. `g_cancellable_release_fd` closes it while holding the same mutex.
4. The heartbeat thread exits only after that close, and `g_thread_join` in
   `arv_gv_device_finalize` observes the exit before the cancellable is freed.
5. GLib 2.84 uses its native futex `GMutex` on Linux, which uninstrumented GLib
   hides from TSan.

Every create/signal/close operation is therefore totally ordered, and the
descriptor is never used after the close or after the join. The project's only
role is calling `g_object_unref` on its last device reference after receivers
are retired and the `control-lost` emission has drained. No project code names
or touches the descriptor.

## Root-cause disposition

**Case C — instrumentation boundary.** The report is a missing happens-before
that becomes visible only when GLib is instrumented. It is not a project-owned
race (Case A), not an incorrect descriptor ownership or retirement, and not a
demonstrated GLib or Aravis lifecycle defect (Case B). The source order is
correct, and instrumented GLib observes it. No project correction was
warranted, and no production source, CMake option, preset, suppression or test
registration for native tests was changed.

## Qualification strategy

The supported configuration is unsuppressed:

1. Provision TSan GLib/Aravis with `scripts/provision_tsan_dependencies.sh`.
2. Configure the ordinary TSan build with `PKG_CONFIG_PATH` set to that prefix, so
   the executables carry it in `RUNPATH`.
3. Run each affected test through `scripts/instrumented_tsan_lane.py`.

That runner does the following:

- refuses inherited `LD_PRELOAD`/`LD_AUDIT`/`LD_DEBUG*`/`TSAN_OPTIONS`;
- forces `halt_on_error=1`;
- requires exactly one loaded copy of each library from the prefix, with its
  recorded SHA-256 and TSan instrumentation;
- requires zero sanitizer or runtime diagnostics, exit 0 and a single completion
  marker;
- enforces a timeout.

It never accepts any report, so it is **not** an exception. It also requires
each optional exact path line (`--require-line`) and retains the complete child
output (`--log`). Its fail-closed checks are covered by the SDK-free
`instrumented_tsan_lane_guard` CTest (11 cases at QA-001; 40 after QA-001-R1).

**Correction (QA-001-R1).** The runner described in this section had three
weaknesses. It did not establish that the executable itself was instrumented,
so an uninstrumented executable linked with `-fsanitize=thread` passed. It did
not reject executable-defined `__tsan_default_suppressions` or
`__tsan_default_options`, so an executable with embedded suppressions passed as
"unsuppressed". It also counted the completion marker as a substring. The
independent review's three findings were reproduced and corrected; see the
[R1 validation](GIGE-MEL-QA-001-R1-validation.md#baseline-reproduction). The
QA-001 affected-test and reproducer runs below were made with executables that
contained no embedded hooks, and the corrected runner requalified them; see the
[R1 focused requalification](GIGE-MEL-QA-001-R1-validation.md#focused-requalification).
At the time they were run, however, the old runner did not establish those
properties.

No scoped exception for stock libraries is proposed or activated. Stock-library
native TSan of `pleora_multistream_contract` **still fails** and remains
recorded as failing. `tsan_gige_loopback_sdk.cpp` was not linked into the
combined executable.

## Negative controls

All controls are isolated and test-only. The `pleora_multistream_contract`
variants were built from an untracked scratch copy of the main worktree, and no
tracked file was modified.

| Control | Configuration | Executions | Result |
| --- | --- | ---: | --- |
| Deliberate project-owned race in the affected cross-backend block (scratch copy, environment-gated, immediately after the cross-backend comparison) | Instrumented deps, through the lane runner with `--require-line` | 10 | **10 detected**: one `data race` on the project global, runner exit 1. The same binary without the switch passed 3/3 with the path line observed twice. |
| Same, raw unsuppressed report | Instrumented deps | 1 | Exactly one report, at `pleora_multistream_contract.cpp:584/585`, exit 66 |
| Project write to the SDK-owned GCancellable eventfd outside GLib's lock, unordered with GLib's `close` (`project-fd-conflict`) | Stock / TSan Aravis / **TSan GLib** | 20 / 20 / 20 | **Detected in all 60**. With instrumented GLib the stacks symbolize as `close` ← `g_wakeup_free` ← `g_cancellable_release_fd` versus the project `write`. Through the lane runner: 10/10 rejected. |
| Project-owned race in the GLib reproducer (`project-race`) | Stock / TSan Aravis / TSan GLib | 20 / 20 / 20 | Detected in all 60; runner 10/10 rejected |
| Project-owned race in the Aravis reproducer (`project-race`) | Stock / TSan Aravis / TSan GLib | 20 / 20 / 20 | Detected in all 60; runner 10/10 rejected |
| Stock GLib selected ahead of `RUNPATH` for the unchanged affected binary | Lane runner | 1 | Rejected; the report reappears |
| Instrumented bytes loaded from a different directory (no report) | Lane runner | 1 | Rejected: `loaded from … not the instrumented prefix` |
| Changed library fingerprint | Lane runner | 1 | Rejected: `libgio-2.0.so.0: SHA-256 differs` |
| Incomplete or wrong functional path: other modes of the same executable (`stop-negative`, `auxiliary`) print the same completion line | Lane runner | 2 | Rejected: required path line missing |
| Timeout | Lane runner, 1 s | 1 | Rejected: `timed out after 1 s` |
| Unexpected warning count or stack, abnormal exit, duplicated marker, uninstrumented library, inherited loader/sanitizer variables | SDK-free `instrumented_tsan_lane_guard` | 11 cases | All rejected |

**Why the existing suppression was not reused.** The GLib reproducer was run
with stock libraries and a runtime suppression file. That file is byte-identical
to the patterns linked into the dedicated Aravis executables from
`tsan_gige_loopback_sdk.cpp` (two `race:` and four `called_from_lib:`).

| Mode | Executions | Result |
| --- | ---: | --- |
| `cancel-join` (investigated pattern) | 5 | Exit 0, no report: hidden |
| `project-fd-conflict` (genuine project/SDK descriptor ownership violation) | 5 | **Exit 0, no report: hidden** |
| `project-race` (project only) | 5 | Reported, exit 66 |

Linking that translation unit into the combined executable would therefore
have turned the campaign green while also hiding a meaningful class of
project-versus-SDK defects at the investigated boundary. The instrumented lane
reports all three correctly.

Two runner defects were found during validation and corrected before any
counted run. Superseded logs are retained.

- The first runner required all four libraries even for the GLib-only
  reproducer. It now takes an explicit narrower set, and any extra library that
  is loaded must still be the instrumented one.
- The first version could not distinguish the investigated path from another
  mode with the same completion line. This was demonstrated by the original
  N4 control, which unexpectedly passed. It now requires exact path lines, and
  the 20 affected runs were repeated with that requirement.

Visibility in the lane: project-versus-project races, and project-versus-SDK
conflicts on SDK-owned memory or descriptors in Aravis/GLib/GIO/GObject, are
reported. Outside coverage: races inside or against the remaining
uninstrumented libraries listed below, and every executable that still links
an existing SDK-boundary suppression.

## Remaining coverage limitations

- The instrumented lane covers this project with matching instrumented GLib
  2.84.4 and Aravis 0.8.36 only. libxml2, libffi, pcre2, zlib, libstdc++ and the
  eBUS/GenApi runtimes remain uninstrumented. Pleora/GenApi findings are governed
  by the [existing GenApi exception](../pleora-tsan-exception.md) and the
  [Pleora CHECK investigation](../pleora-native-tsan-investigation.md), and are
  not changed here.
- The experimental libraries are a qualification tool, not a supported runtime
  or deployment configuration. A clean run is not a claim that Aravis or GLib
  are race-free.
- The dedicated Aravis executables still link `tsan_gige_loopback_sdk.cpp` or
  `tsan_uninstrumented_sdk.cpp`. In those, a race involving an SDK-internal libc
  access (including the buffer-handoff boundary) stays invisible even in the
  instrumented lane. The suppressions are unchanged; see the follow-up below.
- Hosted CI does not run native SDK lanes or the instrumented lane.

## Focused and expanded native qualification

The instrumented runs used build `main-tsan-instrumented` of branch source
`c1c7f49`, with tree `704309db…` plus the uncommitted tooling. That source is
identical for every native target, because this change modifies no native
source or registration. Dependencies came from the
`provision_tsan_dependencies.sh` prefix whose hashes are listed above.

| Campaign | Passing | Failing | Notes |
| --- | ---: | ---: | --- |
| Affected `pleora_multistream_contract` through `instrumented_tsan_lane.py` with `--require-line` for the cross-backend path | **20** | 0 | Every run shows the investigated path line twice (identical and mixed), zero reports, exit 0, verified libraries |
| `aravis_gv_close open-close 5` / `open-io-close 5` through the runner | **20 / 20** | 0 / 0 | Instrumented prefix |
| `glib_cancellable_lifetime cancel-join 200` / `cancel-before 200` through the runner | **20 / 20** | 0 / 0 | GLib-only required set |
| Expanded 12-test native selection, instrumented deps, `halt_on_error=1`, three complete campaigns | **12/12 ×3** | 0 | 154.26 s, 153.88 s and 154.13 s. Existing per-executable suppressions are unchanged and still apply to the dedicated Aravis executables. |
| The same, stock deps (current main) | 11 | **1** | `pleora_multistream_contract` (reproduced boundary) |

The expanded selection covers these regressions:

- native Aravis close/control-loss: `aravis_gige_loopback_contract`, including
  active and open control loss;
- multi-stream receiver retirement: `aravis_multistream_contract`;
- multipart retained-lease and cancellation: `aravis_auxiliary_payload` and
  `pleora_auxiliary_payload`;
- Pleora retirement exception contracts: `pleora_retirement_contract`;
- both native FOV cases;
- timestamp observation and analyzer compatibility: `aravis_timestamp_contract`
  and `aravis_selected_timing`;
- corrected GVCP resource retirement: `gvcp_single_owner`.

**Expanded native TSan disposition.** The investigated FOV-002 report is
resolved as an instrumentation boundary. The selection is **12/12 clean,
without a new or extended suppression and without an exception**, only when
run with matching TSan-instrumented GLib and Aravis. With stock libraries it is
still **11/12**. The historical FOV-002 11/12 result stands and is reproduced.
Because the dedicated Aravis executables still link their existing suppression
translation units, this is **not** an unrestricted unsuppressed 12/12. The
affected combined executable, which has no suppression, is fully unsuppressed in
the lane.

## Full regression

Branch source: `c1c7f49` plus this change. Native lanes that share UDP 3956 were
run serially and only after the loopback campaigns finished. GCC sanitizer lanes
used `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`,
`UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` and
`TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1`. The SDK-free lanes and
the combined Debug lane enable `GIGE_MEL_TEST_CONTROL_AUTHORITY`.

| Campaign | Result |
| --- | --- |
| SDK-free GCC Debug, GCC Release, Clang Debug, GCC ASan/UBSan, GCC TSan | **71/71 each**: the 70 baseline tests plus the new SDK-free `instrumented_tsan_lane_guard` |
| Combined GCC Debug: Aravis, Pleora and GenTL | **154/154** (200.10 s): the 153 baseline tests plus `instrumented_tsan_lane_guard` |
| Focused native GCC ASan/UBSan (expanded 12-test selection, stock deps) | **12/12** (147.84 s) |
| Native GCC TSan, expanded selection, **stock** deps, branch source | **11/12** (148.60 s). Only `pleora_multistream_contract` failed, with exactly the investigated report. This is the expected stock-library result and is not relabelled. |
| Native GCC TSan, expanded selection, **instrumented** deps | **12/12 ×3** (above) |
| Pleora-only GCC TSan (Aravis OFF): multistream, retirement, auxiliary payload, product optics | **4/4** (4.85 s) |
| Dependency integrity | 120 pinned MEL files and 2 JSON files. The Aravis 0.8.36 archive, GenApi 3.4.1.1 archive and GenTL header match their pinned SHA-256 values. All 1,464 external eBUS manifest digests match. |
| Documentation | Doxygen 1.14.0/Graphviz site validation passed: 1,149 pages, 50 guides, with only the [existing GenTL warning](../documentation-warnings.md) |
| Traceability and evidence index | 125 declaration dispositions and 13 traceability negative controls; 74 evidence entries and 5 evidence-index negative controls |
| Proprietary content and whitespace | Guard passed with no recognized prohibited material; `git diff --check` clean |
| Installed consumers | SDK-free Release and combined Debug installs. The standalone `capture_one`, `capture_multi` and `capture_mixed` and the separate MEL, Stack and Task consumers built without `PKG_CONFIG_PATH`/`LD_LIBRARY_PATH` and ran successfully. |
| Package isolation | The installed common provider has no Aravis/GLib/GenApi/GenTL/Pleora dependency in either lane, and the Aravis package-isolation verifier passed |

A preliminary SDK-free campaign was started concurrently with the native
loopback campaigns. In it, Clang Debug failed `gvcp_single_owner` at its
simulated-device packet check (`tests/gvcp_control_owner_tests.cpp:99`), with
no sanitizer report. This matches the concurrency sensitivity recorded in
FOV-002. That campaign was stopped and is retained but not counted. The
serialized rerun passed every lane, and no GVCP source, test or budget was
changed.

Profile-module compatibility is unchanged. This change touches no profile
header, loader, discovery symbol or build-identity input, and
`dynamic_profile_module_contract` and `cognex_profile_contract` passed in every
lane above. Matched C++ interfaces and build identities are preserved.

## Recommended follow-up (not authorized or performed here)

An instrumented-dependency probe used a scratch copy with the two Aravis
suppression translation units emptied. It ran with `halt_on_error=0`, and
nothing was committed. Results:

- These passed with **zero** reports: `aravis_multistream_contract`,
  `aravis_auxiliary_payload`, `aravis_product_image_fov`,
  `aravis_timestamp_contract`, `aravis_stream_contract`, `aravis_mel_embedding`
  and `aravis_mono12_simulated`.
- `aravis_gige_loopback_contract` completed all functional scenarios but
  reported **nine** warnings. All are unsynchronized `memcpy` accesses to the
  `ArvFakeCamera` register memory. The `arv_gv_fake_camera` thread does
  `arv_fake_camera_write_memory`/`read_memory`, which take no lock in Aravis
  0.8.36 (`arvfakecamera.c:98-145`). The other side is either another simulator
  access, or the project **test fixture** reading or revoking simulator
  registers directly (`Simulator::acquisition_status`, `control_privilege`,
  `revoke_control`).

This is a genuine data race in the test simulator's register memory, or in the
fixture's direct use of it. It is not in the production adapter path. The GLib
hand-off group is hidden in stock runs by `called_from_lib`. Recommendations
(separate tasks requiring review):

1. Make the instrumented lane the qualification route for the dedicated Aravis
   executables, and retire their `race:`/`called_from_lib:` suppressions where
   the probe is clean.
2. Correct the loopback fixture so it accesses simulator registers only through
   GVCP or with synchronization, then remove that executable's suppressions.
3. Report the unlocked `ArvFakeCamera` memory access upstream if it is
   confirmed independently.
4. Re-examine the GenApi exception after a vendor runtime update; it is out of
   scope here.

## Disposition

**Root-cause classification: Case C — instrumentation boundary.** No project
defect and no SDK defect were established for the investigated report. The
separate fake-camera register race found by the follow-up probe is recorded
above for separate work.

**Local disposition: `READY_FOR_INDEPENDENT_REVIEW — NATIVE_TSAN_SCOPE`.**

- The root cause is established with matched stock-versus-instrumented evidence
  and source-level happens-before reasoning.
- No project defect existed to correct.
- The affected combined test passes unsuppressed under the matching
  instrumented-dependency configuration, with no new suppression or exception.
- Mandatory regressions pass.

This disposition is bounded by the limitations above. It does not claim that
the native SDK is race-free, that stock-library native TSan is clean, or that
the dedicated Aravis executables are unsuppressed. Fresh independent technical
review and hosted CI on the final head remain mandatory merge gates.
PROFILE-001 remains `BLOCKED_SENSOR_INTERFACE_EVIDENCE`.