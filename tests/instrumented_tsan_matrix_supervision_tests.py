#!/usr/bin/env python3
"""GIGE-MEL-QA-004-R1 regression tests for the matrix's supervision of one
runner: tree retirement when the outer bound expires, fallback evidence
retention, and failure reporting.

SDK-free and network-free. Every fixture process is a harmless Python
sleeper that records its PID in the test's temporary directory. tearDown
SIGKILLs anything recorded there, so no case leaves a process behind. Each
case also runs under an INDEPENDENT outer watchdog (WATCHDOG seconds): a
thread that SIGKILLs every recorded fixture process and fails the case if
supervision itself never returns. The guard suite
(instrumented_tsan_matrix_tests.py, CTest instrumented_tsan_matrix_guard)
loads these cases.
"""

from __future__ import annotations

import contextlib
import io
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import threading
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import instrumented_tsan_lane as lane  # noqa: E402
import instrumented_tsan_matrix as matrix  # noqa: E402

WATCHDOG = 40.0
BOUND = 8  # outer bound (s) for the hanging fixture

# A runner-like fixture. argv: MARKS KIND
#   hang-own-session   the "runner" starts a "native root" in its OWN session
#                      (setsid; SIGTERM ignored) that starts a sleeping
#                      "diagnostic" in yet another session (SIGTERM ignored),
#                      then the runner itself sleeps past the outer bound.
#   orphan-and-exit    the runner starts the same own-session pair, then exits
#                      0, leaving them running (orphaned, adopted by the matrix).
#   keep-work-area     the runner writes a work area into its TMPDIR, as the
#                      real runner does when a requested copy fails, and exits 1.
#   exit-clean         the runner writes nothing and exits 0.
RUNNER = r"""
import os, signal, subprocess, sys, time
marks, kind = sys.argv[1], sys.argv[2]
role = sys.argv[3] if len(sys.argv) > 3 else "runner"
def mark(name):
    open(os.path.join(marks, name + ".sid"), "w").write(str(os.getsid(0)))
    path = os.path.join(marks, name + ".pid")
    open(path + ".tmp", "w").write(str(os.getpid()))
    os.replace(path + ".tmp", path)
def wait_for(name):
    end = time.monotonic() + 10
    while not os.path.exists(os.path.join(marks, name + ".pid")) and time.monotonic() < end:
        time.sleep(0.01)
if role in ("native-root", "diagnostic"):
    os.setsid()
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    if role == "native-root":
        subprocess.Popen([sys.executable, "-c", sys.argv[4], marks, kind, "diagnostic", sys.argv[4]])
        wait_for("diagnostic")
    mark(role)
    time.sleep(120)
    sys.exit(0)
if kind == "keep-work-area":
    work = os.path.join(os.environ["TMPDIR"], "gige-tsan-lane-kept")
    os.makedirs(os.path.join(work, "traces"))
    open(os.path.join(work, "root-output.txt"), "w").write("PROBE_COMPLETE\n")
    open(os.path.join(work, "traces", "ld.4242"), "w").write("trace\n")
    os.symlink("/etc/hostname", os.path.join(work, "host-link"))
    os.mkfifo(os.path.join(work, "fifo"))
    print("instrumented-dependency TSan lane: evidence kept in " + work, flush=True)
    sys.exit(1)
if kind in ("hang-own-session", "orphan-and-exit"):
    subprocess.Popen([sys.executable, "-c", sys.argv[3], marks, kind, "native-root", sys.argv[3]],
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    wait_for("native-root")
    mark("runner")
    print("RUNNER_READY", flush=True)
    if kind == "orphan-and-exit":
        sys.exit(0)
    time.sleep(120)
sys.exit(0)
"""


class Watchdog:
    """Independent outer bound: after SECONDS, SIGKILL every recorded fixture
    process (so a stuck supervise() returns) and remember that it fired."""

    def __init__(self, marks: Path, seconds: float = WATCHDOG):
        self.marks, self.fired = marks, False
        self.timer = threading.Timer(seconds, self.fire)
        self.timer.daemon = True

    def fire(self):
        self.fired = True
        for mark in self.marks.glob("*.pid"):
            try:
                os.kill(int(mark.read_text()), signal.SIGKILL)
            except (ProcessLookupError, ValueError):
                pass

    def __enter__(self):
        self.timer.start()
        return self

    def __exit__(self, *_):
        self.timer.cancel()


