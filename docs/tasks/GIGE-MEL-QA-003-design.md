# GIGE-MEL-QA-003 — Unsuppressed software Aravis qualification: design

Validation: [GIGE-MEL-QA-003 validation](GIGE-MEL-QA-003-validation.md).
Earlier work: [QA-001](GIGE-MEL-QA-001-design.md) (instrumented GLib/Aravis
lane), [QA-001-R1](GIGE-MEL-QA-001-R1-design.md) (runner admission) and
[QA-002](GIGE-MEL-QA-002-design.md) (loopback fixture register concurrency).

## Visibility gap being closed

After QA-002, every registered software Aravis test still ran with a TSan
suppression source somewhere in its process tree.

- Six executables linked an embedded `__tsan_default_suppressions()`:
  - `tests/support/tsan_uninstrumented_sdk.cpp`: `aravis_embedding_probe`,
    `aravis_stream_contract_tests`, `aravis_mono12_tests` and
    `aravis_timestamp_contract_tests`;
  - `tests/support/tsan_gige_loopback_sdk.cpp`:
    `aravis_gige_loopback_contract_tests` and
    `aravis_multistream_contract_tests`.
- E3 wrote the loopback list to a file and gave it to every child through
  `TSAN_OPTIONS=suppressions=…` (`GIGE_EVIDENCE_TSAN`). That included the
  native diagnostics launched by the Python collector.
- The QA-002 runner target excluded E3. The runner checked only the root
  PID's loader trace and parsed a single flag dump. A clean parent therefore
  said nothing about E3's 11 native children.

QA-003 adds an opt-in configuration and fixed runner contracts. Together they
run the complete software selection, including E3 and every native
descendant, with no suppression active in that scope, and check each native
process individually.

## Coverage matrix

Reconciled at `b7ad566` against `cmake/GigeMelAravis.cmake` and the test
sources. There are **13** registered software Aravis CTest cases over **9**
native executable identities. `aravis_physical_camera` is registered only
with `GIGE_MEL_ARAVIS_HARDWARE_TESTS=ON` and remains out of scope.

| CTest case | Native executable | Mode | Python orchestration | Native children | Functional evidence (runner target) | Exit | Deadline: CTest / runner | Baseline suppression |
| --- | --- | --- | --- | --- | --- | ---: | --- | --- |
| `aravis_adapter` | `aravis_adapter_tests` | none | — | — | 20 ordered `PASS` lines and the summary (`aravis-adapter`) | 0 | 120 / 120 s | none |
| `aravis_register_contract` | `aravis_register_tests` | none | — | — | completion line (`aravis-register-contract`) | 0 | 30 / 30 s | none |
| `aravis_mel_embedding` | `aravis_embedding_probe` | none | — | — | PASS line (`aravis-mel-embedding`) | 0 | 120 / 120 s | embedded uninstrumented-SDK unit |
| `aravis_stream_contract` | `aravis_stream_contract_tests` | none | — | — | 19 ordered `PASS` lines and the summary (`aravis-stream-contract`) | 0 | 120 / 120 s | embedded uninstrumented-SDK unit |
| `aravis_mono12_simulated` | `aravis_mono12_tests` | none | — | — | Mono12 PASS line (`aravis-mono12-simulated`) | 0 | 30 / 30 s | embedded uninstrumented-SDK unit |
| `aravis_mono16_simulated` | `aravis_mono12_tests` | `mono16` | — | — | Mono16 PASS line (`aravis-mono16-simulated`) | 0 | 30 / 30 s | embedded uninstrumented-SDK unit |
| `aravis_timestamp_contract` | `aravis_timestamp_contract_tests` | none | — | — | 18 ordered `PASS` lines and the summary (`aravis-timestamp-contract`) | 0 | 600 / 600 s | embedded uninstrumented-SDK unit |
| `aravis_gige_loopback_contract` | `aravis_gige_loopback_contract_tests` | none (complete selection) | E3 collector, repeated collector and verifier | 11 diagnostics (below) | 21 ordered `PASS` lines, E3 included (`aravis-gige-loopback-full`) | 0 | 600 / 600 s | embedded loopback unit; E3 child file |
| `aravis_multistream_contract` | `aravis_multistream_contract_tests` | default | — | — | completion line (`aravis-multistream-contract`) | 0 | 90 / 90 s | embedded loopback unit |
| `aravis_selected_timing` | `aravis_multistream_contract_tests` | `timing DIR` | compatibility script and timing analyzer | — | completion line and analyzer validation of 3 JSONL (`aravis-selected-timing`) | 0 | 45 / 45 s | embedded loopback unit |
| `aravis_auxiliary_payload` | `aravis_multistream_contract_tests` | `auxiliary` | — | — | completion line (`aravis-auxiliary-payload`) | 0 | 45 / 45 s | embedded loopback unit |
| `aravis_product_image_fov` | `aravis_multistream_contract_tests` | `optics` | — | — | completion line (`aravis-product-image-fov`) | 0 | 45 / 45 s | embedded loopback unit |
| `aravis_diagnostic_help` | `gige_mel_aravis_diagnostic` | `--help` | — | — | usage text (`aravis-diagnostic-help`) | 0 | 120 / 120 s | none |

