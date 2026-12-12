# GIGE-MEL-QA-001-R1 — Instrumented TSan runner admission design

## Scope

This corrective revision addresses the independent review of PR #79 at
`e4c3b577f6e407fdc794af7b59f27d5c16dcb9b3` (tree `8de9f1d3…`, base
`c1c7f4949356fcd775493657d441cbe6fc1381aa`). The review's disposition was
**CORRECTIVE_ACTION_REQUIRED**, with three findings against
`scripts/instrumented_tsan_lane.py`:

- **P2:** executable instrumentation was not established.
- **P2:** embedded suppression and reporting options were not checked.
- **P3:** the completion marker was matched as a substring.

The accepted QA-001 conclusions are not reopened: Case C, the GCancellable
descriptor-lifetime analysis, the stock-versus-instrumented comparison, the
reproducers and controls, the opt-in strategy, and no new suppressions.

Only the runner, its SDK-free guard and the documentation change. This revision
does not modify:

- production source;
- suppression units or files;
- the GenApi runner;
- dependency pins;
- CI policy;
- profile interfaces or build identities.

The simulated-camera register-memory race remains reserved for GIGE-MEL-QA-002.

## Original admission failures

The reviewed runner was copied byte-for-byte; its SHA-256 `733129436c24…` is
identical to `git show e4c3b57:scripts/instrumented_tsan_lane.py`. It was then
run against real compiled ELF executables. These were CMake builds of the
tracked reproducer sources against the instrumented prefix, varied only by one
linked hook object or by the sanitizer setting. The
[validation record](GIGE-MEL-QA-001-R1-validation.md#baseline-reproduction)
has the details. The original runner reported **PASS** for each of these:

- An instrumented executable with an embedded `__tsan_default_suppressions`,
  including the deliberate project-race mode, where the race was hidden.
- Executables with an embedded `__tsan_default_options`
  (`report_bugs=0:exitcode=0`) or an embedded `__tsan::OnReport` callback,
  running the race.
- A fully stripped executable.
- A `/bin/sh -c "exec …"` wrapper around the suppressed executable.
- The combined executable in `optics` mode. That mode skips the cross-backend
  path but prints the same completion line.
- An `N=2000` run that satisfied the `N=200` marker as a substring.

The uninstrumented executable was rejected only incidentally. The runner had
established nothing; the TSan runtime crashed (`SEGV`) when instrumented GLib
called into it before initialization. That crash is not a safeguard.

## Qualification-target binding

The caller no longer supplies the marker, path lines, library set or command.
`--target` selects a fixed `Contract`, and `--executable` names the native
executable itself. Each contract binds:

- the executable basename and exact argument vector;
- the exact completion line and the exact path-marker counts;
- the other permitted output lines;
- the required instrumented libraries;
- the trusted build project and its sanitizer cache variable;
- any runner-set environment;
- whether the target is a deliberate race control.

| Target | Executable | Arguments | Required functional evidence | Required libraries |
| --- | --- | --- | --- | --- |
| `combined-cross-backend` | `pleora_multistream_contract` | none (default invocation) | `Shared profile topology and MEL identities match Aravis wire discovery` exactly **2** times, then the completion line as the final line | Aravis and the GLib family |
| `aravis-open-close`, `aravis-open-io-close` | `aravis_gv_close` | `<mode> 5` | exact `REPRO_COMPLETE aravis_gv_close <mode> 5` | Aravis and the GLib family |
| `glib-cancel-join`, `glib-cancel-before` | `glib_cancellable_lifetime` | `<mode> 200` | exact `REPRO_COMPLETE glib_cancellable_lifetime <mode> 200` | GLib family only; Aravis is not required but is checked if loaded |
| `control-combined-project-race` | scratch-built `pleora_multistream_contract` | none; the runner sets `QA001_NEGATIVE_CONTROL=1` | as for the combined target | as for the combined target |
| `control-glib-project-fd-conflict`, `control-glib-project-race`, `control-aravis-project-race` | reproducers | `<mode> 200` or `<mode> 5` | as for the reproducers | as for the reproducers |

The count of two comes from `tests/pleora_multistream_contract.cpp`. The
default branch of `main` calls `mel_delivery(identical, true)`,
`mel_delivery(mixed, true)` and `mel_delivery(identical, false)`. The marker is
printed only when `virtual_time && !optics`, so it appears once for the identical
comparison and once for the mixed one. The 20 retained QA-001 child logs contain
it exactly 40 times. The `optics`, `stop-negative` and `auxiliary` modes print
the same completion line without it.

A control target never reports PASS. If it completes without a report, it fails
at stage `control-undetected`.

## Executable admission

The executable is opened once (`O_RDONLY|O_CLOEXEC`). The following evidence is
retained in the JSON record (`--record`).

### Identity

The record holds:

- the resolved path;
- the ELF magic and type (`EXEC`/`DYN` with a program interpreter, x86-64);
- the build ID and the `NEEDED` list;
- the SHA-256 of the opened file.

The runner refuses:

- a non-ELF file, such as a shell or interpreter wrapper;
- a basename other than the contract's.

`--expect-sha256` can pin the fingerprint externally.

### Executable-level instrumentation (`readelf`, `nm`, `objdump`)

All of the following must hold:

- `libtsan.so.2` is `NEEDED`.
- A static symbol table exists, and the executable references `__tsan_init`,
  `__tsan_func_entry`, `__tsan_func_exit` and `__tsan_read*`/`__tsan_write*`.
- `main` itself calls `__tsan_func_entry`.
- DWARF exists. Every compile unit whose source is under the build's
  `CMAKE_HOME_DIRECTORY` has a producer containing `-fsanitize=thread` and no
  `-fno-sanitize` or ignore list.
- The number of GCC TSan module constructors (`_sub_I_00099_0`) is at least the
  number of those units.
- A `GNU AS` unit is accepted only if its address range is exactly a TSan module
  constructor. This happens for `src/provider/test_hooks.cpp` without test
  seams, whose only code is that constructor.

Linking libtsan alone (`-fsanitize=thread` at link time only) is rejected. So is
an uninstrumented executable that loads instrumented libraries.

### Trusted build configuration

`CMakeCache.txt` must be next to the executable, and all of the following must
hold:

- `CMAKE_PROJECT_NAME` and `CMAKE_HOME_DIRECTORY` are as expected: this
  repository for the combined target and `tests/repro/aravis_glib_tsan` for the
  reproducers. Only the combined race control may come from a scratch provider
  copy.
- `GIGE_MEL_SANITIZERS` or `REPRO_SANITIZERS` is `thread`. The combined target
  also requires Aravis and Pleora to be ON.
- Every `CMAKE_*_FLAGS`, `*_LINKER_FLAGS` and `*_STANDARD_LIBRARIES` entry is
  empty, so no extra hook object can be linked in through the cache.
- The generator is Ninja.
- The GLib and Aravis libraries found by pkg-config come from the instrumented
  prefix.
- `ninja -n -d explain <target>` shows the executable is up to date.

### No embedded configuration

The executable must not define any of the following:

- `__tsan_default_suppressions`;
- `__tsan_default_options`. The approved set is empty.
- any interposable runtime hook: `__tsan_on_report`,
  `__tsan::OnReport`, `__tsan::OnFinalize`, `__tsan::OnInitialize`, the
  symbolizer hooks, `__sanitizer_on_print` or `__sanitizer_report_error_summary`;
- any other `__tsan_*` or `__sanitizer_*` symbol.

It must also not reference a race-ignoring annotation, such as
`AnnotateBenignRace*`, `AnnotateIgnore{Reads,Writes,Sync}*` or
`__tsan_ignore_thread_*`.

An undefined reference (`U`) is not treated as a definition. A missing symbol
table is a failure, not evidence of absence.

### Identity through execution

The child is executed from `/proc/self/fd/<fd>`, the inspected inode, not from a
new path lookup. `(dev, inode, size, mtime, ctime)` and the SHA-256 are checked
again after inspection, immediately before launch and after exit. The loader's
`initialize program` line must name the admitted path.

Under the trusted local-build model, these checks catch two cases. A file
replaced at the same path is a different inode. A file modified in place changes
its digest or timestamps.

## Runtime configuration of the launched process

The runner sets these variables:

- `TSAN_OPTIONS=halt_on_error=1:second_deadlock_stack=1:help=1`;
- `LD_DEBUG=libs,bindings`, `LD_BIND_NOW=1` and a private `LD_DEBUG_OUTPUT`.
  Only `ld.<pid>` of the launched process is read.
- `LD_LIBRARY_PATH`, with the prefix prepended so that objects without
  `RUNPATH` also resolve inside it. Before this, instrumented GIO's `libgmodule`
  resolved to the stock system copy. Now the prefix copy is loaded and
  fingerprinted.

### Effective flags

With `help=1`, the pinned runtime prints its effective flag values after it has
applied `__tsan_default_options` and the environment. The runner requires:

- `report_bugs=true`, `exitcode=66` and `halt_on_error=true`;
- an empty `suppressions` and `print_suppressions=false`;
- `ignore_noninstrumented_modules=false`, `ignore_interceptors_accesses=false`
  and `enable_annotations=true`;
- every `report_*` flag true and `detect_deadlocks=true`;
- default `log_path`, `log_to_syslog` and `external_symbolizer_path`;
- an empty `include` and `include_if_exists`;
- `abort_on_error=false` and `force_seq_cst_atomics=false`.

A missing or incomplete flag dump means the reporting configuration was not
established, and qualification fails.

### Hook bindings

Some of the hooks listed above are both exported by the runtime and reached
through its own dynamic relocations. For GCC 14 `libtsan.so.2.0.0`, all ten
are. For each of them, the `LD_BIND_NOW` trace must show the lookup resolving to
the runtime itself:

- If a binding is missing, the configuration was not established, and
  qualification fails.
- If a hook binds to any other object, the configuration is embedded, and
  qualification fails.

The two `__tsan_default_*` hooks are mandatory.

### Runtime identity

Exactly one `libtsan` must be initialized, and it must be the runtime recorded
in `PROVENANCE.txt` (`tsan runtime:`). Its resolved path and SHA-256 are
recorded: `/usr/lib/x86_64-linux-gnu/libtsan.so.2.0.0`, `d4d8d0b7…`.

### Loaded objects

Every initialized object except the runtime is audited with `nm -D`; the
combined test has 68 such objects. A missing `.dynsym` is a failure. Each object
gets the same no-hook and no race-ignoring-annotation check as the executable.

Project shared objects (`libgige_mel*`, or anything inside the build tree) must
come from the admitted build tree. They also get the DWARF instrumentation check;
`libgige_mel_provider.so.0` has 20 instrumented units.

### Dependencies (preserved and extended)

- Every initialized Aravis or GLib-family library must be exactly one copy from
  the prefix, must match its `PROVENANCE.txt` SHA-256, and must be
  instrumented. The family is `glib`, `gio`, `gobject`, `gmodule`, `gthread`
  and `girepository`.
- The GLib reproducers require only the GLib family.
- A family library that is loaded but has no fingerprint is a failure.

### Inherited environment

The runner refuses the existing QA-001 set: `LD_PRELOAD`, `LD_AUDIT`,
`LD_DEBUG*` and `TSAN_OPTIONS`.

It also now refuses:

- `LD_BIND_NOW`, `LD_PROFILE` and `GLIBC_TUNABLES`;
- `TSAN_SYMBOLIZER_PATH` and `SANCOV_OPTIONS`;
- `ASAN_OPTIONS`, `UBSAN_OPTIONS` and `LSAN_OPTIONS`;
- `QA001_NEGATIVE_CONTROL`. Only the control contract sets it.

The pinned runtime reads three environment inputs of its own: `TSAN_OPTIONS`,
`TSAN_SYMBOLIZER_PATH` and `SANCOV_OPTIONS`. Option `include` files are covered
by the flag check.

## Exact functional completion

The checks run in this order:

1. There must be no sanitizer or runtime diagnostic. The pattern also matches
   `==pid==` runtime errors and GLib `CRITICAL` or `-WARNING **` messages.
2. The exit status must be 0. A signal or a timeout is a failure.
3. Exactly one line must be *equal to* the completion string. A line that only
   contains it is reported as a substring failure.
4. Each path marker must appear as an exact line, with its exact count, and every
   occurrence must come before the completion line.
5. The completion line must be the last non-empty line.
6. Every other line must be either an exact marker or one of the contract's
   permitted prefixes.

The runtime's flag dump is removed before these checks.

The contract sets the deadline (120 s); `--timeout` can only lower it. On a
timeout, the child's process group is killed. For both successful and failed
runs, the runner writes the complete child output, the launched process's loader
trace (`<log>.ld.<pid>`) and the JSON record.

## Remaining instrumentation limitations

- **Symbol and DWARF inspection cannot prove complete instrumentation.** It
  shows that each project unit was *compiled* with `-fsanitize=thread`, that
  the TSan entry points are referenced, and that `main` is instrumented. It
  cannot show that every memory access was instrumented. For example,
  `no_sanitize` attributes, inline assembly and code without debug information
  are not covered.
- The trusted local-build model assumes that the build tree and its
  `CMakeCache.txt` came from the stated configuration. The runner checks
  consistency, not provenance against a deliberate forger.
- Uninstrumented third-party code remains outside detection: libxml2, libffi,
  pcre2, zlib, libstdc++, eBUS and GenApi.
- The dedicated Aravis executables still link their existing suppression units.
  They cannot be admitted as lane targets, so the expanded
  instrumented-dependency 12/12 is still **not** unrestricted unsuppressed
  coverage.
- Hook detection covers ELF symbol interposition of the listed hooks in objects
  initialized during the run.
