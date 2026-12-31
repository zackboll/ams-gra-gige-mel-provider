#!/usr/bin/env python3
"""Negative controls for the instrumented-dependency TSan lane runner.

SDK-free. Parser and guard tests use synthetic inputs; the admission tests
compile real ELF executables with the host g++/libtsan (QA-001-R1), including a
suppressed executable that completes and prints the correct completion line.
"""

from dataclasses import replace
from pathlib import Path
import hashlib
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import instrumented_tsan_lane as lane
# GIGE-MEL-QA-003-R1 retirement, retention and analyzer-bound cases run as
# part of this guard suite (CTest instrumented_tsan_lane_guard).
from instrumented_tsan_lane_cleanup_tests import (  # noqa: E402,F401
    EvidenceRetentionTests, ProcessTreeRetirementTests, SelectedTimingAnalyzerTests)

MARKER = lane.COMPLETION_COMBINED
PATH = lane.CROSS_BACKEND
COMBINED = lane.CONTRACTS["combined-cross-backend"]
GLIB = lane.CONTRACTS["glib-cancel-join"]
RACE = """==================
WARNING: ThreadSanitizer: data race (pid=1)
  Read of size 8 at 0x72b000000140 by main thread:
    #0 write sanitizer_common_interceptors.inc:1091 (libtsan.so.2+0x5a713)
SUMMARY: ThreadSanitizer: data race (/x/libglib-2.0.so.0+0xb8d09)
==================
"""
CONTROLLED = ("controlled reversed batch, retirement and rejoin: select1 select0\n"
              "controlled failed preparation/command: select1\n")
GOOD = f"{CONTROLLED}{PATH}\n{PATH}\n{MARKER}\n"

PROBE = r"""
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <unistd.h>
long racy = 0;
std::atomic<int> stage{0};
// Deterministic race: the peer writes and stays alive; relaxed atomics order
// the two writes in time but create no happens-before edge for TSan.
void race() {
    std::thread peer([] {
        racy = 1;
        stage.store(1, std::memory_order_relaxed);
        while (stage.load(std::memory_order_relaxed) != 2) std::this_thread::yield();
    });
    while (stage.load(std::memory_order_relaxed) != 1) std::this_thread::yield();
    racy = 2;
    stage.store(2, std::memory_order_relaxed);
    peer.join();
}
// QA-003 timeout control: an own-session grandchild that ignores SIGTERM,
// records its PID, and outlives the hanging parent.
void spawn(const char* mark) {
    if (fork() == 0) {
        setsid();
        signal(SIGTERM, SIG_IGN);
        if (FILE* f = std::fopen(mark, "w")) { std::fprintf(f, "%d", static_cast<int>(getpid())); std::fclose(f); }
        for (;;) pause();
    }
    for (;;) pause();
}
// QA-003-R1: the ROOT itself ignores SIGTERM (and keeps an own-session
// grandchild), so retirement must escalate on the root as well.
void stubborn(const char* mark) {
    signal(SIGTERM, SIG_IGN);
    spawn(mark);
}
// QA-003-R1 finding, exact shape: the root ignores SIGTERM and no other
// member survives it. The reviewed runner then waited on the root unbounded.
void ignore_term() {
    signal(SIGTERM, SIG_IGN);
    for (;;) pause();
}
int main(int argc, char** argv) {
    if (argc == 3 && std::strcmp(argv[1], "spawn") == 0) spawn(argv[2]);
    if (argc == 3 && std::strcmp(argv[1], "stubborn") == 0) stubborn(argv[2]);
    if (argc == 2 && std::strcmp(argv[1], "ignore-term") == 0) ignore_term();
    const char* mode = argc == 2 ? argv[1] : "";
    if (std::strcmp(mode, "race") == 0) race();
    if (std::strcmp(mode, "sleep") == 0) std::this_thread::sleep_for(std::chrono::seconds(20));
    if (std::strcmp(mode, "abort") == 0) { std::printf("PROBE_PATH\n"); std::fflush(stdout); std::abort(); }
    if (std::strcmp(mode, "other") != 0) std::printf("PROBE_PATH\n");
    std::printf("PROBE_COMPLETE\n");
    return 0;
}
"""
HOOK_SOURCES = {
    "suppressed": 'extern "C" const char* __tsan_default_suppressions() { return "race:racy\\n"; }',
    "options": 'extern "C" const char* __tsan_default_options() { return "report_bugs=0:exitcode=0"; }',
    "onreport": "namespace __tsan { struct ReportDesc; bool OnReport(const ReportDesc*, bool) { return true; } }",
    "ignore": 'extern "C" void AnnotateIgnoreReadsBegin(const char*, int);\n'
              'static int x = (AnnotateIgnoreReadsBegin("", 0), 0);',
}
PROBE_CONTRACT = lane.Contract("probe", "lane_probe", (), "PROBE_COMPLETE", (("PROBE_PATH", 1),), libraries=(),
                               project="lane_probe", sanitizer_variable="PROBE_SANITIZERS", timeout=60)


def tsan_runtime() -> str:
    found = subprocess.run(["g++", "-print-file-name=libtsan.so.2"], capture_output=True, text=True, check=False)
    return os.path.realpath(found.stdout.strip()) if found.returncode == 0 else ""


class Prefix:
    """A fake dependency prefix whose PROVENANCE names synthetic library bytes."""

    def __init__(self, root: Path, runtime: str = "/usr/lib/x86_64-linux-gnu/libtsan.so.2"):
        self.root = root
        (root / "lib").mkdir(parents=True)
        lines = ["EXPERIMENTAL", f"tsan runtime: {runtime}"]
        for name in lane.LIBRARIES:
            data = f"instrumented {name}".encode()
            (root / "lib" / name).write_bytes(data)
            lines.append(f"{name} {hashlib.sha256(data).hexdigest()}")
        (root / "PROVENANCE.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")

    def trace(self, overrides=None):
        overrides = overrides or {}
        lines = []
        for name in lane.LIBRARIES:
            for path in overrides.get(name, [str(self.root / "lib" / name)]):
                lines.append(f"     42:\tcalling init: {path}")
        return "\n".join(lines) + "\n"


def always(_path):
    return True


def flag_dump(**changes) -> str:
    flags = dict(lane.EXPECTED_FLAGS, **{f"filler_{i}": "0" for i in range(100)})
    flags.update(changes)
    body = "".join(f"\t{k}\n\t\t- description. (Current Value: {v})\n" for k, v in flags.items())
    return "Available flags for ThreadSanitizer:\n" + body