Separate counts:

- **Registered tests:** 13.
- **Native executable identities:** 9. `aravis_mono12_tests` serves two
  cases and `aravis_multistream_contract_tests` serves four.
- **Loopback internal scenarios:** 20 transport scenarios and 1 socket-audit
  case.
- **E3 invocations per loopback run:** 11 native diagnostics and 3 Python
  tool invocations.
- **Native processes checked per complete matrix execution:** 13 roots plus
  11 E3 diagnostics, 24 in total.

### E3 process inventory (unchanged)

| # | Launched by | Process | Arguments after the program | Exit | Required evidence |
| ---: | --- | --- | --- | ---: | --- |
| 1 | E3 | diagnostic | `--help` | 0 | usage; no discovery |
| 2 | E3 | diagnostic | `--discovery-interface lo --help` | 0 | usage; no discovery |
| 3 | E3 | diagnostic | `--discovery-interface` | 2 | missing-name refusal; no discovery |
| 4 | E3 | diagnostic | `--discovery-interface "" list` | 2 | missing-name refusal; no discovery |
| 5 | E3 | diagnostic | `--discovery-interface lo --discovery-interface lo list` | 2 | repeated-option refusal; no discovery |
| 6 | E3 | diagnostic | `--discovery-interface=lo list` | 2 | malformed-option refusal; no discovery |
| 7 | E3 | diagnostic | `--discovery-interface gige-no-such0 list` | 1 | nonexistent interface; no discovery |
| 8 | E3 | diagnostic | `--discovery-interface lo inspect NOT-Aravis-Fake-GVTest` | 1 | loopback discovery; "no other device or alias was tried" |
| 9 | E3 | Python collector | `collect … --acquire --frames 8` | 0 | `EVIDENCE_COLLECTED_AND_VERIFIED` |
| 9a–c | collector | diagnostic | `inspect`; `capture …/capture.pgm`; `time-probe … 8 …/time-probe.jsonl` | 0 each | identity, 64x48 capture, 8 observed frames, loopback discovery |
| 10 | E3 | Python collector | same as 9, existing output | 1 | `File exists`; **no** diagnostic launched |
| 11 | E3 | Python verifier | `verify --input …/moved` | 0 | offline success; **no** diagnostic launched |

## Build configuration

`GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE` defaults to OFF and exists only with
`BUILD_TESTING`. When it is ON:

- Configuration fails unless `GIGE_MEL_SANITIZERS=thread`, the pkg-config
  Aravis prefix contains `PROVENANCE.txt`, and every resolved Aravis/GLib
  link library lies inside that prefix.
- `gige_mel_aravis_tsan_suppression(target unit)` adds the named suppression
  unit only when the option is OFF. The six affected targets use this helper,
  so no executable definition is duplicated. With the option OFF the sources
  are identical to the baseline.
- `GIGE_EVIDENCE_TSAN`, which supplies E3's child suppression file, is
  defined only when the option is OFF.