class Fixture(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name).resolve()
        self.marks = self.root / "marks"
        self.marks.mkdir()
        self.saved_grace = lane.CLEANUP_GRACE
        lane.CLEANUP_GRACE = 0.5  # keeps the guard suite fast; retirement logic is unchanged
        # An unrelated sleeper in its own session, started BEFORE supervision:
        # it must never be signalled.
        self.unrelated = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(120)"],
                                          start_new_session=True)

    def tearDown(self):
        lane.CLEANUP_GRACE = self.saved_grace
        for mark in self.marks.glob("*.pid"):
            try:
                os.kill(int(mark.read_text()), signal.SIGKILL)
            except (ProcessLookupError, ValueError):
                pass
        self.unrelated.kill()
        self.unrelated.wait(timeout=10)
        self.temp.cleanup()

    def argv(self, kind: str) -> list[str]:
        return [sys.executable, "-c", RUNNER, str(self.marks), kind, RUNNER]

    def supervise(self, kind: str, bound: float, env: dict | None = None):
        output = self.root / "runner.out"
        with Watchdog(self.marks) as watchdog:
            started = time.monotonic()
            outcome = matrix.supervise(self.argv(kind), env or dict(os.environ), output, bound)
            elapsed = time.monotonic() - started
        self.assertFalse(watchdog.fired, "the independent watchdog had to stop supervision")
        return outcome, elapsed, output.read_text(encoding="utf-8", errors="replace")

    def pid(self, name: str) -> int:
        return int((self.marks / f"{name}.pid").read_text())

    def assertGone(self, pid: int):
        with self.assertRaises(ProcessLookupError, msg=f"{pid} must be terminated AND reaped (no zombie)"):
            os.kill(pid, 0)

    def assertUnrelatedAlive(self):
        self.assertIsNone(self.unrelated.poll(), "an unrelated process was signalled")


class OuterBoundTests(Fixture):
    def test_outer_bound_retires_runner_and_independently_grouped_descendants(self):
        # The bound only has to exceed the fixture's start-up (three Python
        # interpreters, slower on a loaded host); the runner then sleeps 120 s.
        outcome, elapsed, output = self.supervise("hang-own-session", bound=BOUND)
        self.assertIn("RUNNER_READY", output, "the fixture did not start within the bound")
        runner, root, diagnostic = self.pid("runner"), self.pid("native-root"), self.pid("diagnostic")
        # Three separate sessions: killpg() of the runner's group (the
        # QA-004 behaviour) could not reach the native root or the diagnostic.
        sessions = {(self.marks / f"{n}.sid").read_text() for n in ("runner", "native-root", "diagnostic")}
        self.assertEqual(len(sessions), 3)
        self.assertTrue(outcome["timed_out"])
        self.assertIsNone(outcome["returncode"])
        retirement = outcome["retirement"]
        self.assertTrue(retirement["complete"], retirement)
        self.assertEqual(retirement["survivors"], [])
        self.assertEqual(retirement["root"]["reaped_by"], "Popen")
        signalled = {entry["pid"] for entry in retirement["signalled"]}
        self.assertLessEqual({runner, root, diagnostic}, signalled)
        # The runner died first, so its descendants were adopted and reaped here.
        self.assertTrue(set(retirement["reaped_adopted"]) & {root, diagnostic}, retirement)
        for pid in (runner, root, diagnostic):
            self.assertGone(pid)
        self.assertUnrelatedAlive()
        self.assertNotIn(self.unrelated.pid, signalled)
        # Bounded: outer bound + grace + polling, well inside CLEANUP_BOUND.
        self.assertLess(elapsed, BOUND + lane.CLEANUP_BOUND)
        self.assertIn(f"MATRIX: runner exceeded the outer bound of {BOUND} s", output)
        self.assertIn("MATRIX: tree retirement complete", output)

    def test_runner_that_exits_but_leaves_its_tree_running_is_rejected_and_retired(self):
        outcome, _, _ = self.supervise("orphan-and-exit", bound=20)
        self.assertEqual((outcome["returncode"], outcome["timed_out"]), (0, False))
        retirement = outcome["retirement"]
        self.assertTrue(retirement["complete"], retirement)
        for name in ("native-root", "diagnostic"):
            self.assertGone(self.pid(name))
        self.assertUnrelatedAlive()
        result = {"target": "aravis-adapter", "problems": [], "cleanup_complete": True, "retention_complete": True}
        matrix.supervision_problems(result, outcome, {"retained": [], "skipped": [], "errors": [],
                                                      "left_in_place": [], "complete": True})
        self.assertFalse(result["accepted"])
        self.assertFalse(result["cleanup_complete"])
        self.assertRegex("; ".join(result["problems"]), r"runner left \d+ process\(es\) running")

    def test_clean_runner_is_not_signalled(self):
        outcome, _, output = self.supervise("exit-clean", bound=20)
        self.assertEqual((outcome["returncode"], outcome["timed_out"]), (0, False))
        self.assertEqual((outcome["retirement"]["complete"], outcome["retirement"]["signalled"]), (True, []))
        self.assertEqual(output, "")
        self.assertUnrelatedAlive()

    def test_incomplete_retirement_rejects_the_target_explicitly(self):
        outcome = {"returncode": None, "timed_out": True, "bound_seconds": 5,
                   "retirement": {"complete": False, "seconds": 15.0, "bound_seconds": 15.0, "signalled": [],
                                  "survivors": [{"pid": 7, "state": "D", "argv": ["gige_mel_aravis_diagnostic"]}]},
                   "udp_3956_after": ["/proc/net/udp:00000000:0F74"]}
        result = {"target": "aravis-gige-loopback-full", "problems": [], "cleanup_complete": True,
                  "retention_complete": True}
        matrix.supervision_problems(result, outcome, {"retained": [], "skipped": [], "errors": [],
                                                      "left_in_place": [], "complete": True})
        problems = "; ".join(result["problems"])
        self.assertFalse(result["accepted"])
        self.assertIn("outer bound of 5 s", problems)
        self.assertIn("matrix-level process-tree cleanup INCOMPLETE", problems)
        self.assertIn("UDP 3956 still bound", problems)
        self.assertFalse(result["cleanup_complete"])


