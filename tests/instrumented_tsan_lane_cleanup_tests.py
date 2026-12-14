#!/usr/bin/env python3
"""GIGE-MEL-QA-003-R1 regression tests: bounded process-tree retirement,
failure-evidence retention and the bounded selected-timing analyzer.

SDK-free and network-free. Every process is a harmless Python or shell
sleeper that records its PID in the test's temporary directory; tearDown
SIGKILLs anything recorded there, so no test leaves a process behind. Each
case bounds its own wall time through the runner's own monotonic bounds.
The guard suite (instrumented_tsan_lane_tests.py, CTest
instrumented_tsan_lane_guard) loads these cases; run under an independent
outer watchdog with tests/instrumented_tsan_lane_cleanup_tests.py directly.
"""

from pathlib import Path
import os
import subprocess
import sys
import tempfile
import time
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import instrumented_tsan_lane as lane  # noqa: E402

REPOSITORY = Path(__file__).resolve().parents[1]
TIMING = lane.CONTRACTS["aravis-selected-timing"]

# One harmless tree fixture. argv: MARKS KIND [ROLE CODE]
#   exits                  the root exits 0 at once
#   stubborn-root          the root ignores SIGTERM
#   stubborn-root-children the root ignores SIGTERM; its child "mid" (same
#                          group, default SIGTERM) starts "leaf", which calls
#                          setsid() and ignores SIGTERM
#   own-session            as above, but "mid" exits at once, so "leaf" (own
#                          session, ignores SIGTERM) is orphaned and adopted
TREE = r"""
import os, signal, subprocess, sys, time
marks, kind = sys.argv[1], sys.argv[2]
role = sys.argv[3] if len(sys.argv) > 3 else "root"
def mark(name):
    path = os.path.join(marks, name + ".pid")
    open(path + ".tmp", "w").write(str(os.getpid()))
    os.replace(path + ".tmp", path)
def wait_for(name):
    end = time.monotonic() + 10
    while not os.path.exists(os.path.join(marks, name + ".pid")) and time.monotonic() < end:
        time.sleep(0.01)
if role == "leaf":
    os.setsid()
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
    mark("leaf")
    time.sleep(60)
    sys.exit(0)
if role == "mid":
    signal.signal(signal.SIGTERM, signal.SIG_DFL)  # SIG_IGN is inherited across exec
    subprocess.Popen([sys.executable, "-c", sys.argv[4], marks, kind, "leaf"])
    wait_for("leaf")
    mark("mid")
    if kind == "own-session":
        sys.exit(0)
    time.sleep(60)
    sys.exit(0)
if kind != "exits":
    signal.signal(signal.SIGTERM, signal.SIG_IGN)
if kind in ("stubborn-root-children", "own-session"):
    mid = subprocess.Popen([sys.executable, "-c", sys.argv[4], marks, kind, "mid", sys.argv[4]])
    wait_for("mid")
    if kind == "own-session":
        mid.wait()
mark("root")
print("TREE_READY", flush=True)
if kind == "exits":
    sys.exit(0)
time.sleep(60)
"""