- `GIGE_LOOPBACK_UNSUPPRESSED_SOFTWARE` makes the ordinary loopback
  executable accept no arguments, run the complete selection and print
  `QA003_LOOPBACK_COMPLETE 20 transport scenarios (E3 included) and 1 socket-audit case`.

Unchanged:

- The QA-002 option `GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK` and its
  19-scenario `aravis-loopback-fixture` target. The new full target is
  separate.
- `aravis_physical_camera_tests`, which still links
  `tsan_gige_loopback_sdk.cpp`. Both suppression files remain for the
  stock-library configuration.
- The production adapter and its sources.

Additive test-source changes (every assertion preserved):

- `aravis_multistream_contract_tests` prints
  `ARAVIS_MULTISTREAM_COMPLETE <mode>` after a mode passes. It previously
  printed no completion line.
- E3 writes a per-launch log and a launch record (argv, PID, wait status) only
  when the runner sets `GIGE_EVIDENCE_QUALIFICATION_RECORDS`. Both are written
  before any assertion on the outcome. E3 also copies the bundle there before
  any check and before its temporary tree is removed. When the variable is
  unset, E3 behaves as before.
- `scripts/aravis_evidence.py` appends a start and finish record for every
  diagnostic it launches, only when that variable is set. The records hold
  the collector PID, name, argv, PID and exit status. They are written
  outside the bundle, so the bundle schema, artifact hashes and offline
  verification are unchanged.
- `tests/aravis_selected_timing_compatibility.py` moves its assertions into
  `validate(directory)` and adds an exact-three-reports check. The CTest
  entry runs as before.

## Runner contracts

`SOFTWARE_TARGETS` lists the 13 targets and `CTEST_EQUIVALENTS` maps each
CTest case to one of them. Each target binds a fixed executable, mode,
arguments, completion line, ordered path markers and allowed output prefixes.
No caller-selected command, completion string or argument list exists. All
QA-001-R1 admission and launched-process checks are kept.

New fixed contract fields:

- `output_directory`: the runner creates a fresh empty directory and passes
  it as the final argument (selected timing only).
- `post_validation="selected-timing"`: the runner applies the shared analyzer
  validation to that directory and records the result.
- `single_process`: a loader trace other than the root's rejects the run.
- `children="e3"`: the fixed E3 plan below.
- `udp_3956`: an `flock` on `$TMPDIR/gige-mel-gvcp-3956.lock` serializes
  every runner invocation that uses the port. The port must be free before
  execution and again within 5 s after it.