class OutputContractTests(unittest.TestCase):
    """Exact-line functional completion for named targets (SDK-free)."""

    def test_clean_complete_default_run_passes(self):
        lane.verify_output(0, GOOD, COMBINED)
        lane.verify_output(0, "REPRO_COMPLETE glib_cancellable_lifetime cancel-join 200\n", GLIB)

    def test_any_sanitizer_report_fails_including_the_investigated_one(self):
        for text in (RACE + GOOD, GOOD + "ThreadSanitizer: CHECK failed: x\n", GOOD + "x.cpp:1: runtime error: x\n",
                     "==12==ERROR: ThreadSanitizer: SEGV\n" + GOOD, GOOD + "(x:1): GLib-CRITICAL **: y\n"):
            with self.assertRaisesRegex(lane.LaneError, "diagnostic"):
                lane.verify_output(0, text, COMBINED)

    def test_abnormal_exit_fails(self):
        for code, reason in ((1, "exited"), (66, "exited"), (-6, "abnormally"), (None, "abnormally")):
            with self.assertRaisesRegex(lane.LaneError, reason):
                lane.verify_output(code, GOOD, COMBINED)

    def test_substring_only_completion_fails(self):
        for text in (f"{PATH}\n{PATH}\nNOT {MARKER} (partial)\n", f"{PATH}\n{PATH}\n{MARKER} \n",
                     f"{PATH}\n{PATH}\n{MARKER}{MARKER}\n"):
            with self.assertRaisesRegex(lane.LaneError, "substring"):
                lane.verify_output(0, text, COMBINED)
        # The original runner's D1 case: the N=200 marker inside an N=2000 line.
        with self.assertRaisesRegex(lane.LaneError, "substring"):
            lane.verify_output(0, "REPRO_COMPLETE glib_cancellable_lifetime cancel-join 2000\n", GLIB)

    def test_missing_or_repeated_completion_fails(self):
        with self.assertRaisesRegex(lane.LaneError, "completion line missing"):
            lane.verify_output(0, f"{PATH}\n{PATH}\n", COMBINED)
        with self.assertRaisesRegex(lane.LaneError, "repeated 2"):
            lane.verify_output(0, GOOD + MARKER + "\n", COMBINED)

    def test_missing_cross_backend_marker_fails(self):
        # Another mode of the same executable prints the same completion line.
        for text in (f"{MARKER}\n", f"{CONTROLLED}{MARKER}\n", f"prefix {PATH}\nx {PATH}\n{MARKER}\n"):
            with self.assertRaisesRegex(lane.LaneError, "path marker missing"):
                lane.verify_output(0, text, COMBINED)

    def test_incorrect_marker_count_fails(self):
        for count in (1, 3):
            with self.assertRaisesRegex(lane.LaneError, f"count {count} != 2"):
                lane.verify_output(0, f"{PATH}\n" * count + f"{MARKER}\n", COMBINED)

    def test_completion_before_required_path_fails(self):
        with self.assertRaisesRegex(lane.LaneError, "before the required path"):
            lane.verify_output(0, f"{PATH}\n{MARKER}\n{PATH}\n", COMBINED)
        with self.assertRaisesRegex(lane.LaneError, "before the required path"):
            lane.verify_output(0, f"{MARKER}\n{PATH}\n{PATH}\n", COMBINED)

    def test_output_after_completion_or_unexpected_line_fails(self):
        with self.assertRaisesRegex(lane.LaneError, "after the completion"):
            lane.verify_output(0, GOOD + "late line\n", COMBINED)
        with self.assertRaisesRegex(lane.LaneError, "unexpected output line"):
            lane.verify_output(0, "optics mode line\n" + GOOD, COMBINED)

    def test_marker_evidence_is_bound_to_the_target_not_the_caller(self):
        self.assertEqual(COMBINED.path_markers, ((PATH, 2),))
        self.assertEqual(COMBINED.arguments, ())
        self.assertEqual(COMBINED.executable, "pleora_multistream_contract")
        for name, contract in lane.CONTRACTS.items():
            self.assertTrue(contract.completion, name)
            self.assertEqual(contract.negative_control, name.startswith("control-"), name)
        # The caller-controlled options of the reviewed runner no longer exist.
        source = Path(lane.__file__).read_text(encoding="utf-8")
        for option in ("--marker", "--require-line", "--libraries"):
            self.assertNotIn(f'"{option}"', source)
        # GLib-only reproducers keep their explicitly narrowed dependency set.
        self.assertNotIn(lane.ARAVIS, GLIB.libraries)
        self.assertIn(lane.ARAVIS, lane.CONTRACTS["aravis-open-close"].libraries)


LOOPBACK = lane.CONTRACTS["aravis-loopback-fixture"]
LOOPBACK_PASS = [f"PASS {name}" for name in lane.LOOPBACK_SCENARIOS]
LOOPBACK_HEAD = ("Aravis runtime 0.8.36 (compiled 0.8.36) loaded from /p/lib/libaravis-0.8.so.0; adapter ...\n"
                 "Server: in-process ArvGvFakeCamera on 127.0.0.1:3956 (simulated network camera; ...)\n")


def loopback_output(passes=None, completion=lane.COMPLETION_LOOPBACK, detail="  socket audit ...: PASS\n") -> str:
    passes = LOOPBACK_PASS if passes is None else passes
    return LOOPBACK_HEAD + "".join(f"{detail}{line}\n" for line in passes) + (f"{completion}\n" if completion else "")


class LoopbackFixtureContractTests(unittest.TestCase):
    """GIGE-MEL-QA-002 fixed unsuppressed loopback selection (SDK-free)."""

    def test_complete_fixed_selection_passes(self):
        lane.verify_output(0, loopback_output(), LOOPBACK)
        # The host-dependent production receive-buffer advisory is permitted...
        advisory = "gige_mel aravis WARNING: GVSP receive buffer insufficient for stream generation 1: ...\n"
        lane.verify_output(0, loopback_output(detail=advisory), LOOPBACK)
        # ...but never as a carrier for a sanitizer or GLib diagnostic.
        for line in ("gige_mel aravis WARNING: GVSP receive buffer x ThreadSanitizer: data race\n",
                     "gige_mel aravis WARNING: GVSP receive buffer (x:1): GLib-CRITICAL **: y\n"):
            with self.assertRaisesRegex(lane.LaneError, "diagnostic"):
                lane.verify_output(0, loopback_output(detail=line), LOOPBACK)

    def test_contract_is_fixed_and_excludes_only_e3(self):
        self.assertEqual(LOOPBACK.arguments, ())
        self.assertEqual(LOOPBACK.executable, "aravis_gige_loopback_unsuppressed_tests")
        self.assertEqual(len(lane.LOOPBACK_SCENARIOS), 20)
        self.assertFalse(any(name.startswith("E3") for name in lane.LOOPBACK_SCENARIOS))
        for q in ("Q1", "Q2", "Q3", "Q4", "Q5", "Q6"):
            self.assertEqual(sum(name.startswith(q + " ") for name in lane.LOOPBACK_SCENARIOS), 1, q)
        self.assertTrue(all(count == 1 for _, count in LOOPBACK.path_markers))
        self.assertIn(("GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK", "ON"), LOOPBACK.required_options)
        self.assertFalse(LOOPBACK.negative_control)
        self.assertLessEqual(LOOPBACK.timeout, 300)

    def test_missing_scenario_fails(self):
        for missing in ("Q6", "Q3", "S "):
            passes = [line for line in LOOPBACK_PASS if not line.startswith(f"PASS {missing}")]
            with self.assertRaisesRegex(lane.LaneError, "path marker missing"):
                lane.verify_output(0, loopback_output(passes), LOOPBACK)

    def test_wrong_selection_or_count_fails(self):
        # A filtered run of one scenario cannot satisfy the larger contract.
        with self.assertRaisesRegex(lane.LaneError, "path marker missing"):
            lane.verify_output(0, loopback_output(LOOPBACK_PASS[13:14]), LOOPBACK)
        # A repeated scenario (REPEAT) or the E3 scenario (default selection).
        with self.assertRaisesRegex(lane.LaneError, "count 2 != 1"):
            lane.verify_output(0, loopback_output(LOOPBACK_PASS + LOOPBACK_PASS[14:15]), LOOPBACK)
        e3 = LOOPBACK_PASS[:9] + ["PASS E3 actual diagnostic collector and offline verification"] + LOOPBACK_PASS[9:]
        with self.assertRaisesRegex(lane.LaneError, "unexpected output line: PASS E3"):
            lane.verify_output(0, loopback_output(e3), LOOPBACK)
        # The ordinary executable's summary line is not this completion.
        summary = "20 Aravis GigE loopback transport scenarios and 1 socket-audit control case(s) passed (...)"
        with self.assertRaisesRegex(lane.LaneError, "completion line missing"):
            lane.verify_output(0, loopback_output(completion=summary), LOOPBACK)
        with self.assertRaisesRegex(lane.LaneError, "substring"):
            lane.verify_output(0, loopback_output(completion=lane.COMPLETION_LOOPBACK + " (x2)"), LOOPBACK)

    def test_premature_completion_fails(self):
        text = LOOPBACK_HEAD + "".join(f"{line}\n" for line in LOOPBACK_PASS[:-1])
        text += f"{lane.COMPLETION_LOOPBACK}\n{LOOPBACK_PASS[-1]}\n"
        with self.assertRaisesRegex(lane.LaneError, "before the required path"):
            lane.verify_output(0, text, LOOPBACK)
        with self.assertRaisesRegex(lane.LaneError, "completion line missing"):
            lane.verify_output(0, loopback_output(completion=""), LOOPBACK)

    def test_failed_scenario_or_report_fails(self):
        failed = loopback_output(LOOPBACK_PASS[:5], completion="") + "FAIL D1 ...: lease\n"
        with self.assertRaisesRegex(lane.LaneError, "exited"):
            lane.verify_output(1, failed, LOOPBACK)
        with self.assertRaisesRegex(lane.LaneError, "diagnostic"):
            lane.verify_output(66, RACE + loopback_output(), LOOPBACK)
        with self.assertRaisesRegex(lane.LaneError, "unexpected output line"):
            lane.verify_output(0, "FAIL GLib warning [Aravis]: x\n" + loopback_output(), LOOPBACK)


FULL = lane.CONTRACTS["aravis-gige-loopback-full"]
FULL_PASS = [f"PASS {name}" for name in lane.LOOPBACK_FULL_SCENARIOS]


