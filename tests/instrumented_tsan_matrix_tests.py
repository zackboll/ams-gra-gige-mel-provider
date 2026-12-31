#!/usr/bin/env python3
"""GIGE-MEL-QA-004 guard tests for the complete-matrix orchestrator.

SDK-free and network-free. A synthetic launcher writes complete per-target
evidence with the runner's record schema (record, retained output with a
flag dump, loader traces, E3 launch records and selected-timing outputs).
Each case then breaks exactly one property and must fail the matrix. One
case runs the REAL runner CLI and needs no native build: the runner rejects
the target at admission, and the matrix must not count it. The runner's
compiled-ELF guards stay in instrumented_tsan_lane_tests.py.
"""

from __future__ import annotations

import contextlib
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
sys.path.insert(0, str(Path(__file__).resolve().parent))
import instrumented_tsan_lane as lane  # noqa: E402
import instrumented_tsan_matrix as matrix  # noqa: E402

RUNTIME = "/opt/fake-gcc/libtsan.so.2.0.0"
PID = 4242
NATIVE_PIDS = {role: 5000 + i for i, role in enumerate(matrix.E3_NATIVE_ROLES)}


def flag_dump() -> str:
    flags = dict(lane.EXPECTED_FLAGS, **{f"filler_{i}": "0" for i in range(100)})
    body = "".join(f"\t{k}\n\t\t- description. (Current Value: {v})\n" for k, v in flags.items())
    return "Available flags for ThreadSanitizer:\n" + body


def good_output(contract: lane.Contract) -> str:
    lines = [marker for marker, count in contract.path_markers for _ in range(count)] + [contract.completion]
    return flag_dump() + "\n".join(lines) + "\n"


def launched(name: str, command: list[str]) -> list[str]:
    """GIGE-MEL-QA-PASS-REGEX: the registered CTest form of COMMAND (the
    fail-closed launcher for lane.CTEST_LAUNCHED registrations)."""
    if name not in lane.CTEST_LAUNCHED:
        return command
    contract = matrix.CONTRACTS[lane.CTEST_EQUIVALENTS[name]]
    return ["/usr/bin/cmake", f"-DMARKER={contract.completion}", f"-DCHILD_TIMEOUT={lane.CTEST_LAUNCHED[name]}",
            "-P", str(matrix.REPOSITORY / lane.CTEST_LAUNCHER), "--", *command]


def outcome(returncode, bound, udp=False, **extra) -> dict:
    """A launcher's supervision outcome: the runner's tree retired cleanly."""
    result = {"returncode": returncode, "timed_out": returncode is None, "bound_seconds": bound,
              "launch_error": None, "retirement": {"complete": True, "signalled": [], "survivors": [],
                                                    "reaped_adopted": [], "seconds": 0.0, "bound_seconds": 15.0}}
    if udp:
        result["udp_3956_after"] = []
    result.update(extra)
    return result


