# GIGE-MEL-QA-001 — Native SDK ThreadSanitizer qualification design

## Baseline audit (before any corrective change)

Fetched `origin/main`: `c1c7f4949356fcd775493657d441cbe6fc1381aa`, tree
`704309db67dbbca6180589fe0a71a97a4b6991a9` (PRs #73, #74, #76, #77 and #78
merged). Branch `qualification/gige-mel-qa-001-native-tsan` was created from it.
No source, CMake, preset, suppression or test-registration change was made
before this audit was completed.

The finding under investigation is from
[GIGE-MEL-FOV-002](GIGE-MEL-FOV-002-validation.md#local-qualification). The
expanded native TSan campaign passed 11/12 tests. In the combined
`pleora_multistream_contract`, GLib `eventfd` on the Aravis heartbeat thread was
reported against GLib `write` during Aravis device close on the main thread. It
reproduced on the pre-FOV base `abb1e3888103abda3e983ce47026ba268e38cdbd`.
The affected executable source was
`e296280697480fefb176282acc38ab996d471822`.

### Actual sanitizer configuration of the relevant executables

Established from the configured current-main GCC TSan build's CTest JSON
(`ctest --show-only=json-v1`), embedded `__tsan_default_suppressions` strings,
symbol tables, `readelf -d` and the actual glibc `LD_DEBUG=libs` initialization
trace. This is not inferred from comments or target names.

| CTest | Executable (arguments) | Linked TSan suppressions | CTest environment / lock |
| --- | --- | --- | --- |
| `aravis_timestamp_contract` | `aravis_timestamp_contract_tests` | `race:g_queue_pop_tail`, `race:arv_buffer_set_n_parts` (`tsan_uninstrumented_sdk.cpp`) | none / none |
| `aravis_gige_loopback_contract` | `aravis_gige_loopback_contract_tests` | two `race:` plus `called_from_lib:` for `libaravis-0.8.so.0`, `libgio-2.0.so.0`, `libglib-2.0.so.0`, `libgobject-2.0.so.0` (`tsan_gige_loopback_sdk.cpp`) | none / `gige_gvcp_loopback_3956` |
| `aravis_multistream_contract`, `aravis_selected_timing`, `aravis_auxiliary_payload`, `aravis_product_image_fov` | `aravis_multistream_contract_tests` (none, via Python, `auxiliary`, `optics`) | same as loopback (`tsan_gige_loopback_sdk.cpp`) | none / `gige_gvcp_loopback_3956` |
| `pleora_multistream_contract` | `pleora_multistream_contract` (none) | **none** — no `__tsan_default_suppressions` symbol | Pleora `LD_LIBRARY_PATH`, `GENICAM_*` / `gige_gvcp_loopback_3956` |
| `pleora_retirement_contract`, `pleora_auxiliary_payload`, `pleora_product_image_fov` | same executable (`exceptions`, `auxiliary`, `optics`) | none | Pleora environment / no lock |
| `pleora_sdk_contract` | `pleora_tsan_exception.py` → `pleora_contract_tests` | runtime suppression file with only `deadlock:log4cpp_GenICam::Category::addAppender`, applied by the runner after its unsuppressed exact audit | Pleora environment |
| `native_payload_bounds`, `gvcp_single_owner` | SDK-free executables | none | none |

When `GIGE_MEL_BUILD_ARAVIS=ON`, `GigeMelPleora.cmake` compiles
`pleora_multistream_contract` with `-DGIGE_MEL_CROSS_BACKEND=1` and links
`gige_mel_aravis`. The build has these compile definitions, and the binary
contains the Aravis adapter symbols. Only the default argument (no mode)
executes the cross-backend block in `mel_delivery(identical, true)`. It also
requires `virtual_time && !optics`, so the three other CTests that share this
executable never run Aravis. The Pleora runtime directories are listed before
the Aravis prefix, but no Pleora directory contains GLib. The loader trace
confirms that the stock run loads `/home/zboll/sdk/aravis-0.8.36/lib` Aravis
and the system `/usr/lib/x86_64-linux-gnu` GLib.

The GenApi `deadlock:` exception is confined to `pleora_sdk_contract`. Its
`--suppression-file` argument appears in no other CTest command, and the file
is not linked into any executable.

### Reporting blind spots of the existing mechanisms

- **`race:<function>`** suppresses the **whole report** when the function is in
  any frame of either stack, including reports in which project code is one
  side. It is not unrestricted coverage of the Aravis buffer-handoff boundary.
- **`called_from_lib:<library>`** makes TSan ignore the memory accesses **and
  the synchronization** of every intercepted libc call made from inside the named
  uninstrumented libraries, for the whole process. Any race whose one side is
  such an SDK-internal libc access is invisible. That includes the SDK writing
  a buffer that the project reads, and a project/SDK conflict on an SDK-owned
  descriptor (shown by `project-fd-conflict` in the validation record). Executables linking
  `tsan_gige_loopback_sdk.cpp` therefore never had GLib descriptor-lifetime
  coverage, so the FOV-002 report could not appear in them.
- **The vendor exception runner** (`pleora_tsan_exception.py`) accepts one
  exact GenApi lock cycle and executable. It provides no race coverage of
  GenApi/log4cpp lock usage involving `addAppender`.

None of these executables provides unrestricted SDK race coverage. The
combined `pleora_multistream_contract` is the only executable that runs this
Aravis GigE lifecycle with **no** Aravis suppression. That explains why the
report appeared only when it was added to the expanded selection.

## Native close lifecycle (source-traced)

Pinned sources: Aravis 0.8.36 release archive
(`246deaa0…51bf`, commit `97ff5e33…f342`). The GLib source is the Debian
`glib2.0 2.84.4-3~deb13u5` source package. Its orig tarball SHA-256
`8a9ea109…bb90` is identical to the upstream GNOME `glib-2.84.4.tar.xz`
checksum. No Debian patch touches `gcancellable.c`, `gwakeup.c` or
`gthread-posix.c`.

1. `AravisBackend::open` → `open_native` → `arv_interface_open_device`. The
   `ArvGvDevice` constructor (`arvgvdevice.c:2051-2059`) allocates
   `heartbeat_data`, creates `g_cancellable_new()`, and starts
   `g_thread_new("arv_gv_heartbeat")`. The project connects `control-lost`
   immediately afterwards.
2. The heartbeat thread calls `g_cancellable_make_pollfd()` (`:453`). Under the
   cancellable's private `GMutex`, the first reference allocates `GWakeup` through
   `g_wakeup_new()` → **`eventfd(0, EFD_CLOEXEC|EFD_NONBLOCK)`**
   (`gwakeup.c:147`; the reported frame `libglib+0xb8afa` was resolved with the
   matching Debian debug file, build ID `4b881c2e…`). It then polls that
   descriptor with a 50 ms (Debug) timeout until it is cancelled.
3. `close_impl()` takes the device lock. It retires the active receivers
   (cancel, `AcquisitionStop`, wait for in-flight pops, stream finalization)
   and disconnects `control-lost`. It releases the lock, then
   `drain_loss_emission()` waits for closure release and the GSignal emission
   reference. `retired.reset()` drops the **last** reference on the main thread.
4. `arv_gv_device_finalize` (`:2093-2111`) runs `g_cancellable_cancel()`. Under the
   same `GMutex`, it observes `priv->wakeup` and calls `g_wakeup_signal()` →
   **`write(eventfd)`** (`gwakeup.c:256`, `libglib+0xb8d09`). This is the
   reported main-thread access. The finalizer then runs `g_thread_join()`.
5. The heartbeat thread wakes and sees the cancellation. It calls
   `g_cancellable_release_fd()`, which takes the `GMutex`, sees that the last
   reference is gone, and calls `g_wakeup_free()` → **`close(eventfd)`**. The
   thread then exits. The join returns, and `g_clear_object(cancellable)` runs.
   Device finalization continues (`leave_control`, sockets). After that the
   project releases the identity reservation.

Descriptor lifetime: GLib creates the eventfd on the heartbeat thread, and only
GLib signals and closes it. Every create, signal and close in this sequence
happens while the cancellable's `GMutex` is held. The close also happens before
the thread exit that `g_thread_join` observes. Project code never names, polls,
writes or closes this descriptor. Its only role is to call `g_object_unref` on
the last device reference, which is the documented way to finalize an
`ArvDevice`.

## Sanitizer mechanism

GCC 14.2.0 `libsanitizer` (`tsan_fd.cpp`, `tsan_interceptors_posix.cpp` and
`sanitizer_common_interceptors.inc` at `releases/gcc-14.2.0`) shows the
following:

- The `eventfd` interceptor calls `FdEventCreate` → `init()`. That records a
  **write** to the 8-byte per-descriptor shadow word with
  `MemoryRangeImitateWrite`, so creation races with later uses are caught.
- The `write` interceptor calls `FdAccess`/`FdRelease`, which **read** the same
  shadow word. Hence the report shows a `Read of size 8 … write` against a
  `Previous write … eventfd`, at "file descriptor 10".
- The ordering is provided by GLib's `GMutex`. On Linux, GLib 2.84 uses its
  native futex mutex (`USE_NATIVE_MUTEX`, `gthread-posix.c:79/962`): an inline
  atomic compare-exchange plus `futex`. That is not a `pthread_mutex_*` call, so
  TSan cannot observe the release/acquire edge in uninstrumented GLib.
  `pthread_create` itself is intercepted, but the eventfd is created after the
  thread starts. No interceptor-visible edge orders it with the main thread's
  `write`.

The hypothesis, to be tested below, is a **missing happens-before visible only
in an uninstrumented library**. Project-owned access, incorrect descriptor
retirement and a GLib lifecycle defect remain open alternatives until tested.

## Investigation plan

1. Run the unchanged combined executable from exact-source worktrees of all three
   identities. Use identical GCC 14.2 Debug TSan builds, the same SDKs and
   `halt_on_error=1`. Make 20 serialized runs each, with no retry-until-pass. Then
   collect diagnostic `halt_on_error=0` reports to classify everything else.
2. Use the independent standalone reproducers under `tests/repro/aravis_glib_tsan`.
   They use only public interfaces and contain no project, MEL, Pleora or
   suppression code:
   - `aravis_gv_close`: loopback `ArvGvFakeCamera`, `arv_open_device`, last
     `g_object_unref`;
   - `glib_cancellable_lifetime`: the same `make_pollfd` / poll / `cancel` /
     `release_fd` / join ordering in pure GLib/GIO.
3. Run the same binaries with no rebuild under three dependency configurations,
   selected only by `LD_LIBRARY_PATH`. Verify the actual loaded libraries from the
   loader trace on **every** run:
   - stock GLib and stock Aravis;
   - TSan-instrumented Aravis with stock GLib;
   - TSan-instrumented Aravis plus the matching TSan-instrumented
     GLib/GIO/GObject.

   Experimental libraries are built from the provenance above with the same GCC
   14.2 and the same `libtsan.so.2` runtime. They go in an isolated prefix under
   `build/` and are never installed, committed or distributed.
4. Use negative controls that must remain visible in the qualifying
   configuration: a project-owned race, and a project write to the SDK-owned
   descriptor without GLib's lock.

## Decision rules

- **Case A — project-owned race.** Use it if a project access participates, or if
  the project closes, retains or uses the device/descriptor out of order. Correct
  it without suppression.
- **Case C — instrumentation boundary.** Use it only if all of the following
  hold:
  - the report persists with stock GLib whatever Aravis instrumentation is used;
  - it disappears when GLib is instrumented, with unchanged functional results;
  - the lifetime reasoning above identifies the hidden synchronization;
  - meaningful negative controls remain reported in that configuration.
- **Case B — GLib/Aravis defect.** Use it if instrumented GLib still reports the
  descriptor conflict, or if the source ordering is wrong.
- Otherwise, retain `BLOCKED_NATIVE_TSAN_ROOT_CAUSE`.

## Qualification strategy and constraints

Prefer a supported unsuppressed configuration that observes the
synchronization: the matching instrumented GLib/Aravis prefix. A scoped
exception for stock libraries is out of scope for this change. A design may be
proposed, but nothing is activated without explicit independent review and user
authorization. `tsan_gige_loopback_sdk.cpp` is **not** linked into the combined
executable. No new global suppression, CMake/CTest change or production source
change is planned unless a project defect is demonstrated. Existing Pleora
receiver lifetimes, single acquisition owner, Aravis destination restoration,
exception-safe cleanup, shared payload ownership, FOV, timestamps and offline
validation are out of the change surface.

## Post-investigation design decisions

The evidence (see the [validation](GIGE-MEL-QA-001-validation.md)) satisfied the
Case C rule. The resulting tracked changes are test and qualification tooling
only:

- `tests/repro/aravis_glib_tsan/`: standalone reproducers. They are never
  registered in CTest.
- `scripts/provision_tsan_dependencies.sh`: an opt-in, SHA-256-verified build of
  TSan GLib 2.84.4 and Aravis 0.8.36 into a caller-chosen prefix. The
  uninstrumented `provision_aravis.sh` and all pins are unchanged.
- `scripts/instrumented_tsan_lane.py`: a fail-closed runner for one unchanged
  test command. It accepts **no** sanitizer report. It requires loader-proven
  instrumented libraries with recorded fingerprints, exit 0, the completion
  marker, and optional exact path lines. That last check is needed because
  `pleora_multistream_contract` prints the same completion line in every mode.
  The cross-backend comparison is proven only by the line
  `Shared profile topology and MEL identities match Aravis wire discovery`.
- `tests/instrumented_tsan_lane_tests.py`, registered as the SDK-free
  `instrumented_tsan_lane_guard`, provides negative controls for the runner.

**Superseded by [GIGE-MEL-QA-001-R1](GIGE-MEL-QA-001-R1-design.md).** The
independent review found that the runner described above did not establish
the executable's own instrumentation, did not reject embedded
`__tsan_default_suppressions`/`__tsan_default_options`, and matched the
completion marker as a substring. All three were reproduced with compiled ELF
controls. The corrected runner admits the actual executable before execution
and verifies the launched process's effective TSan configuration. It qualifies
only named targets with exact line-level functional evidence.

No native CTest registration, suppression translation unit, suppression file,
preset, CI workflow or production source is changed. The stock-library native
TSan result for `pleora_multistream_contract` remains a failure.