# GIGE-MEL-QA-003-R1 — Bounded process-tree cleanup: design

Validation: [GIGE-MEL-QA-003-R1 validation](GIGE-MEL-QA-003-R1-validation.md).
Corrects the runner from [QA-003](GIGE-MEL-QA-003-design.md#timeout-cleanup)
before PR #81 merges. The qualified behavior, coverage, dependency checks and
suppression boundaries of QA-003 are unchanged.

## Review finding (P2, blocking)

At reviewed `a807d1d`, `scripts/instrumented_tsan_lane.py` had this defect:

- `reap_tree()` left the root out of its pending/live calculation.
- `terminate_descendants()` therefore returned after `SIGTERM` as soon as
  every *other* member was gone. It did not wait for the root to exit, and
  never reached its `SIGKILL` pass.
- `execute()` then called `process.wait()` with no timeout.

So when the root was the only process to survive `SIGTERM`, the runner waited
forever. That covers a root that ignores `SIGTERM`, or one blocked in a way
`SIGTERM` does not interrupt. When another member also survived, the
`SIGKILL` pass did run over every member, the root included, and that
masked the defect. The advertised bounded execution contract was
incomplete. The reviewed implementation also had these problems:

- The runner's own work area, the only copy of the run's traces, launch
  records and temporary tree, was always removed in `finally`. With `--log`,
  copying ran only on the normal path, so a cleanup error lost the evidence.
- The selected-timing analyzer ran with no deadline.

The validation record shows the defect against the reviewed file before any
corrected result is counted.

## Retirement state machine

`execute()` now always returns an `Execution`: the root status within the
deadline (`None` on timeout), the output, and a retirement outcome.
Retirement is done by `retire_tree(process, preexisting)`:

1. **Membership.** The tree is every live or zombie descendant of the runner
   that is not a pre-existing descendant (nor below one). The runner is a
   child subreaper, so orphans are adopted and stay members. This includes
   the collector's own-session diagnostics. Pre-existing descendants are keyed
   by **PID and start time**, so a recycled PID can neither hide a new member
   nor expose an old process.
2. **Already retired?** If the root has been reaped through `Popen.poll()`
   and no member remains, nothing is signalled.
3. **`SIGTERM`** goes to the live root, through `Popen.send_signal()`, and to
   every live member. Members are signalled individually through a pidfd
   (`os.pidfd_open` + `signal.pidfd_send_signal`), and membership is
   re-verified once the pidfd is held. A recycled PID that now belongs to an
   unrelated process is never signalled. Members that appear later also get
   `SIGTERM`.
4. **Grace** (`CLEANUP_GRACE` = 2 s). The runner polls every 20 ms: the root
   through `Popen.poll()`; adopted zombies by their own PID
   (`waitpid(pid, WNOHANG)`, never `waitpid(-1)`).
5. **`SIGKILL`** goes to the root and every member still alive. It is
   repeated each poll until retirement or the bound.
6. **Bound** (`CLEANUP_BOUND` = 15 s from the first signal, monotonic). The
   outcome is complete only when the root has been reaped by `Popen` **and**
   no member, live or zombie, remains. Otherwise the survivors are listed
   with PID, parent, state and argv. No wait is unbounded: every step is a
   non-blocking poll against one deadline.

**Ownership.** The root is never reaped outside its `Popen` object, so its
status is not lost and `Popen` never reaps an unrelated process. Adopted
members are never reaped by `Popen`.

**Failure.** If `retire_tree()` itself raises, `emergency_retirement()` takes
over:

- It sends `SIGKILL` to the root through `Popen`, and to every member it can
  still find.
- It polls and reaps within `ROOT_REAP_BOUND` (5 s).
- It records the error and every survivor.

An emergency outcome is always incomplete.

**Rejection.** `run()` rejects an incomplete outcome before concluding
anything else, with `process-tree cleanup INCOMPLETE …`, listing the
survivors or the cleanup error. On a timeout, the message also gives the
root's disposition (`terminated (SIGTERM)`, `killed (SIGKILL)`) and the
retirement time. The record's `cleanup` object holds:

- `complete`, the grace and bound, and the duration;
- when the runner escalated to `SIGKILL`;
- the root's PID, disposition, status and `reaped_by: Popen`;
- every signalled process with its argv and signals;
- the adopted and reaped members, and any survivors.

`terminated_descendants` keeps its QA-003 meaning, but now lists the root
first.

**Worst case.** One run therefore finishes within the deadline plus
`CLEANUP_BOUND`, plus the existing 5 s UDP 3956 check. Example: 60 + 15 + 5 s
for the timeout control.

**Unrelated processes are never targeted.** Signalling and reaping never use
process groups, sessions or `waitpid(-1)`. A process that is not a run
member (for example the runner's pre-existing children, another session's
processes, or a recycled PID) is never signalled or reaped.

## Evidence retention

The root's combined output is written directly to `root-output.txt` in the
run's work area, so it exists whatever happens after execution.
`retain()` runs in `run()`'s `finally` on **every** exit path, including a
cleanup error or an unexpected exception:

- With `--log L`, it writes:
  - the root output to `L`;
  - each loader trace to `L.ld.<pid>`;
  - the complete work area to `L.children/`. This covers traces, launch
    records, per-launch logs, collector output and the run's `TMPDIR` tree.
- The work area is removed only when every copy succeeded, for a pass, or
  when nothing was executed (an admission failure).
- Otherwise the work area is **kept** and its path is printed and recorded
  (`retention.work_area = "KEPT …"`). The only copy of failure evidence is
  never deleted.

The JSON record is still written last, with `retention` and `cleanup`.

## Selected-timing analyzer deadline

`tests/aravis_selected_timing_compatibility.py` defines
`ANALYZER_TIMEOUT = 15.0` s and passes it to `subprocess.run(…, timeout=…)`.
`subprocess.run` kills and reaps the analyzer when the deadline expires, and
the analyzer starts no processes of its own. Why 15 s:

- The analyzer reads three small JSONL files: about 0.03 to 0.04 s measured
  on the qualification host.
- The native timing mode takes about 17 to 18 s in the ordinary Debug build.
- So 15 s leaves a wide margin and still keeps the total inside the 45 s
  CTest `TIMEOUT` of `aravis_selected_timing`.

Every existing producer/analyzer assertion is unchanged. A non-JSON analyzer
output now fails the check instead of raising an unrelated exception.
`validate()` optionally fills an `observed` dict with the argv, deadline,
status, duration and outcome (`validated`, `rejected` or `timeout`), on
failure too.

The runner's `post_validate()` now runs the analyzer under the build tree's
recorded interpreter (`_Python3_EXECUTABLE`, CTest's `${Python3_EXECUTABLE}`),
not the runner's own. It records the analyzer as **uninstrumented
orchestration** in `post_validation_orchestration`:

- role and `tsan_instrumented: false`;
- interpreter, compatibility-script and analyzer paths, each with its SHA-256;
- the invocation.

A timeout, a non-zero status or any failed check rejects the qualification
at stage `post-validation`.


## Tests

`tests/instrumented_tsan_lane_cleanup_tests.py` (SDK-free and network-free)
is loaded by the guard suite, which is CTest `instrumented_tsan_lane_guard`.
Its timeout rose from 60 s to 120 s; the suite took about 31 to 34 s locally.

- **Harmless fixture.** Python processes record their PIDs and sleep:
  - a root that exits;
  - a root that ignores `SIGTERM`;
  - such a root with a same-group child, and a `setsid()` grandchild that
    ignores `SIGTERM`;
  - the own-session orphan case.

  `tearDown` removes anything recorded, whatever the result.
- **Root and tree retirement:** escalation of the root with the real 2 s
  grace and 15 s bound; the whole tree with an adopted grandchild; the
  own-session orphan; a root that exits on its own.
- **Unrelated and pre-existing processes:** both are untouched. Exclusion is
  bound to the start time.
- **Survivors and cleanup errors:** a survivor past the bound is reported,
  not waited for. An injected cleanup error still kills and reaps the tree
  and is reported.
- **Evidence retention:** copied, then removed; kept when copying fails or
  without `--log`; removed for a pass.
- **Analyzer:** a 0.5 s deadline expires, so the analyzer is killed, reaped
  and the run rejected. A failed status, non-JSON output and a failed
  assertion are all rejected. The deadline and recorded identities are checked.
- **Compiled ELF**, using the existing TSan probe with new `ignore-term` and
  `stubborn` modes:
  - the root alone ignores `SIGTERM`, which is the exact finding;
  - the root ignores `SIGTERM` and keeps an own-session grandchild;
  - an injected cleanup error rejects the run and retains the output, loader
    traces and work area.

## Scope

Not changed:

- production provider or adapter behavior;
- public interfaces;
- dependency pins;
- suppression lists;
- physical-camera tests;
- the ordinary hosted CI policy;
- the QA-003 contracts, admission, child-plan and output checks.

The only build-system change is the guard test's CTest timeout.