class Fixture(unittest.TestCase):
    """A fake instrumented prefix, a fake build tree and a launcher that
    writes complete, valid evidence unless a case changes it."""

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name).resolve()
        self.prefix = self.root / "prefix"
        (self.prefix / "lib").mkdir(parents=True)
        lines = ["EXPERIMENTAL", f"tsan runtime: {RUNTIME}"]
        self.digests = {}
        for name in lane.LIBRARIES:
            data = f"instrumented {name}".encode()
            (self.prefix / "lib" / name).write_bytes(data)
            self.digests[name] = hashlib.sha256(data).hexdigest()
            lines.append(f"{name} {self.digests[name]}")
        (self.prefix / "PROVENANCE.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        self.build = self.root / "build"
        self.build.mkdir()
        self.output = self.root / "evidence"
        self.mutate = {}       # target -> callable(record, log) applied after writing valid evidence
        self.returncodes = {}  # target -> runner exit status
        self.launched = []
        self.environments = []

    def tearDown(self):
        self.temp.cleanup()

    def libraries(self, names=lane.LIBRARIES) -> dict:
        return {n: {"path": str(self.prefix / "lib" / n), "sha256": self.digests[n]} for n in names}

    def process(self, **extra) -> dict:
        return dict(tsan_runtime={"path": RUNTIME, "sha256": "0" * 64},
                    hook_bindings={h: RUNTIME for h in ("__tsan_default_options", "__tsan_default_suppressions")},
                    effective_flags=dict(lane.EXPECTED_FLAGS), **extra)

    def record(self, target: str, executable: Path, log: Path) -> dict:
        contract = matrix.CONTRACTS[target]
        record = dict(self.process(), target=target, executable_name=contract.executable,
                      arguments=list(contract.arguments), negative_control=False, completion=contract.completion,
                      path_markers=dict(contract.path_markers), required_libraries=list(contract.libraries),
                      tsan_options=lane.TSAN_OPTIONS, stage="complete", verdict="PASS", returncode=0, pid=PID,
                      seconds=1.0, deadline=contract.timeout, executable={"path": os.path.realpath(executable)},
                      libraries=self.libraries(contract.libraries),
                      cleanup={"complete": True, "survivors": [], "signalled": []},
                      retention={"log": str(log), "requested": True, "complete": True, "errors": [],
                                 "children": f"{log}.children", "work_area": "removed"})
        if contract.udp_3956:
            record["udp_3956_after"] = []
        if contract.required_project_objects:
            # GIGE-MEL-DEPLOY-003-R1: runner-resolved arguments and the
            # dynamically loaded, instrumented build-tree objects.
            build = Path(os.path.realpath(executable)).parent
            record["build_arguments"] = [os.path.realpath(build / a) for a in contract.build_arguments]
            objects = {name: {"path": str(build / "objects" / f"{name}.0"), "sha256": "1" * 64, "project_units": 2}
                       for name in contract.required_project_objects}
            record["required_project_objects"] = objects
            record["loaded_objects"] = {"audited_objects": len(objects), "project_objects": {
                entry["path"]: {k: v for k, v in entry.items() if k != "path"} for entry in objects.values()}}
        if contract.children == "e3":
            record["children"] = {
                "native_diagnostic_invocations": 11, "orchestration_invocations": 3,
                "native": [self.process(role=r, pid=p, exit_code=0, expected_exit=0, functional="ok",
                                        libraries=self.libraries()) for r, p in NATIVE_PIDS.items()],
                "orchestration": [{"role": r, "pid": 6000 + i, "exit_code": 0, "expected_exit": 0,
                                   "tsan_instrumented": False, "functional": "ok"}
                                  for i, r in enumerate(matrix.E3_ORCHESTRATION_ROLES)]}
        if contract.post_validation:
            record["post_validation"] = matrix.ANALYZER_PREFIX + "; 6 multipart/plain payloads"
            record["post_validation_orchestration"] = {
                "role": "selected-timing-analyzer", "tsan_instrumented": False,
                "invocation": {"outcome": "validated", "returncode": 0, "summary": "x"}}
        return record

    def launch(self, target, executable, prefix, log, record, env, bound):
        """Synthetic runner: complete, valid evidence for TARGET."""
        self.launched.append(target)
        self.environments.append(env)
        contract = matrix.CONTRACTS[target]
        log.write_text(good_output(contract), encoding="utf-8")
        children = Path(f"{log}.children")
        (children / "traces").mkdir(parents=True)
        Path(f"{log}.ld.{PID}").write_text("trace\n", encoding="utf-8")
        if contract.children == "e3":
            records = children / "records"
            (records / "e3-bundle").mkdir(parents=True)
            launches = len(lane.E3_DIRECT) + 3
            (records / "e3-launches.jsonl").write_text("".join(json.dumps({"launch": i}) + "\n"
                                                               for i in range(1, launches + 1)))
            for i in range(1, launches + 1):
                (records / f"e3-launch-{i:02d}.log").write_text(flag_dump() + "child output\n")
            for name in lane.E3_COLLECTED:
                for stream in ("stdout", "stderr"):
                    (records / "e3-bundle" / f"{name}.{stream}.txt").write_text("collected\n")
            for pid in NATIVE_PIDS.values():
                Path(f"{log}.ld.{pid}").write_text("trace\n", encoding="utf-8")
        if contract.post_validation:
            (children / "output").mkdir()
            for name in matrix.ANALYZER_OUTPUTS:
                (children / "output" / name).write_text("{}\n")
        data = self.record(target, executable, log)
        if target in self.mutate:
            self.mutate[target](data, log)
        if data is not None:
            record.write_text(json.dumps(data), encoding="utf-8")
        rc = self.returncodes.get(target, 0)
        log.with_suffix(".runner").write_text(
            f"PASS: {target}: {executable} sha256=x\n" if rc == 0 else f"FAIL: lane [{target}]: rejected\n")
        return outcome(rc, bound, udp=matrix.CONTRACTS[target].udp_3956)

    def run_matrix(self, targets=None, environment=None, launch=None):
        planned = matrix.plan(self.build) if targets is None else targets
        with contextlib.redirect_stdout(io.StringIO()):
            results = matrix.run_matrix(planned, self.prefix, self.output, environment or {},
                                        launch=launch or self.launch)
        return results, matrix.aggregate(results)

    def fake_build(self, link_suppression: str = "", e3_defines: str = "-DGIGE_LOOPBACK_UNSUPPRESSED_SOFTWARE=1",
                   cache: dict | None = None) -> None:
        """A build tree with the qualified cache, executables and link lines."""
        entries = {"BUILD_TESTING:BOOL": "ON", "GIGE_MEL_BUILD_ARAVIS:BOOL": "ON", "GIGE_MEL_BUILD_PLEORA:BOOL": "OFF",
                   "GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE:BOOL": "ON", "GIGE_MEL_ARAVIS_HARDWARE_TESTS:BOOL": "OFF",
                   "GIGE_MEL_BUILD_NATIVE_FACTORY:BOOL": "ON", "GIGE_MEL_INSTALL_NATIVE_FACTORY:BOOL": "OFF",
                   "GIGE_MEL_BUILD_NATIVE_QUALIFICATION:BOOL": "ON",
                   "GIGE_MEL_SANITIZERS:STRING": "thread", "GIGE_MEL_ARAVIS_PREFIX:INTERNAL": str(self.prefix)}
        entries.update(cache or {})
        (self.build / "CMakeCache.txt").write_text("".join(f"{k}={v}\n" for k, v in entries.items()))
        (self.build / "libgige_mel_provider_native.so").write_bytes(b"\x7fELF")
        (self.build / "libgige_mel_provider_native_qualification.so").write_bytes(b"\x7fELF")
        (self.build / "controlled-profiles").mkdir(exist_ok=True)
        rules = []
        for executable in sorted({c.executable for c in lane.SOFTWARE_TARGETS}):
            (self.build / executable).write_bytes(b"\x7fELF")
            extra = f" CMakeFiles/{executable}.dir/tests/support/{link_suppression}.o" if (
                link_suppression and executable == "aravis_timestamp_contract_tests") else ""
            rules.append(f"build {executable}: CXX_EXECUTABLE_LINKER__{executable}_Debug "
                         f"CMakeFiles/{executable}.dir/main.cpp.o{extra} | libx.a\n  FLAGS = -g\n")
        rules.append(f"build {matrix.E3_OBJECT}: CXX_COMPILER__x /r/tests/aravis_gige_loopback_contract.cpp\n"
                     f"  DEFINES = -DGIGE_EVIDENCE_PYTHON=\\\"py\\\" {e3_defines}\n  FLAGS = -g\n")
        (self.build / "build.ninja").write_text("\n".join(rules))

    def ctest(self) -> dict:
        tests = []
        for name, target in lane.CTEST_EQUIVALENTS.items():
            contract = matrix.CONTRACTS[target]
            command = [str(self.build / contract.executable), *contract.arguments,
                       *(str(self.build / a) for a in contract.build_arguments)]
            if contract.post_validation:
                command = ["/usr/bin/python3", "-B", "compat.py", str(self.build / contract.executable)]
            command = launched(name, command)
            tests.append({"name": name, "command": command, "backtrace": 1 if name in lane.CTEST_SOURCES else 0})
        return {"backtraceGraph": {"files": ["/r/cmake/GigeMelAravis.cmake", "/r/CMakeLists.txt"],
                                   "nodes": [{"file": 0}, {"file": 1}]}, "tests": tests}

    def failed(self, target: str, pattern: str):
        results, summary = self.run_matrix()
        self.assertEqual(summary["verdict"], "FAIL")
        self.assertEqual(summary["failed_targets"], [target])
        self.assertEqual(summary["passed_targets"], len(matrix.TARGETS) - 1)
        problems = "; ".join(next(r for r in results if r["target"] == target)["problems"])
        self.assertRegex(problems, pattern)
        return results, summary


class SelectionTests(Fixture):
    def test_all_fifteen_required_targets_are_selected_once_in_declared_order(self):
        planned = matrix.plan(self.build)
        self.assertEqual([t for t, _ in planned], [c.name for c in lane.SOFTWARE_TARGETS])
        self.assertEqual(len(planned), 15)
        self.assertEqual([name for name, _ in planned[-2:]],
                         ["native-deployment-image-agreements", "native-qualification-image-delivery"])
        self.assertEqual({t for t, _ in planned}, set(lane.CTEST_EQUIVALENTS.values()))
        for target, executable in planned:
            self.assertEqual(executable, self.build / lane.CONTRACTS[target].executable)
        self.assertNotIn("control", " ".join(t for t, _ in planned))

    def test_complete_valid_matrix_passes_with_every_required_count(self):
        results, summary = self.run_matrix()
        self.assertEqual(self.launched, list(matrix.TARGETS))
        self.assertEqual((summary["verdict"], summary["passed_targets"], summary["expected_targets"]),
                         ("PASS", 15, 15))
        native = next(r for r in results if r["target"] == "native-deployment-image-agreements")
        self.assertEqual(set(native["project_objects"]), set(lane.NATIVE_ADMISSION_OBJECTS))
        self.assertEqual((summary["sanitizer_reports"], summary["e3_native_children"],
                          summary["e3_orchestration_children"], summary["analyzer_status"]),
                         (0, 11, 3, "validated"))
        loopback = next(r for r in results if r["target"] == "aravis-gige-loopback-full")
        self.assertEqual(loopback["loopback"], {"transport_scenarios": 20, "socket_audit": True})

    def test_registrations_must_equal_the_fixed_equivalents(self):
        build = Path("/b")
        def listing(names, commands=None, sources=None, raw=None):
            graph = {"files": ["/r/cmake/GigeMelAravis.cmake", "/r/CMakeLists.txt"],
                     "nodes": [{"file": 0}, {"file": 1}]}
            tests = []
            for name in names:
                contract = matrix.CONTRACTS[lane.CTEST_EQUIVALENTS[name]] if name in lane.CTEST_EQUIVALENTS else None
                command = (commands or {}).get(name) or (
                    ["/b/" + contract.executable, *contract.arguments, *(f"/b/{a}" for a in contract.build_arguments)]
                    if contract else ["/b/new_tests"])
                if contract and contract.post_validation and name not in (commands or {}):
                    command = ["/usr/bin/python3", "-B", "compat.py", "/b/" + contract.executable]
                if name not in (raw or set()):
                    command = launched(name, command)
                node = (sources or {}).get(name, 1 if name in lane.CTEST_SOURCES else 0)
                tests.append({"name": name, "command": command, "backtrace": node})
            tests.append({"name": "aravis_timing_analysis", "command": ["py"], "backtrace": 1})
            tests.append({"name": "native_loader_named_sdk", "command": ["/b/loader_tests"], "backtrace": 1})
            return {"backtraceGraph": graph, "tests": tests}
        names = list(lane.CTEST_EQUIVALENTS)
        self.assertEqual(len(names), 15)
        self.assertEqual(set(matrix.check_registrations(listing(names), build)), set(names))
        with self.assertRaisesRegex(matrix.MatrixError, r"without a fixed runner target \['aravis_new'\]"):
            matrix.check_registrations(listing(names + ["aravis_new"]), build)
        with self.assertRaisesRegex(matrix.MatrixError, r"not registered \['aravis_adapter'\]"):
            matrix.check_registrations(listing(names[1:]), build)
        with self.assertRaisesRegex(matrix.MatrixError, "CTest arguments"):
            matrix.check_registrations(listing(names, {"aravis_mono16_simulated": ["/b/aravis_mono12_tests"]}), build)
        # GIGE-MEL-DEPLOY-003-R1: the native factory registration is required,
        # only from CMakeLists.txt, with exactly the runner's build-tree arguments.
        native = "native_deployment_image_agreements"
        with self.assertRaisesRegex(matrix.MatrixError, rf"not registered \['{native}'\]"):
            matrix.check_registrations(listing([n for n in names if n != native]), build)
        with self.assertRaisesRegex(matrix.MatrixError, rf"not registered \['{native}'\]"):
            matrix.check_registrations(listing(names, sources={native: 0}), build)
        consumer = "/b/native_agreement_consumer"
        for wrong in ([consumer, "/b/libgige_mel_provider_native.so"],
                      [consumer, "/elsewhere/libgige_mel_provider_native.so", "/b/controlled-profiles"],
                      [consumer, "/b/libgige_mel_provider_native.so", "/b/controlled-profiles", "extra"]):
            with self.assertRaisesRegex(matrix.MatrixError, "CTest (build )?arguments"):
                matrix.check_registrations(listing(names, {native: wrong}), build)
        with self.assertRaisesRegex(matrix.MatrixError, "without the build tree"):
            matrix.check_registrations(listing(names))
        # GIGE-MEL-QA-PASS-REGEX: the native registration runs the same
        # consumer and arguments only inside the exact fail-closed launcher.
        registered = matrix.check_registrations(listing(names), build)
        self.assertEqual(Path(registered[native][4]).name, "run_with_marker.cmake")
        self.assertEqual(matrix.unwrap_launcher(native, registered[native]),
                         [consumer, "/b/libgige_mel_provider_native.so", "/b/controlled-profiles"])
        inner = [consumer, "/b/libgige_mel_provider_native.so", "/b/controlled-profiles"]
        good = launched(native, inner)
        completion = matrix.CONTRACTS["native-deployment-image-agreements"].completion
        for wrong in (inner,                                                   # bare consumer: no exit-status check
                      [good[0], "-DMARKER=DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE", *good[2:]],  # partial marker
                      [good[0], good[1], "-DCHILD_TIMEOUT=200", *good[3:]],    # child timeout beyond CTest's 120 s
                      [good[0], f"-DLINE_REGEX={completion}", *good[2:]],      # different matching mode
                      [good[0], good[1], "-DEXPECTED_EXIT=3", *good[2:]],      # nonzero expected exit
                      [*good[:4], "/elsewhere/tests/run_with_marker.cmake", *good[5:]],  # another launcher file
                      ["/usr/bin/python3", *good[1:]],                         # not cmake
                      [*good[:5], *good[6:]]):                                 # no -- separator
            with self.assertRaisesRegex(matrix.MatrixError, f"{native}: CTest (command|arguments|build arguments)"):
                matrix.check_registrations(listing(names, {native: wrong}, raw={native}), build)
        for wrong in ([*good[:6], "/b/aravis_adapter_tests", *inner[1:]],
                      [*good[:6], consumer, "/elsewhere/libgige_mel_provider_native.so", "/b/controlled-profiles"]):
            with self.assertRaisesRegex(matrix.MatrixError, "CTest (command|arguments|build arguments)"):
                matrix.check_registrations(listing(names, {native: wrong}, raw={native}), build)
        adapter = matrix.CONTRACTS["aravis-adapter"].executable
        with self.assertRaisesRegex(matrix.MatrixError, "aravis_adapter: unexpected launcher registration"):
            matrix.check_registrations(listing(names, {"aravis_adapter": [*good[:6], f"/b/{adapter}"]},
                                               raw={"aravis_adapter"}), build)


class BuildConfigurationTests(Fixture):
    def test_qualified_configuration_is_accepted(self):
        self.fake_build()
        checked = matrix.check_build(self.build, self.prefix, self.ctest())
        self.assertEqual((checked["suppression_units_linked"], checked["e3_child_suppression_file"]), (0, False))
        self.assertEqual(len(checked["executables"]), 11)
        self.assertEqual(len(checked["ctest_registrations"]), 15)
        self.assertEqual((checked["options"]["GIGE_MEL_BUILD_NATIVE_FACTORY"],
                          checked["options"]["GIGE_MEL_INSTALL_NATIVE_FACTORY"]), ("ON", "OFF"))

    def test_native_factory_build_or_artifacts_absent_or_installation_enabled_is_refused(self):
        """GIGE-MEL-DEPLOY-003-R1: the qualified build is the test-only native factory build."""
        for key, value, pattern in (("GIGE_MEL_BUILD_NATIVE_FACTORY:BOOL", "OFF", "BUILD_NATIVE_FACTORY"),
                                    ("GIGE_MEL_INSTALL_NATIVE_FACTORY:BOOL", "ON", "INSTALL_NATIVE_FACTORY"),
                                    ("GIGE_MEL_BUILD_NATIVE_QUALIFICATION:BOOL", "OFF", "BUILD_NATIVE_QUALIFICATION")):
            self.fake_build(cache={key: value})
            with self.assertRaisesRegex(matrix.MatrixError, pattern):
                matrix.check_build(self.build, self.prefix, self.ctest())
        for artifact in ("libgige_mel_provider_native.so", "controlled-profiles"):
            self.fake_build()
            path = self.build / artifact
            path.rmdir() if path.is_dir() else path.unlink()
            with self.assertRaisesRegex(matrix.MatrixError, f"required build artifact not built: .*{artifact}"):
                matrix.check_build(self.build, self.prefix, self.ctest())
        self.fake_build()
        (self.build / "native_agreement_consumer").unlink()
        with self.assertRaisesRegex(matrix.MatrixError, "required executable not built"):
            matrix.check_build(self.build, self.prefix, self.ctest())

    def test_linked_or_compiled_suppression_unit_is_refused(self):
        for unit in matrix.SUPPRESSION_UNITS:
            self.fake_build(link_suppression=unit)
            with self.assertRaisesRegex(matrix.MatrixError, f"links an Aravis suppression unit.*{unit}"):
                matrix.check_build(self.build, self.prefix, self.ctest())

    def test_e3_child_suppression_file_is_refused(self):
        self.fake_build(e3_defines="-DGIGE_EVIDENCE_TSAN=1")
        with self.assertRaisesRegex(matrix.MatrixError, "E3 is not built without its child suppression file"):
            matrix.check_build(self.build, self.prefix, self.ctest())

    def test_wrong_options_prefix_or_missing_executable_are_refused(self):
        for key, value, pattern in (
                ("GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE:BOOL", "OFF", "UNSUPPRESSED_SOFTWARE"),
                ("GIGE_MEL_ARAVIS_HARDWARE_TESTS:BOOL", "ON", "HARDWARE_TESTS"),
                ("GIGE_MEL_BUILD_PLEORA:BOOL", "ON", "BUILD_PLEORA"),
                ("GIGE_MEL_SANITIZERS:STRING", "address", "GIGE_MEL_SANITIZERS"),
                ("GIGE_MEL_ARAVIS_PREFIX:INTERNAL", "/usr", "GIGE_MEL_ARAVIS_PREFIX")):
            self.fake_build(cache={key: value})
            with self.assertRaisesRegex(matrix.MatrixError, pattern):
                matrix.check_build(self.build, self.prefix, self.ctest())
        self.fake_build()
        (self.build / "aravis_register_tests").unlink()
        with self.assertRaisesRegex(matrix.MatrixError, "required executable not built"):
            matrix.check_build(self.build, self.prefix, self.ctest())


class AcceptanceTests(Fixture):
    def test_missing_or_duplicate_target_result_fails_the_matrix(self):
        planned = matrix.plan(self.build)
        _, summary = self.run_matrix(planned[:-1])
        self.assertEqual(summary["verdict"], "FAIL")
        self.assertIn(f"missing target result(s): ['{planned[-1][0]}']", summary["matrix_problems"])
        shutil.rmtree(self.output)
        results, _ = self.run_matrix()
        summary = matrix.aggregate(results + [dict(results[0])])
        self.assertEqual(summary["verdict"], "FAIL")
        self.assertIn("duplicate target result(s): ['aravis-adapter']", summary["matrix_problems"])
        summary = matrix.aggregate(results[:-1] + [dict(results[0], target="control-aravis-loopback-child-race")])
        self.assertEqual(summary["verdict"], "FAIL")

    def test_runner_rejection_cannot_become_a_successful_result(self):
        # The rejected runner even left a PASS-looking record behind.
        self.returncodes["aravis-register-contract"] = 1
        self.failed("aravis-register-contract", r"runner rejected the target \(exit 1\)")

    def test_rejected_or_missing_record_fails(self):
        self.mutate["aravis-adapter"] = lambda r, log: r.update(verdict="REJECTED", stage="functional-output")
        self.failed("aravis-adapter", "record verdict REJECTED at stage functional-output")

    def test_runner_killed_at_the_outer_bound_fails(self):
        self.returncodes["aravis-stream-contract"] = None
        _, summary = self.failed("aravis-stream-contract", r"exit None.*outer bound")
        self.assertEqual(summary["outer_bound_expired"], ["aravis-stream-contract"])

    def test_incomplete_cleanup_fails_acceptance(self):
        self.mutate["aravis-gige-loopback-full"] = lambda r, log: r["cleanup"].update(complete=False)
        results, summary = self.failed("aravis-gige-loopback-full", "process cleanup not recorded as complete")
        self.assertFalse(summary["cleanup_complete"])
        self.mutate["aravis-gige-loopback-full"] = lambda r, log: r["cleanup"].update(survivors=[123])
        shutil.rmtree(self.output)
        self.failed("aravis-gige-loopback-full", "process cleanup")

    def test_missing_e3_child_evidence_fails_acceptance(self):
        def drop_capture(record, log):
            record["children"]["native"] = [c for c in record["children"]["native"] if c["role"] != "capture"]
            record["children"]["native_diagnostic_invocations"] = 10
        self.mutate["aravis-gige-loopback-full"] = drop_capture
        _, summary = self.failed("aravis-gige-loopback-full", "E3 native-child evidence incomplete")
        self.assertEqual(summary["e3_native_children"], 10)
        # A complete record whose retained child output is missing also fails.
        self.mutate["aravis-gige-loopback-full"] = lambda r, log: (
            Path(f"{log}.children/records/e3-bundle/capture.stderr.txt").unlink())
        shutil.rmtree(self.output)
        self.failed("aravis-gige-loopback-full", "retained collected capture stderr missing")
        self.mutate["aravis-gige-loopback-full"] = lambda r, log: r["children"]["orchestration"].pop()
        shutil.rmtree(self.output)
        self.failed("aravis-gige-loopback-full", "E3 orchestration evidence incomplete")

    def test_e3_child_with_unapproved_runtime_configuration_or_stock_glib_fails(self):
        def stock(record, log):
            record["children"]["native"][3]["libraries"]["libglib-2.0.so.0"]["path"] = "/usr/lib/libglib-2.0.so.0"
            record["children"]["native"][4]["effective_flags"]["suppressions"] = "/tmp/sdk.supp"
        self.mutate["aravis-gige-loopback-full"] = stock
        self.failed("aravis-gige-loopback-full", "not loaded from the instrumented prefix.*approved unsuppressed")

    def test_missing_selected_timing_validation_fails_acceptance(self):
        def unvalidated(record, log):
            record.pop("post_validation")
            record["post_validation_orchestration"]["invocation"]["outcome"] = "timed out"
        self.mutate["aravis-selected-timing"] = unvalidated
        _, summary = self.failed("aravis-selected-timing", "selected-timing analyzer validation not evidenced")
        self.assertEqual(summary["analyzer_status"], "timed out")
        self.mutate["aravis-selected-timing"] = lambda r, log: Path(f"{log}.children/output/zero.jsonl").unlink()
        shutil.rmtree(self.output)
        self.failed("aravis-selected-timing", "selected-timing output zero.jsonl missing")

    def test_failure_to_retain_requested_evidence_fails_acceptance(self):
        def unretained(record, log):
            record["retention"].update(complete=False, errors=["OSError: [Errno 28] No space left on device"],
                                       work_area="KEPT (only copy of evidence whose requested copy failed): /tmp/x")
        self.mutate["aravis-mel-embedding"] = unretained
        _, summary = self.failed("aravis-mel-embedding", "requested evidence not completely retained")
        self.assertFalse(summary["retention_complete"])
        self.mutate["aravis-mel-embedding"] = lambda r, log: shutil.rmtree(f"{log}.children")
        shutil.rmtree(self.output)
        self.failed("aravis-mel-embedding", "requested evidence not completely retained")

    def test_sanitizer_report_in_any_retained_output_fails_even_with_a_pass_record(self):
        report = "WARNING: ThreadSanitizer: data race (pid=1)\n"
        self.mutate["aravis-gige-loopback-full"] = lambda r, log: Path(
            f"{log}.children/records/e3-launch-07.log").write_text(flag_dump() + report)
        _, summary = self.failed("aravis-gige-loopback-full", "1 sanitizer/runtime diagnostic line")
        self.assertEqual(summary["sanitizer_reports"], 1)

    def test_retained_output_must_satisfy_the_target_contract(self):
        self.mutate["aravis-adapter"] = lambda r, log: log.write_text(flag_dump() + "20 Aravis adapter "
                                                                     "scenarios passed\n")
        self.failed("aravis-adapter", "retained output fails the target contract: required path marker missing")
        self.mutate["aravis-adapter"] = lambda r, log: r.update(effective_flags=dict(lane.EXPECTED_FLAGS,
                                                                                      report_bugs="false"))
        shutil.rmtree(self.output)
        self.failed("aravis-adapter", "approved unsuppressed reporting set")

    def test_native_factory_object_or_argument_evidence_is_required(self):
        """GIGE-MEL-DEPLOY-003-R1: a PASS record is not enough for the native
        factory target; the matrix independently requires its loaded objects."""
        target = "native-deployment-image-agreements"
        mutations = {
            "missing objects": (lambda r, log: r.pop("required_project_objects"), "libgige_mel_provider_native"),
            "uninstrumented module": (lambda r, log: r["required_project_objects"][
                "libcontrolled_two_gvsp_profile.so"].update(project_units=0), "libcontrolled_two_gvsp_profile"),
            "module outside build": (lambda r, log: r["required_project_objects"][
                "libcontrolled_mono16_gvsp_profile.so"].update(path="/opt/libcontrolled_mono16_gvsp_profile.so"),
                "libcontrolled_mono16_gvsp_profile"),
            "not audited": (lambda r, log: r["loaded_objects"].update(project_objects={}), "not evidenced"),
            "caller arguments": (lambda r, log: r.update(build_arguments=["/tmp/x.so", "/tmp/m"]),
                                 "fixed build arguments"),
        }
        for label, (mutate, pattern) in mutations.items():
            with self.subTest(label):
                if self.output.exists():
                    shutil.rmtree(self.output)
                self.mutate = {target: mutate}
                self.failed(target, pattern)

    def test_record_for_another_target_or_executable_fails(self):
        self.mutate["aravis-mono16-simulated"] = lambda r, log: r.update(target="aravis-mono12-simulated")
        self.failed("aravis-mono16-simulated", "not the required target")
        self.mutate["aravis-mono16-simulated"] = lambda r, log: r.update(executable={"path": "/elsewhere/x"})
        shutil.rmtree(self.output)
        self.failed("aravis-mono16-simulated", "does not name the planned executable")


class FreshEvidenceTests(Fixture):
    def test_existing_evidence_directory_cannot_supply_stale_passing_results(self):
        self.run_matrix()
        stale = sorted(p.name for p in (self.output / matrix.TARGET_DIR).glob("*.json"))
        self.assertEqual(len(stale), len(matrix.TARGETS))
        self.launched.clear()
        with self.assertRaisesRegex(matrix.MatrixError, "already exists; a fresh directory is required"):
            self.run_matrix()
        self.assertEqual(self.launched, [])
        # The same holds through the `run` entry point, before any check or launch.
        with self.assertRaisesRegex(matrix.MatrixError, "already exists"):
            matrix.run(self.build, self.prefix, self.output, {})

    def test_runner_that_writes_no_new_record_cannot_reuse_an_older_one(self):
        # The runner is launched but writes nothing; a PASS record placed
        # before the launch (copied from an earlier run) must not count.
        older = self.root / "older.json"
        self.run_matrix()
        shutil.copyfile(self.output / matrix.TARGET_DIR / "aravis-adapter.json", older)
        shutil.rmtree(self.output)
        original = self.launch
        def launch(target, executable, prefix, log, record, env, bound):
            rc = original(target, executable, prefix, log, record, env, bound)
            if target == "aravis-adapter":
                shutil.copyfile(older, record)
                os.utime(record, ns=(0, 0))  # older than this launch
            return rc
        results, summary = self.run_matrix(launch=launch)
        self.assertEqual(summary["failed_targets"], ["aravis-adapter"])
        self.assertIn("stale evidence", "; ".join(results[0]["problems"]))
        # No record at all is not a result either.
        shutil.rmtree(self.output)

        def drop(target, executable, prefix, log, record, env, bound):
            rc = original(target, executable, prefix, log, record, env, bound)
            if target == "aravis-adapter":
                record.unlink()
            return rc
        results, summary = self.run_matrix(launch=drop)
        self.assertIn("no JSON evidence record", results[0]["problems"])
        self.assertEqual(summary["verdict"], "FAIL")

    def test_inherited_sanitizer_and_loader_options_are_not_passed_to_the_runner(self):
        environment = {"PATH": "/usr/bin", "HOME": "/home/x", "TSAN_OPTIONS": "halt_on_error=1",
                       "LD_PRELOAD": "/x.so", "ASAN_OPTIONS": "x", "GITHUB_TOKEN": "secret", "ARV_DEBUG": "all",
                       "TMPDIR": "/inherited"}
        self.run_matrix(environment=environment)
        self.assertTrue(self.environments)
        scratch = set()
        for env in self.environments:
            # QA-004-R1: TMPDIR is the matrix's own dedicated directory for
            # this runner (never the inherited one), removed afterwards.
            scratch.add(env.pop("TMPDIR"))
            self.assertEqual(env, {"PATH": "/usr/bin", "HOME": "/home/x"})
        self.assertEqual(len(scratch), len(matrix.TARGETS))
        self.assertNotIn("/inherited", scratch)
        self.assertFalse(any(Path(t).exists() for t in scratch))
        _, withheld = matrix.runner_environment(environment)
        self.assertEqual(withheld, ["ARV_DEBUG", "ASAN_OPTIONS", "LD_PRELOAD", "TSAN_OPTIONS"])
        # The runner's own admission check is unchanged: it still refuses them.
        for key in ("TSAN_OPTIONS", "LD_PRELOAD"):
            with self.assertRaisesRegex(lane.LaneError, key):
                lane.verify_environment({key: "x"})

    def test_manifest_detects_missing_changed_or_unlisted_evidence(self):
        self.run_matrix()
        (self.output / matrix.SUMMARY).write_text("{}\n")
        (self.output / matrix.REPORT).write_text("x\n")
        files, _ = matrix.write_manifest(self.output)
        self.assertGreater(files, len(matrix.TARGETS) * 3)
        self.assertEqual(matrix.verify_manifest(self.output)["files"], files)
        record = self.output / matrix.TARGET_DIR / "aravis-adapter.json"
        saved = record.read_bytes()
        record.write_bytes(saved + b" ")
        with self.assertRaisesRegex(matrix.MatrixError, "bytes differ"):
            matrix.verify_manifest(self.output)
        record.unlink()
        with self.assertRaisesRegex(matrix.MatrixError, "missing"):
            matrix.verify_manifest(self.output)
        record.write_bytes(saved)
        (self.output / "extra.txt").write_text("x")
        with self.assertRaisesRegex(matrix.MatrixError, "unlisted"):
            matrix.verify_manifest(self.output)


class RealRunnerTests(unittest.TestCase):
    """The real runner CLI (no native build needed): it rejects the target at
    admission, and the matrix records the rejection as a failure."""

    def test_actual_runner_rejection_is_not_counted(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            prefix = root / "prefix"
            (prefix / "lib").mkdir(parents=True)
            lines = [f"tsan runtime: {RUNTIME}"] + [f"{n} {'0' * 64}" for n in lane.LIBRARIES]
            (prefix / "PROVENANCE.txt").write_text("\n".join(lines) + "\n")
            build = root / "build"
            build.mkdir()
            output = root / "evidence"
            target = "aravis-diagnostic-help"
            with contextlib.redirect_stdout(io.StringIO()):
                results = matrix.run_matrix([(target, build / "gige_mel_aravis_diagnostic")], prefix, output,
                                            {"PATH": os.environ.get("PATH", "/usr/bin"),
                                             "TSAN_OPTIONS": "halt_on_error=1"})
            self.assertEqual(len(results), 1)
            self.assertFalse(results[0]["accepted"])
            self.assertEqual(results[0]["runner_returncode"], 1)
            self.assertEqual((results[0]["verdict"], results[0]["stage"]), ("REJECTED", "admission"))
            runner = (output / matrix.TARGET_DIR / f"{target}.runner").read_text()
            self.assertIn(f"FAIL: instrumented-dependency TSan lane [{target}]", runner)
            # The inherited TSAN_OPTIONS was withheld, so the rejection is the
            # admission of the absent executable, not the environment check.
            self.assertNotIn("refusing inherited", runner)
            self.assertEqual(matrix.aggregate(results)["verdict"], "FAIL")


# GIGE-MEL-QA-004-R1: matrix supervision (outer bound, tree retirement,
# fallback evidence) and evidence publication run in this guard as well.
from instrumented_tsan_matrix_supervision_tests import (  # noqa: E402,F401
    FallbackEvidenceTests, MatrixDeadlineTests, OriginalDefectTests, OuterBoundTests)
from published_evidence_tests import (  # noqa: E402,F401
    RetrievalTests, RuntimeProbeTests, VerificationTests, WorkflowContractTests)


if __name__ == "__main__":
    unittest.main()