class OriginalDefectTests(Fixture):
    def test_process_group_kill_alone_leaves_independently_grouped_descendants(self):
        # The QA-004 launch_runner() behaviour, reproduced on the same
        # fixture: killpg() of the runner's group at the outer bound. The
        # native root and the diagnostic survive. This is the defect
        # supervise() corrects.
        with Watchdog(self.marks) as watchdog:
            process = subprocess.Popen(self.argv("hang-own-session"), start_new_session=True,
                                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            ready = self.marks / "runner.pid"
            end = time.monotonic() + BOUND
            while not ready.exists() and time.monotonic() < end:
                time.sleep(0.02)
            self.assertTrue(ready.exists(), "the fixture did not start")
            try:
                process.wait(timeout=0.5)
            except subprocess.TimeoutExpired:
                os.killpg(process.pid, signal.SIGKILL)
                process.wait(timeout=10)
            time.sleep(0.3)
            survivors = [n for n in ("native-root", "diagnostic") if self.alive(self.pid(n))]
        self.assertFalse(watchdog.fired)
        self.assertEqual(survivors, ["native-root", "diagnostic"])

    @staticmethod
    def alive(pid: int) -> bool:
        try:
            state = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0]
        except OSError:
            return False
        return state != "Z"


class FallbackEvidenceTests(Fixture):
    def test_kept_work_area_is_retained_in_the_evidence_and_rejects_the_target(self):
        scratch = self.root / "scratch"
        scratch.mkdir()
        output = self.root / "evidence"
        output.mkdir()
        outcome, _, runner_output = self.supervise("keep-work-area", bound=20, env=dict(os.environ,
                                                                                         TMPDIR=str(scratch)))
        self.assertEqual(outcome["returncode"], 1)
        (scratch / lane.PORT_LOCK.name).write_text("")  # the runner's lock file is not evidence
        fallback = matrix.retain_fallback(scratch, output, "aravis-mel-embedding")
        self.assertTrue(fallback["complete"], fallback)
        kept = output / matrix.FALLBACK_DIR / "aravis-mel-embedding" / "gige-tsan-lane-kept"
        self.assertEqual(fallback["retained"], [f"{matrix.FALLBACK_DIR}/aravis-mel-embedding/gige-tsan-lane-kept"])
        self.assertEqual((kept / "root-output.txt").read_text(), "PROBE_COMPLETE\n")
        self.assertEqual((kept / "traces" / "ld.4242").read_text(), "trace\n")
        # Nothing outside the work area is read: the link and the FIFO are
        # listed, not followed or opened.
        self.assertFalse((kept / "host-link").exists() or (kept / "host-link").is_symlink())
        self.assertFalse((kept / "fifo").exists())
        listing = (output / matrix.FALLBACK_DIR / "aravis-mel-embedding.not-copied.txt").read_text()
        self.assertIn("host-link: symbolic link (not followed)", listing)
        self.assertIn("fifo: special file (not opened)", listing)
        self.assertEqual(list(scratch.iterdir()), [])
        self.assertIn("evidence kept in", runner_output)
        result = {"target": "aravis-mel-embedding", "problems": [], "cleanup_complete": True,
                  "retention_complete": True}
        matrix.supervision_problems(result, outcome, fallback)
        self.assertFalse(result["accepted"])
        self.assertFalse(result["retention_complete"])
        self.assertIn("runner left fallback evidence", "; ".join(result["problems"]))

    def test_unretainable_fallback_evidence_is_left_in_place_and_reported(self):
        scratch, output = self.root / "scratch", self.root / "evidence"
        (scratch / "gige-tsan-lane-x").mkdir(parents=True)
        (scratch / "gige-tsan-lane-x" / "root-output.txt").write_text("x")
        output.mkdir()
        (output / matrix.FALLBACK_DIR).write_text("not a directory")  # the copy cannot be made
        fallback = matrix.retain_fallback(scratch, output, "aravis-adapter")
        self.assertFalse(fallback["complete"])
        self.assertEqual(fallback["left_in_place"], [str(scratch / "gige-tsan-lane-x")])
        self.assertTrue((scratch / "gige-tsan-lane-x" / "root-output.txt").is_file())
        result = {"target": "aravis-adapter", "problems": [], "cleanup_complete": True, "retention_complete": True}
        matrix.supervision_problems(result, {"returncode": 1, "retirement": {"complete": True, "signalled": [],
                                                                             "survivors": [], "seconds": 0}},
                                    fallback)
        self.assertIn("fallback evidence NOT completely retained", "; ".join(result["problems"]))
        self.assertFalse(result["accepted"])