class ScenarioOrderAndCoverageTests(unittest.TestCase):
    """GIGE-MEL-QA-003: declared marker order (PR #80 finding) and the fixed
    software coverage matrix (SDK-free)."""

    def test_reordered_scenario_output_is_rejected(self):
        swapped = LOOPBACK_PASS[:]
        swapped[13], swapped[14] = swapped[14], swapped[13]  # Q1 <-> Q2, counts unchanged
        with self.assertRaisesRegex(lane.LaneError, "out of declared order at position 14"):
            lane.verify_output(0, loopback_output(swapped), LOOPBACK)
        moved = FULL_PASS[:]
        moved.insert(0, moved.pop(9))  # E3 first
        with self.assertRaisesRegex(lane.LaneError, "out of declared order at position 1"):
            lane.verify_output(0, loopback_output(moved, lane.COMPLETION_LOOPBACK_FULL), FULL)
        # The declared order still passes for both loopback contracts.
        lane.verify_output(0, loopback_output(), LOOPBACK)
        lane.verify_output(0, loopback_output(FULL_PASS, lane.COMPLETION_LOOPBACK_FULL), FULL)

    def test_full_loopback_contract_includes_e3_and_keeps_missing_repeat_premature_checks(self):
        self.assertEqual(len(lane.LOOPBACK_FULL_SCENARIOS), 21)
        self.assertEqual(lane.LOOPBACK_FULL_SCENARIOS[9], "E3 actual diagnostic collector and offline verification")
        self.assertEqual((FULL.arguments, FULL.children, FULL.executable),
                         ((), "e3", "aravis_gige_loopback_contract_tests"))
        with self.assertRaisesRegex(lane.LaneError, "path marker missing: PASS E3"):
            lane.verify_output(0, loopback_output(LOOPBACK_PASS, lane.COMPLETION_LOOPBACK_FULL), FULL)
        with self.assertRaisesRegex(lane.LaneError, "count 2 != 1"):
            lane.verify_output(0, loopback_output(FULL_PASS + FULL_PASS[9:10], lane.COMPLETION_LOOPBACK_FULL), FULL)
        # The QA-002 focused completion does not satisfy the full contract.
        with self.assertRaisesRegex(lane.LaneError, "completion line missing"):
            lane.verify_output(0, loopback_output(FULL_PASS), FULL)
        early = LOOPBACK_HEAD + "".join(f"{line}\n" for line in FULL_PASS[:-1])
        early += f"{lane.COMPLETION_LOOPBACK_FULL}\n{FULL_PASS[-1]}\n"
        with self.assertRaisesRegex(lane.LaneError, "before the required path"):
            lane.verify_output(0, early, FULL)

    def test_every_registered_software_test_has_one_fixed_equivalent(self):
        root = Path(lane.__file__).resolve().parents[1]
        cmake = (root / "cmake/GigeMelAravis.cmake").read_text(encoding="utf-8")
        registered = set(re.findall(r"add_test\(NAME (aravis_\w+)", cmake)) - {"aravis_physical_camera"}
        # GIGE-MEL-DEPLOY-003-R1: plus the native factory registration, made in
        # the file CTEST_SOURCES names and nowhere else.
        self.assertEqual(lane.CTEST_SOURCES, {"native_deployment_image_agreements": "CMakeLists.txt",
                                             "native_qualification_image_delivery": "CMakeLists.txt"})
        top = (root / "CMakeLists.txt").read_text(encoding="utf-8")
        self.assertEqual(len(re.findall(r"add_test\(NAME native_deployment_image_agreements\b", top)), 1)
        self.assertNotIn("native_deployment_image_agreements", cmake)
        registered |= set(lane.CTEST_SOURCES)
        self.assertEqual(registered, set(lane.CTEST_EQUIVALENTS))
        self.assertEqual(len(registered), 15)
        targets = {c.name: c for c in lane.SOFTWARE_TARGETS}
        self.assertEqual(set(lane.CTEST_EQUIVALENTS.values()), set(targets))
        self.assertEqual(len({c.executable for c in lane.SOFTWARE_TARGETS}), 11)
        for name, contract in targets.items():
            self.assertIn(("GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE", "ON"), contract.required_options, name)
            self.assertFalse(contract.negative_control, name)
            self.assertTrue(contract.single_process or contract.children == "e3", name)
        # Same mode/arguments as the CTest registration.
        self.assertEqual(targets["aravis-mono16-simulated"].arguments, ("mono16",))
        self.assertEqual(targets["aravis-selected-timing"].arguments, ("timing",))
        self.assertTrue(targets["aravis-selected-timing"].output_directory)
        self.assertEqual(targets["aravis-selected-timing"].post_validation, "selected-timing")
        self.assertEqual(targets["aravis-diagnostic-help"].arguments, ("--help",))
        # The accepted QA-002 focused target keeps its meaning.
        self.assertEqual(LOOPBACK.completion, lane.COMPLETION_LOOPBACK)
        self.assertNotIn("children", [k for k, v in vars(LOOPBACK).items() if v == "e3"])

    def test_native_qualification_contract_rejects_completion_without_delivery(self):
        contract = lane.CONTRACTS["native-qualification-image-delivery"]
        self.assertEqual(contract.build_arguments, ("libgige_mel_provider_native_qualification.so", "controlled-profiles"))
        self.assertEqual(contract.required_project_objects, (contract.build_arguments[0],
                         "libcontrolled_two_gvsp_profile.so", "libcontrolled_mono16_gvsp_profile.so"))
        self.assertTrue(contract.single_process and contract.udp_3956)
        markers = [line for line, _ in contract.path_markers]
        self.assertEqual(len(markers), 12)
        lane.verify_output(0, "\n".join([*markers, contract.completion, ""]), contract)
        for omitted in (1, 2, 5, 10, 11):
            with self.assertRaises(lane.LaneError):
                lane.verify_output(0, "\n".join([*markers[:omitted], *markers[omitted + 1:], contract.completion, ""]), contract)

    def test_native_factory_contract_requires_every_admission_scenario_in_order(self):
        """GIGE-MEL-DEPLOY-003-R1: the exported-factory target's fixed contract."""
        contract = lane.CONTRACTS["native-deployment-image-agreements"]
        root = Path(lane.__file__).resolve().parents[1]
        top = (root / "CMakeLists.txt").read_text(encoding="utf-8")
        # GIGE-MEL-QA-PASS-REGEX: CTest wraps the same consumer and arguments in
        # the fail-closed launcher, with exactly this contract's completion line.
        registration = re.search(r"add_test\(NAME native_deployment_image_agreements COMMAND \$\{CMAKE_COMMAND\}\s+"
                                 r"\"-DMARKER=([^\"\n]*)\"\s+-DCHILD_TIMEOUT=(\d+)\s+-P\s+(\S+)\s+--\s+"
                                 r"\$<TARGET_FILE:(\w+)>\s+(.*?)\)\n", top, re.S)
        self.assertIsNotNone(registration)
        self.assertEqual(registration[1], contract.completion)
        self.assertEqual(int(registration[2]), lane.CTEST_LAUNCHED["native_deployment_image_agreements"])
        self.assertEqual(registration[3], "${CMAKE_CURRENT_SOURCE_DIR}/" + lane.CTEST_LAUNCHER)
        self.assertEqual(registration[4], contract.executable)
        self.assertEqual(registration[5].split(), ["$<TARGET_FILE:gige_mel_provider_native>",
                                                   "${CMAKE_CURRENT_BINARY_DIR}/controlled-profiles"])
        self.assertEqual((contract.arguments, contract.build_arguments),
                         ((), ("libgige_mel_provider_native.so", "controlled-profiles")))
        self.assertEqual(contract.required_project_objects, ("libgige_mel_provider_native.so",
                         "libcontrolled_two_gvsp_profile.so", "libcontrolled_mono16_gvsp_profile.so"))
        self.assertIn(("GIGE_MEL_BUILD_NATIVE_FACTORY", "ON"), contract.required_options)
        self.assertTrue(contract.single_process and contract.udp_3956 and not contract.negative_control)
        self.assertEqual(contract.libraries, lane.LIBRARIES)
        # Every PASS line of the consumer, each exactly once, in source order.
        source = (root / "tests/native_agreement_consumer/main.cpp").read_text(encoding="utf-8")
        self.assertIn(f'std::cout << "{lane.NATIVE_ADMISSION_COMPLETION}\\n";', source)
        for role in ("(differential control)", "(version 2)", "(version 3)"):
            self.assertIn(f'" {role}")', source)
        markers = [m for m, _ in contract.path_markers]
        self.assertEqual(len(markers), 17)
        self.assertEqual(len(set(markers)), len(markers))
        self.assertEqual({c for _, c in contract.path_markers}, {1})
        good = "\n".join(markers + [contract.completion]) + "\n"
        lane.verify_output(0, good, contract)
        for i, marker in enumerate(markers):
            with self.assertRaisesRegex(lane.LaneError, "required path marker missing"):
                lane.verify_output(0, "\n".join(markers[:i] + markers[i + 1:] + [contract.completion]) + "\n", contract)
        swapped = markers[:]
        swapped[3], swapped[4] = swapped[4], swapped[3]
        with self.assertRaisesRegex(lane.LaneError, "out of declared order"):
            lane.verify_output(0, "\n".join(swapped + [contract.completion]) + "\n", contract)
        with self.assertRaisesRegex(lane.LaneError, "unexpected output line: FAIL"):
            lane.verify_output(0, "\n".join(markers + ["FAIL: x", contract.completion]) + "\n", contract)
        with self.assertRaisesRegex(lane.LaneError, "unexpected output line: gige-mel getAPI_Manager: other"):
            lane.verify_output(0, "\n".join(["gige-mel getAPI_Manager: other"] + markers + [contract.completion])
                               + "\n", contract)

    def test_native_factory_build_arguments_and_project_objects_are_runner_owned(self):
        contract = lane.CONTRACTS["native-deployment-image-agreements"]
        with tempfile.TemporaryDirectory() as temp:
            build = Path(temp).resolve()
            with self.assertRaisesRegex(lane.LaneError, "not present in the admitted build tree"):
                lane.resolve_build_arguments(contract, build)
            (build / "libgige_mel_provider_native.so.0.1.0").write_bytes(b"x")
            (build / "libgige_mel_provider_native.so").symlink_to("libgige_mel_provider_native.so.0.1.0")
            (build / "controlled-profiles").mkdir()
            self.assertEqual(lane.resolve_build_arguments(contract, build),
                             (str(build / "libgige_mel_provider_native.so.0.1.0"), str(build / "controlled-profiles")))
            # A symlink that escapes the build tree is refused.
            (build / "controlled-profiles").rmdir()
            (build / "controlled-profiles").symlink_to(temp + "/..")
            with self.assertRaisesRegex(lane.LaneError, "not present in the admitted build tree"):
                lane.resolve_build_arguments(contract, build)
            paths = [str(build / "libgige_mel_provider_native.so.0.1.0"),
                     str(build / "cp/libcontrolled_two_gvsp_profile.so"),
                     str(build / "cp/libcontrolled_mono16_gvsp_profile.so")]
            audit = {"project_objects": {p: {"sha256": "0" * 64, "project_units": 3} for p in paths}}
            evidence = lane.verify_project_objects(contract, paths, audit, build)
            self.assertEqual(set(evidence), set(contract.required_project_objects))
            # Not loaded, loaded twice, uninstrumented, or loaded from elsewhere.
            with self.assertRaisesRegex(lane.LaneError, "expected exactly one loaded copy"):
                lane.verify_project_objects(contract, paths[1:], audit, build)
            with self.assertRaisesRegex(lane.LaneError, "expected exactly one loaded copy"):
                lane.verify_project_objects(contract, paths + ["/opt/libcontrolled_two_gvsp_profile.so"], audit, build)
            with self.assertRaisesRegex(lane.LaneError, "not an instrumented object"):
                lane.verify_project_objects(contract, paths, {"project_objects": {}}, build)
            moved = ["/opt/libgige_mel_provider_native.so.0.1.0"] + paths[1:]
            audit["project_objects"][moved[0]] = {"sha256": "0" * 64, "project_units": 3}
            with self.assertRaisesRegex(lane.LaneError, "not an instrumented object of the build tree"):
                lane.verify_project_objects(contract, moved, audit, build)

    def test_auxiliary_completion_requires_prepared_batch_finalizer_boundary_and_timing(self):
        contract = lane.CONTRACTS["aravis-auxiliary-payload"]
        self.assertEqual(contract.arguments, ("auxiliary",))
        (prepared, n), (boundary, m), (timing, k), (recovery, j) = contract.path_markers
        self.assertEqual((n, m, k, j), (1, 1, 1, 1))
        self.assertIn("2 receivers, 3 products, 1 Start, 1 Stop", prepared)
        self.assertIn("pinned finalizer attempted writes verified", boundary)
        self.assertIn("native multi-image timing", timing)
        self.assertIn("zero exposure repaired", recovery)
        markers = [prepared, boundary, timing, recovery]
        for marker in markers:
            with self.assertRaisesRegex(lane.LaneError, "required path marker missing"):
                lane.verify_output(0, "\n".join([m for m in markers if m != marker] + [contract.completion]) + "\n", contract)
        lane.verify_output(0, "\n".join(markers + [contract.completion]) + "\n", contract)

    def test_selected_timing_requires_its_analyzer_validation(self):
        timing = lane.CONTRACTS["aravis-selected-timing"]
        with tempfile.TemporaryDirectory() as empty:
            with self.assertRaisesRegex(lane.LaneError, "analyzer validation failed: .*exactly the three reports"):
                lane.post_validate(timing, Path(empty), Path(lane.__file__).resolve().parents[1], sys.executable)
        with self.assertRaisesRegex(lane.LaneError, "unknown post-run validation"):
            lane.post_validate(replace(timing, post_validation="none"), Path("."), Path("."), sys.executable)

    def test_runner_owned_variables_cannot_be_inherited(self):
        for key in ("GIGE_EVIDENCE_QUALIFICATION_RECORDS", "ARV_DEBUG"):
            with self.assertRaisesRegex(lane.LaneError, key):
                lane.verify_environment({key: "/tmp/x"})