class Fixture(unittest.TestCase):
    """A temporary directory, the harmless interpreter as an Admitted root,
    and unconditional removal of every fixture process in tearDown."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.marks = self.root / "marks"
        self.marks.mkdir()
        python = os.path.realpath(sys.executable)
        self.fd = os.open(python, os.O_RDONLY | os.O_CLOEXEC)
        self.admitted = lane.Admitted(python, self.fd, os.fstat(self.fd), "", {})
        self.saved = (lane.CLEANUP_GRACE, lane.CLEANUP_BOUND, lane.retire_tree)
        # A shorter grace keeps the guard suite fast; the first retirement
        # test restores and exercises the runner's real constants.
        lane.CLEANUP_GRACE = 0.5

    def tearDown(self):
        lane.CLEANUP_GRACE, lane.CLEANUP_BOUND, lane.retire_tree = self.saved
        os.close(self.fd)
        for mark in self.marks.glob("*.pid"):
            try:
                os.kill(int(mark.read_text()), 9)
            except (ProcessLookupError, ValueError):
                pass
        self.temp.cleanup()

    def contract(self, kind: str) -> lane.Contract:
        return lane.Contract("tree", Path(self.admitted.path).name, ("-c", TREE, str(self.marks), kind, "root", TREE),
                             "x")

    def execute(self, kind: str, timeout: int = 1):
        started = time.monotonic()
        result = lane.execute(self.admitted, self.contract(kind), dict(os.environ), timeout, (), self.root / "out.txt")
        return result, time.monotonic() - started

    def pid(self, name: str) -> int:
        return int((self.marks / f"{name}.pid").read_text())

    def assertGone(self, pid: int):
        with self.assertRaises(ProcessLookupError, msg=f"{pid} must be terminated AND reaped (no zombie)"):
            os.kill(pid, 0)


class ProcessTreeRetirementTests(Fixture):
    """Bounded retirement of the root (through Popen) and of every member."""

    def test_root_ignoring_sigterm_is_escalated_killed_and_reaped_by_popen(self):
        lane.CLEANUP_GRACE = self.saved[0]   # the runner's real grace and bound
        self.assertEqual((lane.CLEANUP_GRACE, lane.CLEANUP_BOUND), (2.0, 15.0))
        result, seconds = self.execute("stubborn-root")
        cleanup = result.cleanup
        self.assertIsNone(result.returncode)
        self.assertTrue(cleanup["complete"], cleanup)
        self.assertEqual(cleanup["root"], {"pid": result.pid, "disposition": "killed (SIGKILL)", "returncode": -9,
                                           "reaped_by": "Popen"})
        self.assertEqual((cleanup["signalled"][0]["pid"], cleanup["signalled"][0]["signals"]), (result.pid, [15, 9]))
        self.assertGreaterEqual(cleanup["escalated_to_sigkill_at"], lane.CLEANUP_GRACE)
        self.assertLess(seconds, 1 + lane.CLEANUP_BOUND)
        self.assertGone(self.pid("root"))
        self.assertIn("TREE_READY", result.raw)

    def test_root_with_outstanding_descendants_retires_the_whole_tree(self):
        result, _ = self.execute("stubborn-root-children")
        cleanup = result.cleanup
        self.assertTrue(cleanup["complete"], cleanup)
        self.assertEqual(cleanup["root"]["reaped_by"], "Popen")
        signals = {entry["pid"]: entry["signals"] for entry in cleanup["signalled"]}
        self.assertEqual(set(signals), {self.pid("root"), self.pid("mid"), self.pid("leaf")})
        self.assertEqual(signals[self.pid("mid")], [15])          # exits on SIGTERM
        self.assertEqual(signals[self.pid("leaf")][-1], 9)        # ignores it: escalated
        # mid died first, so the leaf was adopted by the runner and reaped there.
        self.assertIn(self.pid("leaf"), cleanup["reaped_adopted"])
        for name in ("root", "mid", "leaf"):
            self.assertGone(self.pid(name))
        self.assertEqual(lane.descendants(os.getpid()), [])

    def test_own_session_orphan_is_adopted_escalated_and_reaped(self):
        # As the collector's diagnostics: the leaf is in its own session,
        # ignores SIGTERM and was orphaned (its parent exited) before cleanup.
        result, _ = self.execute("own-session")
        cleanup, leaf = result.cleanup, self.pid("leaf")
        self.assertTrue(cleanup["complete"], cleanup)
        self.assertIn(leaf, cleanup["adopted"])
        self.assertIn(leaf, cleanup["reaped_adopted"])
        self.assertEqual([e["signals"][-1] for e in cleanup["signalled"] if e["pid"] == leaf], [9])
        self.assertGone(leaf)
        self.assertGone(self.pid("mid"))

    def test_root_that_exits_is_reaped_and_nothing_is_signalled(self):
        result, _ = self.execute("exits", timeout=20)
        self.assertEqual(result.returncode, 0)
        self.assertEqual((result.cleanup["complete"], result.cleanup["signalled"]), (True, []))
        self.assertEqual(result.cleanup["root"]["disposition"], "exited before cleanup")

    def test_unrelated_and_preexisting_processes_are_unaffected(self):
        sleeper = [sys.executable, "-c", "import time; time.sleep(60)"]
        unrelated = subprocess.Popen(sleeper, start_new_session=True)
        own_group = subprocess.Popen(sleeper)     # the runner's pre-existing child, in the runner's group
        try:
            result, _ = self.execute("stubborn-root-children")
            self.assertTrue(result.cleanup["complete"], result.cleanup)
            touched = {e["pid"] for e in result.cleanup["signalled"]} | set(result.cleanup["adopted"])
            self.assertFalse(touched & {unrelated.pid, own_group.pid})
            self.assertIsNone(unrelated.poll(), "cleanup must not affect unrelated processes")
            self.assertIsNone(own_group.poll(), "cleanup must not affect the runner's pre-existing children")
            self.assertEqual(sorted(lane.descendants(os.getpid())), sorted([unrelated.pid, own_group.pid]))
        finally:
            for process in (unrelated, own_group):
                process.kill()
                process.wait(timeout=10)

    def test_preexisting_exclusion_is_bound_to_the_process_start_time(self):
        # Exclusion is by (PID, start time): a stale entry naming a PID with
        # another start time (a recycled PID) does not hide the new process.
        sleeper = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"])
        try:
            start = lane.process_table()[sleeper.pid][3]
            self.assertIn(sleeper.pid, lane.tree_members({sleeper.pid: start - 1}))
            self.assertNotIn(sleeper.pid, lane.tree_members({sleeper.pid: start}))
            self.assertTrue(lane.in_tree(sleeper.pid, {}))
            self.assertFalse(lane.in_tree(sleeper.pid, {sleeper.pid: start}))
            self.assertFalse(lane.in_tree(1, {}), "init is never a member")
            self.assertFalse(lane.signal_member(sleeper.pid, 15, {sleeper.pid: start}))
            self.assertIsNone(sleeper.poll(), "an excluded process is never signalled")
        finally:
            sleeper.kill()
            sleeper.wait(timeout=10)

    def test_survivor_past_the_bound_is_reported_not_waited_for(self):
        # A bound shorter than the grace: the SIGTERM-ignoring root is never
        # escalated, so it survives. execute() must still return within the
        # bound, report the root NOT REAPED, and never block on it.
        lane.CLEANUP_GRACE, lane.CLEANUP_BOUND = 5.0, 0.3
        result, seconds = self.execute("stubborn-root")
        cleanup = result.cleanup
        self.assertFalse(cleanup["complete"])
        self.assertEqual((cleanup["root"]["disposition"], cleanup["root"]["reaped_by"]), ("NOT REAPED", None))
        self.assertTrue(cleanup["survivors"][0]["root"])
        self.assertLess(seconds, 4)
        self.assertRegex(lane.cleanup_failure(cleanup), r"cleanup INCOMPLETE .*1 process\(es\) not retired: root ")
        # The surviving root is still owned by its Popen object; the test
        # removes it and reaps it there.
        result.process.kill()
        self.assertEqual(result.process.wait(timeout=10), -9)

    def test_cleanup_error_still_kills_and_reaps_the_tree_and_is_reported(self):
        def broken(process, exclude):
            raise OSError("injected retirement failure")
        lane.retire_tree = broken
        result, seconds = self.execute("stubborn-root-children")
        cleanup = result.cleanup
        self.assertFalse(cleanup["complete"])
        self.assertEqual(cleanup["error"], "OSError: injected retirement failure")
        self.assertEqual((cleanup["root"]["returncode"], cleanup["root"]["reaped_by"]), (-9, "Popen"))
        self.assertEqual(cleanup["survivors"], [])
        for name in ("root", "mid", "leaf"):
            self.assertGone(self.pid(name))
        self.assertLess(seconds, 1 + lane.ROOT_REAP_BOUND + 2)
        self.assertIn("cleanup raised OSError: injected retirement failure", lane.cleanup_failure(cleanup))



class EvidenceRetentionTests(unittest.TestCase):
    """retain(): the only copy of failure evidence is never deleted."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.work = self.root / "gige-tsan-lane-x"
        for sub in ("traces", "records", "tmp/gige-mel-evidence-1/bundle"):
            (self.work / sub).mkdir(parents=True)
        (self.work / lane.ROOT_OUTPUT).write_text("root output\n")
        (self.work / "traces" / "ld.42").write_text("loader trace\n")
        (self.work / "records" / "e3-launches.jsonl").write_text("{}\n")
        (self.work / "tmp/gige-mel-evidence-1/bundle/capture.stdout.txt").write_text("child output\n")

    def tearDown(self):
        self.temp.cleanup()

    def test_failure_evidence_is_copied_before_the_work_area_is_removed(self):
        log = self.root / "run.log"
        outcome = lane.retain(self.work, log, executed=True, passed=False)
        self.assertEqual((outcome["work_area"], outcome["errors"]), ("removed", []))
        self.assertEqual(log.read_text(), "root output\n")
        self.assertEqual(Path(f"{log}.ld.42").read_text(), "loader trace\n")
        children = Path(f"{log}.children")
        self.assertTrue((children / "records" / "e3-launches.jsonl").is_file())
        self.assertTrue((children / "tmp/gige-mel-evidence-1/bundle/capture.stdout.txt").is_file())
        self.assertFalse(self.work.exists())

    def test_failed_copy_or_no_log_keeps_the_only_copy_in_place(self):
        unwritable = self.root / "missing-directory" / "run.log"
        outcome = lane.retain(self.work, unwritable, executed=True, passed=False)
        self.assertTrue(outcome["work_area"].startswith("KEPT"), outcome)
        self.assertTrue(outcome["errors"])
        self.assertTrue((self.work / "records" / "e3-launches.jsonl").is_file())
        outcome = lane.retain(self.work, None, executed=True, passed=False)
        self.assertTrue(outcome["work_area"].startswith("KEPT"))
        self.assertTrue((self.work / lane.ROOT_OUTPUT).is_file())

    def test_pass_or_unexecuted_run_removes_the_work_area(self):
        outcome = lane.retain(self.work, None, executed=True, passed=True)
        self.assertEqual((outcome["work_area"], outcome["complete"], outcome["requested"]), ("removed", True, False))
        self.assertFalse(self.work.exists())
        self.work.mkdir()
        outcome = lane.retain(self.work, None, executed=False, passed=False)
        self.assertEqual((outcome["work_area"], outcome["complete"]), ("removed", True))
        self.assertFalse(self.work.exists())

    def test_pass_whose_requested_copy_fails_keeps_the_work_area_and_is_incomplete(self):
        # GIGE-MEL-QA-004 (PR #81 review): previously a pass removed the work
        # area even though the requested copy had failed, losing the evidence.
        unwritable = self.root / "missing-directory" / "run.log"
        outcome = lane.retain(self.work, unwritable, executed=True, passed=True)
        self.assertEqual((outcome["requested"], outcome["complete"]), (True, False))
        self.assertTrue(outcome["errors"])
        self.assertTrue(outcome["work_area"].startswith("KEPT"), outcome)
        self.assertTrue((self.work / lane.ROOT_OUTPUT).is_file())
        self.assertTrue((self.work / "traces" / "ld.42").is_file())
        # A successful requested copy of a pass is complete and removes it.
        log = self.root / "run.log"
        outcome = lane.retain(self.work, log, executed=True, passed=True)
        self.assertEqual((outcome["complete"], outcome["work_area"], outcome["errors"]), (True, "removed", []))
        self.assertEqual(log.read_text(), "root output\n")
        self.assertFalse(self.work.exists())