**Marker order (PR #80 finding).** `verify_output` now requires the path
markers in their declared order, with each repeated marker contiguous. The
exact-count, single-final-completion, missing, repeated, extra and
premature-completion checks are unchanged.

**Admission additions.**

- `GIGE_EVIDENCE_QUALIFICATION_RECORDS` and `ARV_DEBUG` are now forbidden
  inherited variables. Only the runner or the fixed test may set them.
- A BUILD_ALWAYS ExternalProject (the Cognex and test profile modules that
  some Aravis tests load) is always dirty in the parent Ninja graph. Only its
  stamp nodes are discounted, and each nested build must report no work.

## Native child qualification

For `children="e3"`:

1. **Before execution**, the build tree's `gige_mel_aravis_diagnostic` is
   admitted with the same checks as the root:
   - identity and SHA-256;
   - instrumentation and an instrumented `main`;
   - a trusted build;
   - no embedded hooks or options.

   It is re-verified unchanged after the run. The interpreter is the trusted
   cache's `_Python3_EXECUTABLE`; the script is the source tree's
   `scripts/aravis_evidence.py`.
2. Every process inherits `LD_DEBUG_OUTPUT` and writes its own `ld.<pid>`.
   E3's launch records and the collector's launch records supply argv, PID
   and exit status. The per-launch logs and the copied bundle supply each
   process's own stdout and stderr.
3. `scan_child_reports` runs before any orchestration result is considered.
   A sanitizer or runtime diagnostic in **any** child output rejects the run.
4. Each of the 11 native invocations is checked individually
   (`native_child`):
   - the program in its own trace is the admitted diagnostic;
   - the PROVENANCE TSan runtime is loaded;
   - every interposable hook is bound to the runtime;
   - there is **exactly one** flag dump, parsed on its own and equal to the
     approved reporting set (`suppressions` empty);
   - all five fingerprinted libraries are loaded from the prefix;
   - the loaded objects pass the hook audit;
   - the exit status is the declared one (1 or 2 only for its refusal case);
   - the required output is present;
   - discovery is absent, or restricted to loopback, as declared.
5. The three Python processes are recorded as orchestration: interpreter and
   script SHA-256, role, exit status and required output, with
   `tsan_instrumented=false`. They are never claimed to be instrumented.
6. The collector records must show exactly `inspect`, `capture` and
   `time-probe`. Each must be launched by the first collector with its fixed
   argv and exit 0. The repeated collector and the verifier must launch none.
7. Every loader trace must belong to a planned PID. A trace from any
   unexamined process rejects the run.

Each run with `--log L` retains `L`, `L.ld.<pid>` and `L.children/`. The
`L.children/` directory holds the traces, launch records, per-launch logs,
collector records, the bundle copy and the run's temporary directory. All of
these are kept on failure too.

## Timeout cleanup

> **Superseded by [QA-003-R1](GIGE-MEL-QA-003-R1-design.md).** Review of
> `a807d1d` found that this cleanup excluded the root from its completion
> check, never escalated the root, and then waited on it without a timeout.
> A root that survived `SIGTERM` left the runner waiting forever. R1 retires
> the root through `Popen` and every member within one bound, rejects
> incomplete retirement, and retains failure evidence. The description
> below is the QA-003 design as originally qualified.

The collector starts each diagnostic in a new session. Killing the root's
process group therefore does not reach it. The runner now:

- runs the root with `PR_SET_CHILD_SUBREAPER`, so orphaned descendants are
  re-parented to the runner;
- sends stdout to a file, so an orphan cannot keep a pipe open;
- after the root exits or times out, terminates only processes that descend
  from the run. Children the runner already had are excluded. Group leaders
  are signalled as groups: `SIGTERM`, a 2 s grace, then `SIGKILL`, with
  reaping bounded at 15 s. Survivors fail the run, and every terminated
  process is recorded;
- points `TMPDIR` at the run's work area, so E3's evidence tree is retained
  and removed even when the root is killed;
- requires UDP 3956 to be free after the run.

**Deadlines.** The inner bounds keep their meaning: the collector's 120 s per
command, E3's 420 s watchdog and the 90 s watchdog of every other scenario.
The full-loopback target uses 600 s, the ordinary CTest bound. A complete run
was measured at about 94 s, and 600 s exceeds every inner bound. The timeout
control uses a fixed 60 s; about 40 s is needed to reach the hanging capture.

## Controls

The race and timeout controls are untracked scratch copies with one change in
`tools/aravis_diagnostic.cpp` `capture()`:

- **Race** (`control-aravis-loopback-child-race`): a two-thread write/write
  race ordered only by relaxed atomics.
- **Hang** (`control-aravis-loopback-child-timeout`): `capture()` ignores
  `SIGTERM`, forks a grandchild in its own process group, and pauses.

Both controls run the complete selection through normal admission.

The guard suite adds SDK-free and compiled-ELF cases for:

- marker ordering and coverage reconciliation;
- per-child flags, suppressions, dependencies and hook bindings;
- missing child evidence;
- wrong child command or mode;
- child reports;
- refusal exit statuses;
- analyzer validation;
- descendant cleanup;
- uninstrumented or suppressed diagnostics.

## Limits

- Trusted local-build model only. Symbol and DWARF admission cannot prove
  that every access was instrumented (QA-001-R1).
- Only Aravis and the GLib family are instrumented. libc, libstdc++,
  libxml2, zlib and other system libraries are not.
- The Python orchestration is not instrumented and is not race-qualified.
- Hosted CI has not adopted this lane. The existing hosted TSan job uses
  stock libraries and the ordinary, suppressed configuration.
- Physical-camera tests are excluded. No physical-camera, timestamp or
  universal SDK race-free claim is made.