class E3ChildPlanTests(unittest.TestCase):
    """GIGE-MEL-QA-003 per-child association, SDK-free: a synthetic E3 tree
    (launch records, per-launch logs, collector records, loader traces) built
    from the fixed plan, then mutated one fact at a time."""

    RT = "/usr/lib/x86_64-linux-gnu/libtsan.so.2.0.0"

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        root = Path(self.temp.name)
        self.prefix = Prefix(root / "prefix", self.RT)
        self.records, self.traces = root / "records", root / "traces"
        for path in (self.records, self.traces, self.records / "e3-bundle"):
            path.mkdir()
        self.ctx = lane.ChildContext(self.prefix.root, lane.provenance(self.prefix.root), root, root, self.RT,
                                     lane.HOOKS, self.traces, "/b/gige_mel_aravis_diagnostic", sys.executable,
                                     "/r/scripts/aravis_evidence.py")
        self.saved = (lane.audit_loaded_objects, lane.is_instrumented, lane.sha256_path)
        real_sha = self.saved[2]
        lane.audit_loaded_objects = lambda *a: {"audited_objects": 0, "project_objects": {}}
        lane.is_instrumented = always
        lane.sha256_path = lambda p: "0" * 64 if str(p).startswith("/r/") else real_sha(p)
        self.write()

    def tearDown(self):
        lane.audit_loaded_objects, lane.is_instrumented, lane.sha256_path = self.saved
        self.temp.cleanup()

    def trace(self, program, libs=None):
        lines = [f"     1:\tinitialize program: {program}", f"     1:\tcalling init: {self.RT}"]
        lines += self.prefix.trace(libs).splitlines()
        lines += [f"     1:\tbinding file {self.RT} [0] to {self.RT} [0]: normal symbol `{h}'" for h in lane.HOOKS]
        return "\n".join(lines) + "\n"

    def plan(self):
        bundle = str(Path(self.temp.name) / "e3tmp" / "bundle")
        found = "GigE Vision discovery restricted to interface lo (UP, IPv4 127.0.0.1); no fallback\n"
        direct = [dict(role=r, argv=[self.ctx.diagnostic, *a], exit=e,
                       out=flag_dump() + req + "\n" + (found + "Add interface 127.0.0.1 (127.0.0.1)\n" if d else ""))
                  for r, a, e, req, d in lane.E3_DIRECT]
        collect = lane.collect_argv(self.ctx, bundle)
        orch = [dict(role="collect", argv=collect, exit=0, out=lane.EVIDENCE_SUCCESS + "\n"),
                dict(role="repeat", argv=collect, exit=1, out="evidence error: [Errno 17] File exists\n"),
                dict(role="verify", argv=[sys.executable, self.ctx.script, "verify", "--input",
                                          str(Path(bundle).parent / "moved")], exit=0, out=lane.EVIDENCE_SUCCESS)]
        collected = [dict(name=n, argv=lane.collected_argv(self.ctx, bundle, n), exit=0,
                          out=flag_dump() + found + lane.E3_COLLECTED_OUTPUT[n] + "\n",
                          err="Add interface 127.0.0.1 (127.0.0.1)\n") for n in lane.E3_COLLECTED]
        return dict(direct=direct, orch=orch, collected=collected, libs={}, extra_trace=False, events=None)

    def write(self, mutate=None):
        """Write the complete passing tree; mutate(plan) may change it first."""
        plan = self.plan()
        if mutate:
            mutate(plan)
        for path in list(self.records.glob("*.jsonl")) + list(self.traces.glob("ld.*")):
            path.unlink()
        with open(self.records / "e3-launches.jsonl", "w") as stream:
            for i, item in enumerate(plan["direct"] + plan["orch"], 1):
                log = self.records / f"e3-launch-{i:02d}.log"
                log.write_text(item["out"])
                stream.write(lane.json.dumps(dict(launch=i, argv=item["argv"], pid=1000 + i, exited=True,
                                                  exit_code=item["exit"], log=str(log))) + "\n")
                libs = plan["libs"].get(item["role"])
                (self.traces / f"ld.{1000 + i}").write_text(self.trace(item["argv"][0], libs))
        events = []
        for i, item in enumerate(plan["collected"]):
            (self.records / "e3-bundle" / f"{item['name']}.stdout.txt").write_text(item["out"])
            (self.records / "e3-bundle" / f"{item['name']}.stderr.txt").write_text(item["err"])
            libs = plan["libs"].get(item["name"])
            (self.traces / f"ld.{2000 + i}").write_text(self.trace(item["argv"][0], libs))
            base = dict(collector_pid=1009, name=item["name"], argv=item["argv"], pid=2000 + i)
            events += [dict(base, event="started"), dict(base, event="finished", exit_code=item["exit"],
                                                         status="succeeded" if item["exit"] == 0 else "failed")]
        with open(self.records / "collector-launches.jsonl", "w") as stream:
            for event in plan["events"](events) if plan["events"] else events:
                stream.write(lane.json.dumps(event) + "\n")
        (self.traces / "ld.999").write_text(self.trace("/b/aravis_gige_loopback_contract_tests"))
        if plan["extra_trace"]:
            (self.traces / "ld.3000").write_text(self.trace(self.ctx.diagnostic))

    def verify(self):
        lane.scan_child_reports(self.records)
        return lane.verify_e3_children(self.ctx, self.records, 999)

    def rejected(self, reason, mutate):
        self.write(mutate)
        with self.assertRaisesRegex(lane.LaneError, reason):
            self.verify()

    def test_complete_plan_passes_with_individual_evidence(self):
        result = self.verify()
        self.assertEqual((result["native_diagnostic_invocations"], result["orchestration_invocations"]), (11, 3))
        self.assertEqual(len({n["pid"] for n in result["native"]}), 11)
        self.assertTrue(all(n["effective_flags"]["suppressions"] == "" for n in result["native"]))
        self.assertFalse(any(o["tsan_instrumented"] for o in result["orchestration"]))

    def test_child_with_external_suppressions_or_disabled_reporting_is_rejected(self):
        for change in ({"suppressions": "/tmp/sdk.supp"}, {"report_bugs": "false"}):
            def mutate(plan, change=change):
                plan["collected"][1]["out"] = plan["collected"][1]["out"].replace(flag_dump(), flag_dump(**change))
            self.rejected(r"native child capture \(pid 2001\): unapproved effective", mutate)

    def test_child_concatenated_flag_dumps_are_not_parsed_as_one(self):
        def two_dumps(plan):
            plan["direct"][0]["out"] = flag_dump() + flag_dump(suppressions="/x") + plan["direct"][0]["out"]
        self.rejected(r"native child help .*exactly one effective-flag dump", two_dumps)

    def test_child_loading_stock_or_misplaced_dependencies_is_rejected(self):
        stock = {"libglib-2.0.so.0": ["/usr/lib/x86_64-linux-gnu/libglib-2.0.so.0"]}
        self.rejected(r"native child time-probe .*not the instrumented prefix",
                      lambda plan: plan["libs"].update({"time-probe": stock}))
        self.rejected(r"native child wrong-device-id .*exactly one initialized",
                      lambda plan: plan["libs"].update({"wrong-device-id": {lane.ARAVIS: []}}))

    def test_child_with_embedded_hook_binding_is_rejected(self):
        self.write()
        trace = self.traces / "ld.2001"
        trace.write_text(trace.read_text().replace(
            f"to {self.RT} [0]: normal symbol `__tsan_default_suppressions'",
            "to /b/gige_mel_aravis_diagnostic [0]: normal symbol `__tsan_default_suppressions'"))
        with self.assertRaisesRegex(lane.LaneError, r"native child capture .*not the TSan runtime"):
            self.verify()

    def test_missing_child_evidence_is_rejected(self):
        self.write()
        (self.traces / "ld.2000").unlink()
        with self.assertRaisesRegex(lane.LaneError, r"native child inspect .*no loader trace"):
            self.verify()
        self.rejected(r"E3 launch records: 10 != 11", lambda plan: plan["direct"].pop())
        self.rejected(r"collector launch records", lambda plan: plan.update(events=lambda e: e[:-2]))
        self.write()
        (self.records / "e3-bundle" / "capture.stderr.txt").unlink()
        with self.assertRaisesRegex(lane.LaneError, "retained stdout/stderr missing"):
            self.verify()

    def test_wrong_child_command_or_mode_with_plausible_output_is_rejected(self):
        def wrong_mode(plan):
            plan["direct"][7]["argv"] = plan["direct"][7]["argv"][:3] + ["inspect", lane.E3_DEVICE]
        self.rejected(r"E3 launch 8 \(wrong-device-id\): argv", wrong_mode)
        def wrong_frames(plan):
            argv = plan["collected"][2]["argv"]
            plan["collected"][2]["argv"] = argv[:5] + ["4"] + argv[6:]
        self.rejected(r"collected time-probe: argv/PID differs", wrong_frames)
        def other_program(plan):
            plan["direct"][0]["argv"] = ["/b/other_tool", "--help"]
        self.rejected(r"E3 launch 1 \(help\): argv", other_program)
        self.rejected(r"unexamined process", lambda plan: plan.update(extra_trace=True))
        self.rejected(r"repeated collection or verification must launch none",
                      lambda plan: plan.update(events=lambda e: e + e[:2]))

    def test_refusal_exit_is_accepted_only_for_its_declared_case(self):
        def help_fails(plan):
            plan["direct"][0]["exit"] = 2
        self.rejected(r"native child help .*exit status 2, expected 0", help_fails)
        def capture_refuses(plan):
            plan["collected"][1]["exit"] = 1
        self.rejected(r"collected capture: failed \(exit 1\)", capture_refuses)
        def discovery_on_refusal(plan):
            plan["direct"][6]["out"] += "Add interface 127.0.0.1\n"
        self.rejected(r"nonexistent-interface .*discovery started", discovery_on_refusal)

    def test_child_sanitizer_report_rejects_even_when_orchestration_succeeds(self):
        def report(plan):
            plan["collected"][1]["err"] += RACE
        self.rejected(r"capture.stderr.txt: sanitizer/runtime diagnostic: WARNING: ThreadSanitizer", report)
        def direct_report(plan):
            plan["direct"][3]["out"] += RACE
        self.rejected(r"e3-launch-04.log: sanitizer/runtime diagnostic", direct_report)


