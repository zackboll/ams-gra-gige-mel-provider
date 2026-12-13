# GIGE-MEL-QA-002 — Aravis loopback fixture register concurrency: design

Validation: [GIGE-MEL-QA-002 validation](GIGE-MEL-QA-002-validation.md).
Parent records: [QA-001 validation](GIGE-MEL-QA-001-validation.md#recommended-follow-up-not-authorized-or-performed-here),
[QA-001-R1 design](GIGE-MEL-QA-001-R1-design.md).

## Scope

QA-001's instrumented-dependency probe reported nine unsuppressed TSan warnings
in `aravis_gige_loopback_contract`. Every one was an unsynchronized access to
the register memory of the pinned Aravis 0.8.36 `ArvFakeCamera`. This task
orders the **test fixture's** accesses to that memory, preserves every
functional loopback scenario, and adds a narrowly scoped unsuppressed
qualification of the corrected fixture.

Changed:

- `tests/support/aravis_gv_loopback.{hpp,cpp}`;
- the call sites in `tests/aravis_gige_loopback_contract.cpp`;
- one opt-in CMake target;
- two fixed runner contracts and their guard tests;
- documentation.

Not changed:

- production adapter code and public interfaces;
- dependency pins and the GenApi exception;
- CI policy;
- the suppression units of the ordinary executables. `tsan_gige_loopback_sdk.cpp`
  is still linked into the ordinary loopback, multistream and physical-camera
  executables. Removing suppressions from the other Aravis executables is
  QA-003.

## Source facts (pinned Aravis 0.8.36)

Sources are under `build/qa001/ext/aravis/aravis-0.8.36/src`, from the release
archive with SHA-256 `246deaa0…51bf`.

| Fact | Location |
| --- | --- |
| `arv_fake_camera_read_memory`/`write_memory` are bare `memcpy` on `priv->memory`, with no lock. | `arvfakecamera.c:98-145` |
| `_get_register` reads the same memory directly. It is used by `get_acquisition_status`, `get_payload`, `is_in_free_running_mode` and `get_stream_address`. | `arvfakecamera.c:179-200, 836-905` |
| `fill_pattern_mutex` protects only the fill callback and its data. Both `set_fill_pattern` and `fill_buffer` take it. | `arvfakecamera.c:726-809` |
| The GenICam XML is loaded by `arv_fake_camera_new_full` before the GV thread exists and is never written afterwards. | `arvfakecamera.c:975-1085` |
| The `ArvGvFakeCamera` thread (`_thread`) receives every GVCP packet, executes it in `_handle_control_packet`, reads CCP and acquisition state every loop, and fills and sends frames. It is the only runtime simulator participant. | `arvgvfakecamera.c:244-470` |
| `READMEM` copies memory into the ack. `WRITEREG`/`WRITEMEM` are applied only with `write_access`, meaning no controller is recorded or the sender is the recorded controller (address and port). Otherwise no ack is sent. | `arvgvfakecamera.c:110-215` |
| Only a `READREG` of CCP refreshes `controller_time`. `READMEM` does not. | `arvgvfakecamera.c:195-196` |
| After each packet: if CCP ≠ 0 and no controller is recorded, the sender becomes the controller. If CCP == 0 and a controller is recorded, the record is dropped. | `arvgvfakecamera.c:224-239` |
| The client heartbeat reads CCP over GVCP under `io_data->mutex`. On zero it emits `control-lost` and clears `is_controller`. | `arvgvdevice.c:442-497` |
| `arv_device_write_register` on an `ArvGvDevice` is a raw `_write_register` under the same `io_data->mutex`. It does not change `is_controller`; `leave_control` does. | `arvgvdevice.c:373-428, 546-560` |
| The QA-001 prefix has no fast heartbeat (`ARAVIS_HAS_FAST_HEARTBEAT 0`), so the heartbeat period is 1 s. | `arvfeatures.h:58`, `arvgvdeviceprivate.h:41-45` |

## Access inventory

"Sim thread" is the `ArvGvFakeCamera` `_thread`. "Fixture" is the test thread
that calls a `Simulator` method.

| Access and callers | Other participants | Existing ordering (baseline) | Correction | Regression evidence |
| --- | --- | --- | --- | --- |
| Constructor identity and endpoint checks (`CurrentIP`, vendor, model, serial, fresh CCP and acquisition = 0) via `arv_fake_camera_read_memory`/`read_register` | Sim thread, already running and writing registers in its loop | **Unordered.** The fixture only reads, but after `g_thread_new`. | GVCP `READMEM` on the fixture socket; the sim thread performs the read | Every scenario constructs a simulator (all 20) |
| `read_register(addr)`: width, height, offsets, exposure, frame period, gain, pixel format, trigger mode, `SCPS0`, `0x0934` | Sim thread (client GVCP writes, streaming reads) | Unordered | `READMEM` (4 bytes) | B, C, D1, Q1, M1/Q4 `configure` |
| `acquisition_status()` (`arv_fake_camera_get_acquisition_status`) | Sim thread (client `AcquisitionStart/Stop` writes, stream-loop reads) | Unordered (QA-001 report 1) | `READMEM 0x124` | C, D1, D2, M1, R, E3, `finish` |
| `control_privilege()` (CCP `0x0A00`) | Sim thread (client `take/leave_control` writes, per-loop reads) | Unordered (reports 2, 4–9) | `READMEM 0x0A00`. This does not refresh `controller_time`, so observation cannot mask a simulator heartbeat timeout. | A, D1, Q1–Q6, E3, `finish` |
| `stream_port()` / `stream_destination()` (`SCP0`/`SCDA0`) | Sim thread (client stream-channel writes; `get_stream_address` reads) | Unordered (report 3) | `READMEM 0x0D00` / `0x0D18` | C, R, E3 |
| `tick_frequency_hz()` (two words) | Sim thread | Unordered | One 8-byte `READMEM` snapshot | E2 |
| `payload_bytes()` (`arv_fake_camera_get_payload`) | Sim thread | Unordered | One `READMEM` snapshot of `0x100..0x12B`; pinned formula applied locally | B |
| `free_running()` (`is_in_free_running_mode`) | Sim thread | Unordered | One `READMEM` snapshot of `0x138..0x303`; pinned predicate applied locally | B |
| `write_test_register()` (`arv_fake_camera_write_register 0x1F0`) while the client in A holds control | Sim thread; the client reads the value through GenICam | Unordered write | Raw `WRITEREG` on the **controller's own** `ArvGvDevice` channel; the sim thread performs the write. Verified by fixture `READMEM`, then read through the client feature. | A |
| `revoke_control()` (`arv_fake_camera_set_control_channel_privilege(…, 0)`) | Sim thread (reads CCP every loop and per packet); client heartbeat (reads it over GVCP) | Unordered write (reports 4–9) | Raw `WRITEREG CCP=0` on the **controller's own** channel, under `io_data->mutex`, ordered with that client's heartbeat. The sim thread performs the write and drops its controller record in the same packet. Fixture `READMEM` verifies zero. | Q1–Q6 |
| `reset_after_control_loss()` (write `0x124 = 0`) after the failed client closed | Sim thread | Unordered write | Fixture `WRITEREG`, accepted because no controller is recorded. Refused before sending if CCP ≠ 0; `READMEM` readback. | Q1–Q5 recovery, then `finish` |
| `finish()` teardown polling of CCP and acquisition | Sim thread; the closing client | Unordered | `READMEM` (bounded 5 s poll, unchanged), then `g_object_unref` joins the thread | Every scenario |
| `discover()` → `arv_gv_fake_camera_is_running` (failure message only) | — | Set in `_constructed` before the fixture gets the object; written again only in `finalize` | Unchanged (immutable while live) | — |
| `genicam_xml_bytes()` / `genicam_xml_sha256()` | Sim thread reads the XML for `READMEM` above `0x10000` | **Immutable** after construction | Unchanged, direct | E2, E3 |
| Fill pattern (`Simulator::camera()` + `arv_fake_camera_set_fill_pattern`) in C2 | Sim thread `fill_buffer` | **Own synchronization** (`fill_pattern_mutex` on both sides) | Same API, now `Simulator::set_fill_pattern`. The raw `camera()` accessor is removed so that no caller can reach register memory directly. | C2 |
| Simulator construction and destruction | Thread creation and join | `pthread_create`/`join` happens-before | Unchanged | Every scenario |
| Simulator-internal register reads and writes | — | Single-thread ownership | — | — |

After the change, no fixture code path reaches `priv->memory` directly, and
`Simulator::camera()` no longer exists. The remaining `ArvFakeCamera*` uses are
the fill pattern (locked) and the XML (immutable).

### Why not a fixture mutex or the simulator API

The other side of every reported pair is `_thread` in `libaravis`, and it takes
no project lock. A mutex acquired only by `Simulator` methods would order the
fixture against itself and leave every reported pair unordered. The pinned
API offers no locked register access, and the Aravis pin is fixed.

## Selected synchronization: route through the owning thread

Every register-memory access becomes a GVCP transaction that the simulator's
own thread executes. Each access is therefore in program order on that thread
with all its other accesses. The fixture touches only its packet bytes, never
the simulator memory. The kernel mediates the datagrams: request bytes are
written before `send` and read by the simulator after `recv`, and the ack
makes the same trip in reverse.

### Fixture GVCP channel (`FixtureGvcp`)

- **Socket.** Each transaction uses its own transient `AF_INET`/`SOCK_DGRAM`
  socket, bound to `127.0.0.1:0` and connected to `127.0.0.1:3956`. RAII
  closes it on every path, including a constructor that fails. It never
  outlives a fixture call or overlaps a socket audit on the same thread, and
  the audits show it is absent.
- **Wire format.** The pinned 8-byte big-endian header (`0x42/0x01`, command,
  size, nonzero id). `READMEM 0x0084` is answered by ack `0x0085` carrying the
  address and data. `WRITEREG 0x0082` is answered by ack `0x0083` with data
  index 1.
- **Bounds.** At most 5 attempts of 500 ms each, 2.5 s per transaction. Only
  an ack with the same id and the exact command, size and length is accepted;
  stale acks from earlier attempts are skipped. The transaction throws with a
  diagnostic on any other ack, on a send or receive error (for example
  `ECONNREFUSED` once the simulator is gone), or when the bound expires.
  Reaching the bound is never treated as success.
- **Packet ids.** A process-wide atomic counter.

### Writes and controller ownership

The simulator accepts a write only from its recorded controller, or from any
sender when no controller is recorded.

- **No controller** (`reset_after_control_loss`). The fixture reads CCP with
  `READMEM` and refuses to send if CCP ≠ 0. Otherwise it sends `WRITEREG` and
  verifies the value with `READMEM`. With no controller recorded, the
  simulator applies the write and acks it. If a controller appeared between
  the check and the write, no ack would arrive and the call would fail. It
  would never pass silently.
- **Controller present** (`revoke_control`, and the TestRegister nonce in A).
  The fixture calls `arv_device_write_register()` on the controller's own
  `ArvGvDevice`, the only connection with write permission. It does not
  assume that a second observer connection can write, because the pinned
  simulator ignores such writes. The SDK serializes this write with that
  client's heartbeat and feature I/O through `io_data->mutex`. The fixture
  then reads the register back over its own socket, which independently
  shows that the command reached the simulator.
- `arv_gv_device_is_controller()` is deliberately not called. It reads
  `io_data->is_controller`, which the heartbeat thread writes without a lock,
  so calling it would add a new fixture-side race.

### Preserved control-loss causality

1. **The simulator's control state changes.** While executing the
   controller's `WRITEREG`, the sim thread writes CCP=0. In the same packet it
   drops the controller record (`arvgvfakecamera.c:233-239`). Before this
   change a direct write left that record stale. Nothing in the scenarios
   depended on the stale record, and the simulator is now internally
   consistent.
2. **The Aravis heartbeat observes the change.** A raw register write does not
   touch the client's `is_controller`, so it stays `TRUE`. Within the 1 s
   heartbeat period, the heartbeat's own `READREG` of CCP returns 0. No
   controller is recorded and that read does not write CCP, so the former
   controller is not re-registered.
3. **Aravis emits its actual `control-lost` signal** (`arvgvdevice.c:486-489`).
   The test's own subscriber (`LossSignal`) observes it.
4. **The production adapter handles it.** The handler registered in
   `aravis_backend.cpp` latches the loss. Every existing assertion follows
   unchanged.

No signal is fabricated, no adapter state is written, and no device is closed
to stand in for the loss.

**Q6, before a healthy open.** `after_native_open` hands the test the native
`ArvDevice*` that the adapter has just opened as controller. This happens
before profile validation and before `DeviceCore` exists. `revoke_control(d)`
writes over exactly that device. It needs no stream, no completed open and no
adapter object, and it runs on the opening thread. That thread holds no lock
that the heartbeat or the simulator needs.

**Lock context of the controller write (Q1–Q5).** The helper `revoke()` uses
the existing `with_native_device_for_testing`. Like the existing
`native_integer` feature reads, it holds the adapter's `core_->mutex` across
one bounded SDK GVCP write. None of the simulator thread, the SDK heartbeat
and the `control-lost` handler (an atomic store) takes that mutex. A receiver
blocked in `receive()` waits without holding it, and Q1 asserts that the
receiver wakes after the signal.

### Remaining SDK-internal reports

With the corrected fixture, no report was observed in the declared campaign
(see the validation record). No report remained wholly inside the SDK, so no
separate SDK qualification limit was recorded for this selection. The
simulator's own memory is still unlocked. After this change only one thread,
the simulator thread, accesses it at run time.

## Unsuppressed qualification target

### Opt-in build option

`GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK` defaults to `OFF` and requires
`GIGE_MEL_SANITIZERS=thread`. When enabled it builds
`aravis_gige_loopback_unsuppressed_tests`:

- from the same `tests/aravis_gige_loopback_contract.cpp` and
  `aravis_gv_loopback.cpp`;
- without `tsan_gige_loopback_sdk.cpp`;
- with `GIGE_LOOPBACK_UNSUPPRESSED_SELECTION=1`.

The target is not registered with CTest.

### Fixed selection

The selection is every scenario except E3. Arguments are refused, so neither
a filter nor a repeat count is possible. The completion line is printed only
after all 20 cases pass:

```text
QA002_LOOPBACK_FIXTURE_COMPLETE 19 transport scenarios (E3 excluded) and 1 socket-audit case
```

### Runner contract `aravis-loopback-fixture`

- Each scenario's `PASS` line must appear exactly once and before the final
  completion line.
- Any other `PASS` line, such as E3's, is rejected.
- Only these other lines are permitted: scenario detail lines (`"  "`), the
  two header lines, and the production GIGE-MEL-019 `GVSP receive buffer`
  advisory, which depends on the host's `net.core.rmem_max`. Sanitizer and
  GLib diagnostics are rejected before the prefix check.
- The CMake cache must have `GIGE_MEL_BUILD_ARAVIS=ON` and
  `GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK=ON`.
- **Deadline: 300 s.** The measured complete selection takes about 87 s; the
  suppressed default run, which includes E3, takes about 93 s. Each scenario
  also keeps its 90 s in-process watchdog. 300 s is about 3.4 times the
  measured selection. It is derived from this target's own runtime, not
  inherited from the 120 s deadline of the short reproducers.
- Every QA-001-R1 admission check applies unchanged:
  - executable and project-unit instrumentation;
  - executable identity before and after execution;
  - loaded-library location, instrumentation and fingerprints;
  - rejection of embedded hooks, suppressions and annotations;
  - the effective runtime flags;
  - exact output;
  - bounded execution.
- No caller-provided commands, filters or completion strings were added.

### Regression control `control-aravis-loopback-direct-revoke`

This is the same contract with `negative_control=True, scratch_source=True`.
It is built from an untracked scratch copy whose only difference is
`revoke_control()`, which restores the original direct
`arv_fake_camera_set_control_channel_privilege()` write. The control must be
admitted, must run, and must be rejected because of a TSan report.

### Child-process boundary (E3)

E3 still writes the embedded suppression list to a file and passes it to the
diagnostic and collector child processes. It still runs in the ordinary,
suppressed, complete functional suite. E3 is **outside** the focused
unsuppressed campaign. Neither the complete executable nor its process tree
is described as unsuppressed. Qualifying the child processes is QA-003 work.

## Remaining limits

- Only the selection above is qualified without suppressions. The ordinary
  loopback, multistream and physical-camera executables still link
  `tsan_gige_loopback_sdk.cpp`.
- A no-controller write is two transactions: the fixture checks CCP, then
  writes. This is safe in the declared use, where no open runs concurrently,
  and it fails closed otherwise.
- The upstream `ArvFakeCamera` still has no locking. That is outside this
  fixture correction; reporting it upstream remains a QA-001 recommendation.
- The transport is simulated. No physical camera, NIC or timestamp is
  qualified.