class SelectedTimingAnalyzerTests(unittest.TestCase):
    """The analyzer invocation of the selected-timing post-validation is
    bounded and recorded as uninstrumented orchestration. A harmless shell
    script stands in for the interpreter, so only the failure paths run here;
    the passing path is exercised by every qualified aravis-selected-timing run."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.directory = Path(self.temp.name) / "output"
        self.directory.mkdir()
        for name in ("selected", "zero", "missing"):
            (self.directory / f"{name}.jsonl").write_text('{"record": "session"}\n', encoding="utf-8")

    def tearDown(self):
        self.temp.cleanup()

    def interpreter(self, body: str) -> str:
        path = Path(self.temp.name) / "python"
        path.write_text("#!/bin/sh\n" + body + "\n", encoding="utf-8")
        path.chmod(0o755)
        return str(path)

    def test_analyzer_timeout_rejects_and_the_analyzer_is_killed_and_reaped(self):
        hang = self.interpreter("exec sleep 30")
        observed: dict = {}
        started = time.monotonic()
        with self.assertRaisesRegex(lane.LaneError, r"analyzer exceeded its 0.5 s deadline and was killed"):
            lane.post_validate(TIMING, self.directory, REPOSITORY, hang, observed, timeout=0.5)
        self.assertLess(time.monotonic() - started, 10)
        invocation = observed["invocation"]
        self.assertEqual((invocation["outcome"], invocation["returncode"], invocation["deadline_seconds"]),
                         ("timeout", None, 0.5))
        self.assertEqual((observed["interpreter"]["path"], observed["tsan_instrumented"]), (hang, False))
        self.assertEqual(lane.descendants(os.getpid()), [], "the killed analyzer must be reaped")

    def test_failed_or_malformed_analysis_rejects_and_is_recorded(self):
        for body, reason in (("exit 3", "analyzer failed with status 3"),
                             ("echo not-json", "analyzer output is not JSON"),
                             ("echo '{\"timestamp_qualified\": true, \"sessions\": []}'",
                              "analysis must remain unqualified")):
            observed: dict = {}
            with self.subTest(body=body):
                with self.assertRaisesRegex(lane.LaneError, f"analyzer validation failed: .*{reason}"):
                    lane.post_validate(TIMING, self.directory, REPOSITORY, self.interpreter(body), observed)
                self.assertEqual(observed["invocation"]["outcome"], "rejected")

    def test_documented_deadline_identities_and_build_interpreter(self):
        import importlib.util
        path = REPOSITORY / "tests" / "aravis_selected_timing_compatibility.py"
        spec = importlib.util.spec_from_file_location("compat", path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        self.assertEqual(module.ANALYZER_TIMEOUT, 15.0)
        self.assertLess(module.ANALYZER_TIMEOUT, TIMING.timeout)
        observed: dict = {}
        with self.assertRaises(lane.LaneError):
            lane.post_validate(TIMING, self.directory, REPOSITORY, self.interpreter("exit 1"), observed)
        analyzer = str(REPOSITORY / "scripts" / "aravis_timing_analysis.py")
        self.assertEqual(observed["compatibility_script"], {"path": str(path), "sha256": lane.sha256_path(path)})
        self.assertEqual(observed["script"], {"path": analyzer, "sha256": lane.sha256_path(analyzer)})
        self.assertEqual(observed["invocation"]["argv"][1:3], ["-B", analyzer])
        with tempfile.TemporaryDirectory() as build:
            cache = Path(build) / "CMakeCache.txt"
            cache.write_text(f"_Python3_EXECUTABLE:INTERNAL={sys.executable}\n")
            self.assertEqual(lane.build_python(Path(build)), sys.executable)
            cache.write_text("CMAKE_PROJECT_NAME:STATIC=x\n")
            with self.assertRaisesRegex(lane.LaneError, "records no Python3 interpreter"):
                lane.build_python(Path(build))


if __name__ == "__main__":
    unittest.main()