class RuntimeConfigurationTests(unittest.TestCase):
    """Effective flags, hook bindings and runtime identity (SDK-free)."""

    RT = "/usr/lib/x86_64-linux-gnu/libtsan.so.2.0.0"

    def bindings(self, owner=None, skip=()):
        lines = []
        for hook in lane.HOOKS:
            if hook in skip:
                continue
            target = owner if owner and hook == "__tsan_default_suppressions" else self.RT
            lines.append(f"     7:\tbinding file {self.RT} [0] to {target} [0]: normal symbol `{hook}'")
        return "\n".join(lines) + "\n"

    def test_runtime_owned_hooks_pass(self):
        self.assertEqual(set(lane.verify_hook_bindings(self.bindings(), self.RT, lane.HOOKS)), set(lane.HOOKS))

    def test_embedded_hook_in_any_loaded_object_fails(self):
        with self.assertRaisesRegex(lane.LaneError, "defined by /x/libsdk.so"):
            lane.verify_hook_bindings(self.bindings("/x/libsdk.so"), self.RT, lane.HOOKS)

    def test_missing_binding_evidence_is_not_absence(self):
        with self.assertRaisesRegex(lane.LaneError, "not established"):
            lane.verify_hook_bindings(self.bindings(skip=("__tsan_default_options",)), self.RT, lane.HOOKS)

    def test_effective_flags_must_be_the_unsuppressed_reporting_set(self):
        flags, rest = lane.split_flags("before\n" + flag_dump() + "after\n")
        self.assertEqual(rest, "before\nafter\n")
        lane.verify_flags(flags)
        for change in ({"report_bugs": "false"}, {"exitcode": "0"}, {"suppressions": "/tmp/s.supp"},
                       {"ignore_noninstrumented_modules": "true"}, {"halt_on_error": "false"}):
            flags, _ = lane.split_flags(flag_dump(**change))
            with self.assertRaisesRegex(lane.LaneError, "unapproved effective"):
                lane.verify_flags(flags)
        with self.assertRaisesRegex(lane.LaneError, "not established"):
            lane.split_flags(GOOD)

    def test_runtime_identity(self):
        self.assertEqual(lane.verify_runtime([self.RT, "/lib/libc.so.6"], self.RT)["path"], self.RT)
        with self.assertRaisesRegex(lane.LaneError, "not the PROVENANCE runtime"):
            lane.verify_runtime(["/opt/other/libtsan.so.2"], self.RT)
        with self.assertRaisesRegex(lane.LaneError, "exactly one"):
            lane.verify_runtime(["/lib/libc.so.6"], self.RT)


