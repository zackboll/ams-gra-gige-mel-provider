# GIGE-MEL-PAYLOAD-001-R1 — GVCP thread retirement qualification

## Original failure and source identities

The [PAYLOAD-001 campaign](GIGE-MEL-PAYLOAD-001-validation.md#local-qualification)
finished at **145/146**. On the independently reviewed HEAD
`5b67a47a79eda538800eccab390aeb0d075f7542`, the sole failure was
`tests/gvcp_control_owner_tests.cpp:368`, in `resources_and_exhaustion()`:
`CHECK(entries("/proc/self/task") == threads)`. The same test blob
(`d08193e9cf9671f80e3cbc8c5cec8fbd9dbbb6c5`) is present on the reviewed and
starting base `50fb884dfd0a9ecdbd1268038bea37738958c04f`. Hosted CI passed on
the reviewed HEAD. That is not evidence of a clean combined local campaign.
The final `origin/main` base was unchanged. The PR description records the
exact delivery HEAD, tree and hosted status separately from the tested source.
Related failures were recorded in [GIGE-MEL-049](GIGE-MEL-049-validation.md#local-qualification)
and [GIGE-MEL-PIXEL-002](GIGE-MEL-PIXEL-002-validation.md).

## Reproduction and root cause

Exact-source and diagnostic builds used isolated worktrees, Linux 6.12.121
x86-64, glibc 2.41, and the same GCC 14.2 Debug configuration with Aravis
0.8.36, eBUS 6.5.3.7155 and GenTL enabled, hardware tests off. The standalone
GVCP test links none of those SDKs; its device binds an ephemeral loopback
port and its client refuses port 3956. The GVCP source and test registration
were identical across the two revisions.

| Campaign | Exact base | Reviewed HEAD |
| --- | ---: | ---: |
| Original, uninstrumented complete test, alternating revisions | 29 pass, 1 fail (run 6, original assertion) | 30 pass, 0 fail |
| Complete test with join/TID diagnostics, alternating revisions | 40 pass, 0 fail | 40 pass, 0 fail |
| Diagnostic resource-only repetitions in each process (12 cycles per block, stop at first mismatch) | Two failures, at blocks 83 and 7 | Two failures, at blocks 138 and 2 |

The last campaign ran the preceding scenarios once, then repeated the
original 12-cycle resource block without the request-ID exhaustion tail.
The diagnostic builds recorded worker entry and return, join completion,
shutdown return, fixture destruction and task identities. They preserved the
instantaneous count assertion. At mismatch, they read `/proc` name and state
where available, used a signal-zero `tgkill` observation, and sampled for
convergence without performing any further cleanup. The logs are local build
artifacts under `build/payload-r1/`; no diagnostic instrumentation changed the
experimental owner in the delivered source.

Each mismatch had exactly one extra TID, the UDP fixture worker from iteration
12, not the GVCP heartbeat owner. The FD count was already back at its
baseline (20/20 in all four diagnostic runs). Times below are microseconds
relative to the start of the failing enumeration; the final column is the
first *observed* return to exactly the original TID set, including diagnostic
and polling overhead.

| Revision / block | Main TID | Extra fixture TID | Owner join / shutdown return | Fixture return / join / destruction | Restored by |
| --- | ---: | ---: | ---: | ---: | ---: |
| Base / 83 | 3371551 | 3374790 | −4470 / −4421 | −103 / −71 / −61 | +460 µs |
| Base / 7 | 3381974 | 3382574 | −8814 / −8674 | −148 / −111 / −93 | +600 µs |
| Reviewed / 138 | 3374797 | 3381970 | −4362 / −4326 | −108 / −84 / −71 | +539 µs |
| Reviewed / 2 | 3382581 | 3382920 | −6566 / −6532 | −139 / −108 / −92 | +502 µs |

The named tasks (`gvcp_control_ow`) could still show `R (running)` and accept
signal-zero at observation. That did not mean the thread could still run
fixture code. [glibc's join](https://github.com/bminor/glibc/blob/glibc-2.41/nptl/pthread_join_common.c)
waits for `CLONE_CHILD_CLEARTID`. In Linux 6.12.121,
[`mm_release`](https://github.com/gregkh/linux/blob/v6.12.121/kernel/fork.c)
clears it and wakes the joiner during `exit_mm`, before
[`exit_notify` / `release_task`](https://github.com/gregkh/linux/blob/v6.12.121/kernel/exit.c)
reap the nonleader and unlink it from the task list. Thus kernel exit was still
in progress after completed user-space join and descriptor closure. An
independent `std::thread`/`join()` probe on the same host found 885 visible
post-join TIDs in 50,000 cycles. The longest measured post-join observation
until disappearance was 605 µs. The original failure therefore reproduced
without PAYLOAD-001 and does not require a user-space leak or detach.

### Lifecycle audit

- The controlled `Client` owns one nonblocking UDP socket and no threads.
  The caller or the owner's single scheduler executes the synchronous receive
  poll; cancellation is rechecked at the existing bounded poll quantum.
- `ControlOwner::acquire()` creates one scheduler only after ownership is
  verified, under the operation lock. `shutdown()` fences admission and
  requests cancellation before taking that lock. It requests worker stop,
  notifies the condition variable and joins outside the operation lock, under
  the close lock. Only then does it attempt one bounded release if still
  owned, retire the client socket, and mark `Closed`. `CloseOutcome` describes
  remote authority evidence, not whether local teardown is deferred. The
  destructor uses the same path. Scheduler exceptions fence authority;
  failed claims, lost ACKs, and exceptions do not spawn cleanup helpers or
  permit retry. No scheduler self-shutdown, detach or asynchronous callback
  is used by the controlled owner.
- `Device` has one polling `jthread`; `stop()` requests stop, joins, then
  closes its socket. The one-millisecond poll lets the worker observe stop.
  The destructor calls `stop()`; a polling exception is captured by the
  fixture and still leaves a joinable thread. External concurrent test callers
  are joined explicitly or by scoped `jthread`; the controlled authority
  tests have their own process, synchronous executor and scoped callers.
  There is no background worker shared between CTest cases.

## Correction and negative controls

Only `tests/gvcp_control_owner_tests.cpp` changed in executable source
(`ef2bde2857e6fb3e5970e2a6f3cf108bf8c3e43b`, tree
`d740b49863079f6a6e32d563339910c96b6ad2ff`). No change to owner or fixture
retirement sequencing, production code, CMake registration, protocol budgets,
sanitizer exceptions or PAYLOAD-001 implementation.

Warm up the thread runtime before any owner or fixture, join and exclude the
warm-up TID, then keep the same TID set for the rest of the test. The expected
set is the test thread plus any initialized runtime helper (the GCC TSan
helper started by first thread use was observed separately). Later workers
cannot enter the baseline, and a missing baseline TID cannot cancel out a
surviving replacement. Check the expected set with the known fixture TID
immediately after every owner shutdown, then without it after each scoped
fixture destruction. Also check the boundaries before the 12 cycles and after
exhaustion. FD counts are checked separately and never allowed to converge.

The TID observation uses a 20 ms steady-clock deadline, re-reading only on
mismatch at 100 µs nominal intervals. This is over 30 times the measured
605 µs maximum, allowing host scheduling slack while remaining far below the
existing teardown budgets. It is not a kernel latency guarantee, an extension
to shutdown, or a whole-test retry. A surviving or missing identity fails the
test, with boundary, iteration, elapsed time, FD counts, expected and actual
identities, and unexpected task names and states if still readable. A task
disappearing between enumeration and diagnostic reads is reported as such a
possibility, not treated as proof that it was active.

The first cycle deliberately keeps its actual UDP fixture live past the
observation deadline. The same observation must return precisely the expected
baseline plus the fixture's TID, and the immediate FD count must show its
extra socket. The fixture is scoped so it joins and closes on normal exit or
assertion unwind. After destruction, the ordinary resource assertion requires
the exact baseline. No unexpected TID is permitted to survive permanently.

A separate diagnostic build also called the failing assertion directly with
the live fixture and the *correct* FD expectation (21/21). It exited 1 after
20,113 µs with the unexpected fixture TID 3456916 and `S (sleeping)` in the
diagnostic. This isolates rejection of the surviving thread from rejection of
its extra socket. That deliberately failing build is not part of the final
CTest campaigns.

## Corrected-source qualification

The complete combined Aravis/eBUS/GenTL Debug suite passed **146/146** in one
serial invocation (187.36 s). All five SDK-free suites passed **66/66** each:
GCC Debug and Release, Clang 19.1.7 Debug, GCC ASan/UBSan and GCC TSan.
The suites included `controlled_gvcp_parser`, `controlled_gvcp_loopback`,
`control_authority_contract` and `control_authority_stale_gvcp_ack`.
The combined campaign included the native Aravis GigE loopback, multi-stream
and auxiliary contracts, the controlled Pleora multi-stream and auxiliary
contracts, PR #73 retirement exceptions, and all 60 GenTL tests. The four
focused bounds/Aravis auxiliary/Pleora auxiliary/Pleora retirement cases
also passed in each native ASan/UBSan and TSan build. Port-3956 tests ran
serially across build directories. ASan leak detection and sanitizer halt on
error were enabled; no new suppression or hardware test was enabled.

The first focused repeat batch ran concurrently on a busy host. The passes
before stop, and the actual failures, were:

| Lane | Pass / fail | Failure (corrected test source line) |
| --- | ---: | --- |
| SDK-free GCC Debug | 3 / 1 | `write_memory` success assertion (192) |
| Combined GCC Debug | 1 / 1 | `write_memory` success assertion (192) |
| GCC Release | 20 / 0 | None |
| Clang Debug | 6 / 1 | `write_memory` success assertion (192) |
| ASan/UBSan | 1 / 1 | Expected transmitted write cancellation (330) |
| TSan | 1 / 1 | Expected negative device ACK (272) |

These were not thread/FD observations or reported sanitizer findings. They
occurred before the resource block. No control timing or protocol policy was
modified in response.

In a separate diagnostic run with eight processes pinned to one CPU, GCC
Debug passed 4/4 on each source. ASan/UBSan passed 1/4 on the base and 0/4 on the
correction. Both reproduced a transmitted write timing out before the test
could deliver cancellation: the caller observed `timeout` after 60.6 ms on
base and 56.4 ms on the correction, against the existing 50 ms command
budget. The other ASan diagnostic failures were one base `ControlLost`
assertion and the `busy == 12` assertion once on base and three times on the
correction. The oversubscribed TSan probe was inconclusive: one base run
reached the original task-count failure; seven runs hit the diagnostic
process timeout without an assertion or report. This probe did not identify
the exact write-memory or negative-ACK causes in the initial batch. Those
failures remain recorded; the probe is not part of qualification. Final
focused repeats use one runner and a four-CPU affinity set, without changing
deadlines or retrying any failed test within a campaign.

| Final serial `gvcp_single_owner` repeats | Passed / executed |
| --- | ---: |
| SDK-free GCC Debug | 50/50 |
| Combined Aravis/eBUS/GenTL GCC Debug | 50/50 |
| GCC Release | 20/20 |
| Clang Debug | 20/20 |
| GCC ASan/UBSan | 20/20 |
| GCC TSan | 20/20 |

Each lane used `ctest -j1 -R '^gvcp_single_owner$' --repeat until-fail:N`
with the count shown above (`taskset -c 10-13` on this host). The complete
suites used serial CTest with no test filter or repeat option.

Fresh SDK-free Release and combined Debug installs passed capture_one,
capture_multi, capture_mixed and the MEL, Stack and Task consumers. The Aravis
package isolation verifier passed, and both installed providers had no
optional SDK dependencies. A separately built exact-base module was rejected
with `unsupported profile interface revision`; an independent current rebuild
loaded successfully. Verified 120 pinned upstream files, both JSON files,
Aravis and GenApi archives, the GenTL header, and 1,464 eBUS SDK files.
The documentation site validated with Doxygen 1.14.0 and the existing
[GenTL warning](../documentation-warnings.md). Traceability checked 125
declaration dispositions and 13 negative controls; the qualification index
checked 67 entries and five negative controls. Proprietary-content and Git
whitespace checks passed.

## Remaining limits

The evidence concerns joined threads on this Linux host and the controlled
GVCP fixture, not physical control ownership, cross-session ACK fencing, or
hard-real-time limits. PAYLOAD-001 remains controlled Aravis loopback and
attached eBUS memory only; no physical detector, production timestamp or
production Pleora fixed-plan qualification follows.

Final local disposition: **`READY_FOR_INDEPENDENT_REVIEW`**. Fresh independent
review of the corrected source and hosted CI on the delivered HEAD remain
mandatory merge gates. The reviewed HEAD's earlier review is not approval
of this correction.