class MatrixDeadlineTests(unittest.TestCase):
    def test_targets_that_cannot_start_before_the_deadline_fail_as_not_run(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            prefix = root / "prefix"
            prefix.mkdir()
            lines = ["tsan runtime: /x/libtsan.so.2"] + [f"{n} {'0' * 64}" for n in lane.LIBRARIES]
            (prefix / "PROVENANCE.txt").write_text("\n".join(lines) + "\n")
            launched = []

            def launch(target, executable, prefix, log, record, env, bound):
                launched.append((target, bound, env.get("TMPDIR")))
                time.sleep(0.05)
                return {"returncode": 1, "timed_out": False, "bound_seconds": bound,
                        "retirement": {"complete": True, "signalled": [], "survivors": [], "seconds": 0}}
            planned = [(t, root / "b" / matrix.CONTRACTS[t].executable) for t in matrix.TARGETS]
            with contextlib.redirect_stdout(io.StringIO()):
                results = matrix.run_matrix(planned, prefix, root / "evidence", {}, launch=launch,
                                            deadline=matrix.MINIMUM_TARGET_SECONDS + 0.1)
            self.assertEqual(len(results), 13)
            self.assertEqual(launched[0][0], matrix.TARGETS[0])
            self.assertLessEqual(launched[0][1], matrix.MINIMUM_TARGET_SECONDS + 1)
            not_run = [r["target"] for r in results if r.get("not_run")]
            self.assertEqual(not_run, list(matrix.TARGETS[len(launched):]))
            self.assertGreater(len(not_run), 0)
            self.assertEqual(matrix.aggregate(results)["verdict"], "FAIL")
            # Each runner had its own dedicated, then removed, temporary directory.
            self.assertEqual(len({t for _, _, t in launched}), len(launched))
            self.assertFalse(any(Path(t).exists() for _, _, t in launched))


if __name__ == "__main__":
    unittest.main()