class DependencyTests(unittest.TestCase):
    """Loaded-library identity (preserved QA-001 controls)."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.prefix = Prefix(Path(self.temp.name) / "prefix")
        self.digests = lane.provenance(self.prefix.root)

    def tearDown(self):
        self.temp.cleanup()

    def test_verified_libraries_pass(self):
        lane.verify_loaded(self.prefix.root, self.prefix.trace(), self.digests, always)

    def test_stock_or_wrong_library_path_fails(self):
        stock = {"libglib-2.0.so.0": ["/usr/lib/x86_64-linux-gnu/libglib-2.0.so.0"]}
        with self.assertRaisesRegex(lane.LaneError, "not the instrumented prefix"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace(stock), self.digests, always)

    def test_missing_or_duplicate_loaded_library_fails(self):
        with self.assertRaisesRegex(lane.LaneError, "exactly one"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace({lane.ARAVIS: []}), self.digests, always)
        both = {"libgio-2.0.so.0": [str(self.prefix.root / "lib/libgio-2.0.so.0"),
                                    "/usr/lib/x86_64-linux-gnu/libgio-2.0.so.0"]}
        with self.assertRaisesRegex(lane.LaneError, "exactly one"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace(both), self.digests, always)

    def test_unfingerprinted_family_library_fails(self):
        trace = self.prefix.trace() + f"     42:\tcalling init: {self.prefix.root}/lib/libgthread-2.0.so.0\n"
        with self.assertRaisesRegex(lane.LaneError, "not fingerprinted"):
            lane.verify_loaded(self.prefix.root, trace, self.digests, always)

    def test_changed_dependency_fingerprint_fails(self):
        (self.prefix.root / "lib/libgobject-2.0.so.0").write_bytes(b"rebuilt")
        with self.assertRaisesRegex(lane.LaneError, "SHA-256"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace(), self.digests, always)

    def test_uninstrumented_library_fails(self):
        with self.assertRaisesRegex(lane.LaneError, "not TSan-instrumented"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace(), self.digests, lambda _p: False)

    def test_narrowed_glib_set_does_not_require_aravis_but_checks_it_if_loaded(self):
        no_aravis = self.prefix.trace({lane.ARAVIS: []})
        lane.verify_loaded(self.prefix.root, no_aravis, self.digests, always, GLIB.libraries)
        stock = self.prefix.trace({lane.ARAVIS: ["/home/x/sdk/aravis-0.8.36/lib/libaravis-0.8.so.0"]})
        with self.assertRaisesRegex(lane.LaneError, "not the instrumented prefix"):
            lane.verify_loaded(self.prefix.root, stock, self.digests, always, GLIB.libraries)
        with self.assertRaisesRegex(lane.LaneError, "exactly one"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace({"libgio-2.0.so.0": []}), self.digests,
                               always, GLIB.libraries)

    def test_incomplete_provenance_and_inherited_environment_fail(self):
        (self.prefix.root / "PROVENANCE.txt").write_text("libglib-2.0.so.0 " + "0" * 64 + "\n", encoding="utf-8")
        with self.assertRaisesRegex(lane.LaneError, "every instrumented library"):
            lane.provenance(self.prefix.root)
        for key in lane.FORBIDDEN_ENVIRONMENT:
            with self.assertRaisesRegex(lane.LaneError, key):
                lane.verify_environment({key: ""})


# name -> (compile flags, link flags, extra sources, post-processing)
TSAN = "-fsanitize=thread"
VARIANTS = {
    "good": (TSAN, TSAN, (), None),
    "mutable": (TSAN, TSAN, (), None),
    "suppressed": (TSAN, TSAN, ("suppressed",), None),
    "options": (TSAN, TSAN, ("options",), None),
    "onreport": (TSAN, TSAN, ("onreport",), None),
    "ignore": (TSAN, TSAN, ("ignore",), None),
    "uninstrumented": ("", "", (), None),
    "linked_only": ("", TSAN, (), None),
    "stripped_all": (TSAN, TSAN, (), "--strip-all"),
    "stripped_debug": (TSAN, TSAN, (), "--strip-debug"),
    "sdk_hook": (TSAN, TSAN, ("@suppressed",), None),  # hook in a loaded shared object
}
TOOLS = ("g++", "ninja", "readelf", "nm", "objdump", "strip")


def build_variant(root: Path, source: Path, name: str) -> subprocess.Popen:
    cflags, lflags, extras, strip = VARIANTS[name]
    out = root / name
    out.mkdir()
    (out / "CMakeCache.txt").write_text(
        f"CMAKE_HOME_DIRECTORY:INTERNAL={source}\nCMAKE_PROJECT_NAME:STATIC=lane_probe\n"
        "PROBE_SANITIZERS:STRING=thread\nCMAKE_GENERATOR:INTERNAL=Ninja\nCMAKE_BUILD_TYPE:STRING=Debug\n",
        encoding="utf-8")
    rules = ["rule cxx\n  command = g++ -std=c++20 -g -O0 $flags -c $in -o $out\n",
             "rule link\n  command = g++ $flags $in -o $out $libs\n",
             "rule so\n  command = g++ -shared -fPIC $flags $in -o $out\n",
             "rule strip\n  command = strip $how -o $out $in\n",
             f"build probe.o: cxx {source}/probe.cpp\n  flags = {cflags}\n"]
    objects, libs = ["probe.o"], ""
    for extra in extras:
        if extra.startswith("@"):
            hook = extra[1:]
            rules.append(f"build hook.o: cxx {source}/{hook}.cpp\n  flags = {TSAN} -fPIC\n")
            rules.append(f"build libhook.so: so hook.o\n  flags = {TSAN}\n")
            objects.append("libhook.so")
            libs = "-Wl,-rpath,\\$$ORIGIN"
        else:
            rules.append(f"build {extra}.o: cxx {source}/{extra}.cpp\n  flags = {TSAN}\n")
            objects.append(f"{extra}.o")
    target = "lane_probe.full" if strip else "lane_probe"
    rules.append(f"build {target}: link {' '.join(objects)}\n  flags = {lflags}\n  libs = {libs}\n")
    if strip:
        rules.append(f"build lane_probe: strip lane_probe.full\n  how = {strip}\n")
    (out / "build.ninja").write_text("".join(rules), encoding="utf-8")
    return subprocess.Popen(["ninja", "-C", str(out)], stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


@unittest.skipUnless(all(shutil.which(t) for t in TOOLS) and tsan_runtime().startswith("/")
                     and Path(tsan_runtime()).is_file(), "compiled ELF controls need g++/libtsan and binutils")
class CompiledAdmissionTests(unittest.TestCase):
    """Actual compiled ELF executables through the complete runner."""

    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        root = Path(cls.temp.name)
        # QA-003-R1: a failed run without --log keeps its work area (the only
        # copy of its evidence); these deliberate failures keep theirs here.
        cls.saved_tempdir, tempfile.tempdir = tempfile.tempdir, str(root)
        cls.source = root / "src"
        cls.source.mkdir()
        (cls.source / "probe.cpp").write_text(PROBE, encoding="utf-8")
        for name, text in HOOK_SOURCES.items():
            (cls.source / f"{name}.cpp").write_text(text + "\n", encoding="utf-8")
        cls.builds = root / "builds"
        cls.builds.mkdir()
        jobs = {name: build_variant(cls.builds, cls.source, name) for name in VARIANTS}
        for name, job in jobs.items():
            output, _ = job.communicate(timeout=120)
            if job.returncode != 0:
                raise RuntimeError(f"building {name} failed:\n{output.decode(errors='replace')}")
        cls.prefix = Prefix(root / "prefix", tsan_runtime())

    @classmethod
    def tearDownClass(cls):
        tempfile.tempdir = cls.saved_tempdir
        cls.temp.cleanup()

    def exe(self, name: str) -> Path:
        return self.builds / name / "lane_probe"

    def run_lane(self, name: str, contract=PROBE_CONTRACT, **options):
        record = self.builds / (f"{name}-{contract.arguments}".replace("/", "_") + ".json")
        try:
            return lane.run(contract, self.exe(name), self.prefix.root, {}, self.source, record=record, **options)
        finally:
            self.record = lane.json.loads(record.read_text(encoding="utf-8"))

    def assertRejected(self, name: str, reason: str, stage: str = "admission", **options):
        with self.assertRaisesRegex(lane.LaneError, reason):
            self.run_lane(name, **options)
        self.assertEqual(self.record["stage"], stage)
        self.assertEqual(self.record["verdict"], "REJECTED")

    def test_instrumented_unsuppressed_executable_passes_with_complete_evidence(self):
        evidence = self.run_lane("good")
        self.assertEqual(evidence["verdict"], "PASS")
        self.assertEqual(evidence["executable"]["sha256"], lane.sha256_path(self.exe("good")))
        self.assertGreaterEqual(evidence["executable"]["instrumentation"]["project_units"], 1)
        self.assertEqual(evidence["tsan_runtime"]["path"], tsan_runtime())
        self.assertEqual(set(evidence["hook_bindings"].values()), {tsan_runtime()})
        self.assertEqual(evidence["effective_flags"]["report_bugs"], "true")

    def test_suppressed_executable_that_completes_is_still_rejected(self):
        direct = subprocess.run([str(self.exe("suppressed")), "race"], capture_output=True, text=True,
                                env={"TSAN_OPTIONS": "halt_on_error=1"}, check=False)
        # The control is meaningful: its embedded suppression hides the race
        # and it completes with exit 0 and the exact completion line.
        self.assertEqual((direct.returncode, direct.stdout), (0, "PROBE_PATH\nPROBE_COMPLETE\n"))
        self.assertNotIn("ThreadSanitizer", direct.stderr)
        self.assertRejected("suppressed", "embedded __tsan_default_suppressions")

    def test_suppressed_executable_under_the_loopback_contract_is_rejected(self):
        # QA-002: the fixed loopback contract, bound to a suppressed ELF of the
        # required name, is refused at admission before anything runs.
        named = self.builds / "loopback_named"
        named.mkdir(exist_ok=True)
        target = named / LOOPBACK.executable
        shutil.copy(self.exe("suppressed"), target)
        shutil.copy(self.builds / "suppressed/CMakeCache.txt", named / "CMakeCache.txt")
        record = named / "record.json"
        with self.assertRaisesRegex(lane.LaneError, "embedded __tsan_default_suppressions"):
            lane.run(LOOPBACK, target, self.prefix.root, {}, self.source, record=record)
        evidence = lane.json.loads(record.read_text(encoding="utf-8"))
        self.assertEqual((evidence["stage"], evidence["verdict"]), ("admission", "REJECTED"))
        # The probe under its own name is refused for the wrong executable.
        with self.assertRaisesRegex(lane.LaneError, "requires executable aravis_gige_loopback_unsuppressed_tests"):
            lane.run(LOOPBACK, self.exe("good"), self.prefix.root, {}, self.source)

    def test_unapproved_embedded_default_options_are_rejected(self):
        self.assertRejected("options", "unapproved embedded __tsan_default_options")

    def test_embedded_report_callback_and_race_ignoring_annotations_are_rejected(self):
        self.assertRejected("onreport", "sanitizer runtime hook")
        self.assertRejected("ignore", "race-ignoring annotation")

    def test_hook_defined_by_a_loaded_shared_object_is_rejected_at_run_time(self):
        # The executable is clean; a shared object it loads embeds suppressions.
        # The ELF hook audit of every initialized object rejects it after the
        # launched process's loader trace identifies the object.
        self.assertRejected("sdk_hook", "libhook.so defines embedded __tsan_default_suppressions",
                            "loaded-dependencies")

    def test_uninstrumented_executable_is_rejected(self):
        self.assertRejected("uninstrumented", "not linked with the TSan runtime")
        # Linking libtsan is not proof that project code was instrumented.
        self.assertRejected("linked_only", "no TSan instrumentation calls")

    def test_unverifiable_instrumentation_is_rejected(self):
        self.assertRejected("stripped_all", "no static symbol table")
        self.assertRejected("stripped_debug", "no DWARF compile units")

    def test_changed_executable_fingerprint_is_rejected(self):
        self.assertRejected("good", "differs from expected", expect_sha256="0" * 64)
        original = lane.main_is_instrumented

        def tamper(path):
            original(path)
            with open(path, "ab") as stream:
                stream.write(b"\0")
        lane.main_is_instrumented = tamper
        try:
            self.assertRejected("mutable", "changed between inspection and execution")
        finally:
            lane.main_is_instrumented = original

    def test_out_of_date_executable_is_rejected(self):
        source = self.source / "probe.cpp"
        stat = source.stat()
        os.utime(source, ns=(stat.st_atime_ns, stat.st_mtime_ns + 10**12))
        try:
            self.assertRejected("good", "out of date")
        finally:
            os.utime(source, ns=(stat.st_atime_ns, stat.st_mtime_ns))

    def test_wrapper_or_wrong_executable_is_rejected(self):
        wrapper = self.builds / "wrapper"
        wrapper.mkdir(exist_ok=True)
        (wrapper / "lane_probe").write_text(f"#!/bin/sh\nexec {self.exe('good')}\n", encoding="utf-8")
        (wrapper / "lane_probe").chmod(0o755)
        shutil.copy(self.builds / "good/CMakeCache.txt", wrapper / "CMakeCache.txt")
        with self.assertRaisesRegex(lane.LaneError, "not an ELF executable"):
            lane.run(PROBE_CONTRACT, wrapper / "lane_probe", self.prefix.root, {}, self.source)
        with self.assertRaisesRegex(lane.LaneError, "requires executable pleora_multistream_contract"):
            lane.run(COMBINED, self.exe("good"), self.prefix.root, {}, self.source)

    def test_incorrect_qualification_mode_is_rejected(self):
        # Same executable, another mode that prints the same completion line.
        self.assertRejected("good", "path marker missing", "functional-output",
                            contract=replace(PROBE_CONTRACT, arguments=("other",)))

    def test_unexpected_sanitizer_diagnostic_is_rejected_after_execution(self):
        self.assertRejected("good", "diagnostic: WARNING: ThreadSanitizer: data race", "functional-output",
                            contract=replace(PROBE_CONTRACT, arguments=("race",)))
        self.assertEqual(self.record["returncode"], 66)

    def test_deliberate_control_never_passes(self):
        control = replace(PROBE_CONTRACT, negative_control=True)
        self.assertRejected("good", "WITHOUT a sanitizer report", "control-undetected", contract=control)

    def test_timeout_and_abnormal_termination_are_rejected(self):
        self.assertRejected("good", "timed out after 2 s", "execution",
                            contract=replace(PROBE_CONTRACT, arguments=("sleep",)), timeout=2)
        self.assertRejected("good", "terminated abnormally", "functional-output",
                            contract=replace(PROBE_CONTRACT, arguments=("abort",)))

    def test_incorrect_loaded_dependencies_are_rejected(self):
        # A target that requires instrumented GLib, run against a build tree
        # whose configuration records no instrumented dependency, is refused...
        self.assertRejected("good", "not from the instrumented prefix",
                            contract=replace(PROBE_CONTRACT, libraries=lane.GLIB_ONLY))
        # ...and the launched process's actual loader evidence is checked too:
        # this probe initializes none of the required libraries.
        log = self.builds / "deps.log"
        self.run_lane("good", log=log)
        trace = next(self.builds.glob("deps.log.ld.*")).read_text(encoding="utf-8")
        with self.assertRaisesRegex(lane.LaneError, "libglib-2.0.so.0: expected exactly one initialized library"):
            lane.verify_loaded(self.prefix.root, trace, lane.provenance(self.prefix.root), always, lane.GLIB_ONLY)

    def test_inherited_loader_or_sanitizer_override_is_rejected(self):
        for key in ("LD_PRELOAD", "TSAN_OPTIONS", "GLIBC_TUNABLES"):
            with self.assertRaisesRegex(lane.LaneError, key):
                lane.run(PROBE_CONTRACT, self.exe("good"), self.prefix.root, {key: "x"}, self.source)

    def test_uninstrumented_or_suppressed_e3_diagnostic_is_rejected_before_execution(self):
        # QA-003: E3's diagnostic is admitted like the root BEFORE anything
        # runs. Real ELF variants named as the diagnostic beside a clean root.
        full = lane.CONTRACTS["aravis-gige-loopback-full"]
        for variant, reason in (("uninstrumented", "not linked with the TSan runtime"),
                                ("suppressed", "embedded __tsan_default_suppressions")):
            tree = self.builds / f"e3-{variant}"
            tree.mkdir(exist_ok=True)
            shutil.copy(self.exe("good"), tree / full.executable)
            shutil.copy(self.exe(variant), tree / "gige_mel_aravis_diagnostic")
            shutil.copy(self.builds / "good/CMakeCache.txt", tree / "CMakeCache.txt")
            with open(tree / "CMakeCache.txt", "a", encoding="utf-8") as cache:
                cache.write("_Python3_EXECUTABLE:INTERNAL=" + sys.executable + "\n")
            contract = replace(full, project="lane_probe", sanitizer_variable="PROBE_SANITIZERS", required_options=(),
                               libraries=(), udp_3956=False)
            digests = lane.provenance(self.prefix.root)
            with self.assertRaisesRegex(lane.LaneError, reason):
                lane.e3_context(contract, tree, self.source, self.prefix.root, digests, tsan_runtime(), tree)

    def test_timeout_terminates_own_session_descendants_and_spares_unrelated(self):
        # QA-003: like a collector-launched diagnostic, the grandchild runs in
        # its own session, ignores SIGTERM and outlives its parent. Killing the
        # root's process group alone would leave it running.
        mark = self.builds / "grandchild.pid"
        tree = replace(PROBE_CONTRACT, arguments=("spawn", str(mark)), timeout=60)
        unrelated = subprocess.Popen([sys.executable, "-c", "import time; time.sleep(60)"], start_new_session=True)
        try:
            with self.assertRaisesRegex(lane.LaneError, r"timed out after 3 s; terminated [1-9]"):
                self.run_lane("good", contract=tree, timeout=3)
            self.assertEqual(self.record["stage"], "execution")
            grandchild = int(mark.read_text())
            self.assertIn(grandchild, [entry["pid"] for entry in self.record["terminated_descendants"]])
            with self.assertRaises(ProcessLookupError):
                os.kill(grandchild, 0)  # terminated AND reaped (no zombie left)
            self.assertIsNone(unrelated.poll(), "cleanup must not affect unrelated processes")
            self.assertEqual(lane.descendants(os.getpid()), [unrelated.pid])
            self.assertTrue(self.record["cleanup"]["complete"])
            self.assertEqual(self.record["cleanup"]["root"]["reaped_by"], "Popen")
        finally:
            unrelated.kill()
            unrelated.wait()

    def test_compiled_root_alone_ignoring_sigterm_is_killed_and_reaped_within_the_bound(self):
        # QA-003-R1 finding, exact shape: the instrumented root ignores SIGTERM
        # and nothing else survives it. The reviewed runner stopped after
        # SIGTERM and then called process.wait() without a timeout (it never
        # returned under an outer watchdog; see the R1 validation record).
        started = lane.time.monotonic()
        with self.assertRaisesRegex(lane.LaneError, r"timed out after 2 s; .*root killed \(SIGKILL\), tree retired"):
            self.run_lane("good", contract=replace(PROBE_CONTRACT, arguments=("ignore-term",)), timeout=2)
        self.assertLess(lane.time.monotonic() - started, 2 + lane.CLEANUP_BOUND + 10)
        cleanup = self.record["cleanup"]
        self.assertTrue(cleanup["complete"], cleanup)
        self.assertEqual([(e["pid"], e["signals"]) for e in cleanup["signalled"]], [(self.record["pid"], [15, 9])])
        self.assertEqual((cleanup["root"]["returncode"], cleanup["root"]["reaped_by"]), (-9, "Popen"))
        self.assertEqual(lane.descendants(os.getpid()), [])

    def test_compiled_root_ignoring_sigterm_is_killed_and_reaped_within_the_bound(self):
        # The instrumented root ignores SIGTERM and keeps an own-session
        # grandchild that ignores it too.
        mark = self.builds / "stubborn-grandchild.pid"
        tree = replace(PROBE_CONTRACT, arguments=("stubborn", str(mark)), timeout=60)
        log = self.builds / "stubborn.log"
        started = lane.time.monotonic()
        with self.assertRaisesRegex(lane.LaneError, r"timed out after 1 s; .*root killed \(SIGKILL\), tree retired"):
            self.run_lane("good", contract=tree, timeout=1, log=log)
        self.assertLess(lane.time.monotonic() - started, 1 + lane.CLEANUP_BOUND + 10)
        cleanup = self.record["cleanup"]
        self.assertTrue(cleanup["complete"], cleanup)
        self.assertEqual((cleanup["root"]["returncode"], cleanup["root"]["reaped_by"]), (-9, "Popen"))
        root = cleanup["root"]["pid"]
        self.assertEqual([e["signals"] for e in cleanup["signalled"] if e["pid"] == root], [[15, 9]])
        for pid in (root, int(mark.read_text())):
            with self.assertRaises(ProcessLookupError):
                os.kill(pid, 0)
        self.assertEqual(lane.descendants(os.getpid()), [])
        self.assertEqual(self.record["retention"]["work_area"], "removed")
        self.assertTrue(Path(f"{log}.ld.{root}").is_file())

    def test_cleanup_failure_rejects_and_retains_all_evidence(self):
        # Retirement itself raises: the run is rejected for the cleanup error,
        # the root is still killed and reaped, and the output, loader traces
        # and work area are retained (the work area is kept when not copied).
        saved = lane.retire_tree

        def broken(process, exclude):
            raise RuntimeError("injected cleanup failure")
        mark = self.builds / "broken-grandchild.pid"
        tree = replace(PROBE_CONTRACT, arguments=("stubborn", str(mark)), timeout=60)
        log = self.builds / "broken.log"
        lane.retire_tree = broken
        try:
            with self.assertRaisesRegex(lane.LaneError, "cleanup raised RuntimeError: injected cleanup failure"):
                self.run_lane("good", contract=tree, timeout=1, log=log)
            self.assertEqual((self.record["stage"], self.record["verdict"]), ("execution", "REJECTED"))
            self.assertFalse(self.record["cleanup"]["complete"])
            self.assertEqual(self.record["cleanup"]["root"]["reaped_by"], "Popen")
            self.assertIn("Available flags for ThreadSanitizer", log.read_text(encoding="utf-8"))
            self.assertTrue(Path(f"{log}.ld.{self.record['pid']}").is_file())
            self.assertTrue((Path(f"{log}.children") / "traces" / f"ld.{self.record['pid']}").is_file())
            with self.assertRaises(ProcessLookupError):
                os.kill(int(mark.read_text()), 0)
            # Without --log the work area is the only copy: it is kept.
            with self.assertRaises(lane.LaneError):
                self.run_lane("good", contract=tree, timeout=1)
            kept = self.record["retention"]["work_area"]
            self.assertTrue(kept.startswith("KEPT"), kept)
            work = Path(kept.split(": ", 1)[1])
            self.assertTrue((work / lane.ROOT_OUTPUT).is_file())
            shutil.rmtree(work)
        finally:
            lane.retire_tree = saved

    def test_passing_run_whose_requested_evidence_cannot_be_written_is_rejected(self):
        # GIGE-MEL-QA-004 (PR #81 review): every execution check passes, but
        # the requested --log destination cannot be written. The run must be
        # rejected, its record must say why, and the work area must be kept.
        log = self.builds / "no-such-directory" / "pass.log"
        with self.assertRaisesRegex(lane.LaneError, "requested evidence could not be retained"):
            self.run_lane("good", log=log)
        self.assertEqual((self.record["stage"], self.record["verdict"]), ("evidence-retention", "REJECTED"))
        self.assertTrue(self.record["cleanup"]["complete"])
        self.assertEqual(self.record["effective_flags"]["report_bugs"], "true")
        retention = self.record["retention"]
        self.assertEqual((retention["requested"], retention["complete"]), (True, False))
        self.assertTrue(retention["errors"])
        kept = retention["work_area"]
        self.assertTrue(kept.startswith("KEPT"), kept)
        work = Path(kept.split(": ", 1)[1])
        self.assertIn("PROBE_COMPLETE", (work / lane.ROOT_OUTPUT).read_text(encoding="utf-8"))
        self.assertTrue((work / "traces" / f"ld.{self.record['pid']}").is_file())
        shutil.rmtree(work)
        # The same passing run with a writable destination remains a pass.
        log = self.builds / "pass.log"
        self.assertEqual(self.run_lane("good", log=log)["verdict"], "PASS")
        self.assertEqual((self.record["retention"]["complete"], self.record["retention"]["work_area"]),
                         (True, "removed"))
        self.assertIn("PROBE_COMPLETE", log.read_text(encoding="utf-8"))

    def test_complete_child_output_is_retained_on_failure(self):
        log = self.builds / "race.log"
        with self.assertRaises(lane.LaneError):
            self.run_lane("good", contract=replace(PROBE_CONTRACT, arguments=("race",)), log=log)
        self.assertIn("WARNING: ThreadSanitizer: data race", log.read_text(encoding="utf-8"))
        self.assertTrue(list(self.builds.glob("race.log.ld.*")))


if __name__ == "__main__":
    unittest.main()
