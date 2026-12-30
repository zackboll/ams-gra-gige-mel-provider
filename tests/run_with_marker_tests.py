#!/usr/bin/env python3
"""GIGE-MEL-QA-PASS-REGEX: fail-closed launcher regression and effective
CTest registration inventory (SDK-free; no camera, network or native SDK).

Controls (always): a disposable CTest project registers deterministic Python
children through the REAL tests/run_with_marker.cmake and runs them with the
given ctest. Every case must get its expected CTest verdict AND the launcher's
own diagnostic, so a pass for the wrong reason is not accepted.

Inventory (--build DIR): `ctest --show-only=json-v1` of a configured build
tree. Each launcher registration present in that configuration must have its
exact launcher command, expected exit status, required output, child command,
timeouts, labels and resource locks, and must be present exactly when its
configuration enables it. No test may use PASS_REGULAR_EXPRESSION, DISABLED or
a skip property, and WILL_FAIL is allowed only where it already was.
--baseline JSON also compares with the same configuration before this change.

Original defect (--reproduce-original DIR): registers the six replaced
PASS_REGULAR_EXPRESSION forms beside their corrected launcher forms in a
retained disposable project. The original forms must be (wrongly) credited and
the corrected forms must fail. Evidence only; not part of CTest.
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass
import filecmp
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
LAUNCHER = ROOT / "tests" / "run_with_marker.cmake"
# --inventory-only may check a build tree configured from another checkout of
# the same commit; its registrations must refer to that checkout's launcher.
sys.path.insert(0, str(ROOT / "scripts"))
import instrumented_tsan_lane as lane  # noqa: E402

DEVICE = "gentl1:9:mock-if-0mock-dev-A"
FIXTURE_REGEX = "device gentl1:9:mock-if-0mock-dev-A : .+"
REFUSAL_REGEX = r"open refused by profile/backend \(no fallback\): .*SensorWidth.*"
# The actual lines printed by the unchanged GenTL example.
FIXTURE_LINES = ("backend gentl constructed (no producer loaded yet)",
                 "device gentl1:9:mock-if-0mock-dev-A : mock-dev-A GIGE-MEL MockCam SN-A @ mock-if-0",
                 "device gentl1:9:mock-if-0mock-dev-B : mock-dev-B GIGE-MEL MockCam SN-B @ mock-if-0")
REFUSAL_LINE = ("open refused by profile/backend (no fallback): open 'gentl1:9:mock-if-0mock-dev-A' with profile "
                "'mono_free_running_v1': required feature 'SensorWidth' is not present")
SELF = "run_with_marker_contract"
# WILL_FAIL registrations that predate this task; no other test may gain it.
WILL_FAIL_ALLOWED = {"selection_example_module_no_fallback"}
FORBIDDEN_PROPERTIES = ("PASS_REGULAR_EXPRESSION", "DISABLED", "SKIP_REGULAR_EXPRESSION", "SKIP_RETURN_CODE")


@dataclass(frozen=True)
class Registration:
    name: str
    mode: str                   # "MARKER" or "LINE_REGEX"
    evidence: str
    expected_exit: int
    child_timeout: int
    timeout: float
    executable: str
    arguments: tuple[str, ...]  # "{build}" is the build tree
    labels: tuple[str, ...] = ()
    resource_lock: tuple[str, ...] = ()
    requires: tuple[str, ...] = ()  # CMake cache options that must all be ON
    original: str | None = None     # the replaced PASS_REGULAR_EXPRESSION

    def launcher_arguments(self, launcher: str) -> list[str]:
        exit_status = [] if self.expected_exit == 0 else [f"-DEXPECTED_EXIT={self.expected_exit}"]
        return [f"-D{self.mode}={self.evidence}", *exit_status, f"-DCHILD_TIMEOUT={self.child_timeout}",
                "-P", launcher, "--"]


GENTL = ("GIGE_MEL_BUILD_GENTL_BACKEND", "GIGE_MEL_BUILD_EXAMPLES")
REGISTRATIONS = (
    # GIGE-MEL-SURFACE-OPTIONAL-R1, unchanged: protected compatibility.
    Registration("provider_optional_metadata_lifecycle", "MARKER", "SURFACE_OPTIONAL_METADATA_COMPLETE 4 scenarios",
                 0, 25, 30.0, "provider_multistream_tests", ("optional-metadata",)),
    Registration("provider_multi_image_timing", "MARKER", "MSTREAM007_TIMING_COMPLETE 13 scenarios",
                 0, 25, 30.0, "provider_multistream_tests", ("timing",),
                 original="MSTREAM007_TIMING_COMPLETE 13 scenarios"),
    Registration("provider_timing_health_observation", "MARKER", "DEPLOY003R1_TIMING_HEALTH_COMPLETE 2 scenarios",
                 0, 25, 30.0, "provider_multistream_tests", ("timing-health-r1",),
                 original="DEPLOY003R1_TIMING_HEALTH_COMPLETE 2 scenarios"),
    Registration("provider_deployment_image_agreements", "MARKER", "DEPLOY003_AGREEMENTS_COMPLETE 7 scenarios",
                 0, 25, 30.0, "provider_multistream_tests", ("deployment",),
                 original="DEPLOY003_AGREEMENTS_COMPLETE 7 scenarios"),
    Registration("native_deployment_image_agreements", "MARKER", lane.NATIVE_ADMISSION_COMPLETION,
                 0, lane.CTEST_LAUNCHED["native_deployment_image_agreements"], 120.0, "native_agreement_consumer",
                 ("{build}/libgige_mel_provider_native.so", "{build}/controlled-profiles"),
                 resource_lock=("gige_gvcp_loopback_3956",),
                 requires=("GIGE_MEL_BUILD_ARAVIS", "GIGE_MEL_BUILD_NATIVE_FACTORY"),
                 original="DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE"),
    Registration("gentl_backend_example_fixture", "LINE_REGEX", FIXTURE_REGEX,
                 0, 50, 60.0, "gentl_backend_example", ("{build}/gentl_mock_producer.cti",), labels=("gentl",),
                 requires=GENTL, original="device gentl1:9:mock-if-0mock-dev-A"),
    Registration("gentl_backend_example_profile_refusal", "LINE_REGEX", REFUSAL_REGEX,
                 3, 50, 60.0, "gentl_backend_example", ("{build}/gentl_mock_producer.cti", DEVICE), labels=("gentl",),
                 requires=GENTL, original=r"open refused by profile/backend \(no fallback\): .*SensorWidth"),
)
BY_NAME = {r.name: r for r in REGISTRATIONS}
CHANGED = {r.name for r in REGISTRATIONS if r.original}
NATIVE = BY_NAME["native_deployment_image_agreements"]
FIXTURE = BY_NAME["gentl_backend_example_fixture"]
REFUSAL = BY_NAME["gentl_backend_example_profile_refusal"]
LSAN = ("==4242==ERROR: LeakSanitizer: detected memory leaks",
        "Direct leak of 24 byte(s) in 1 object(s) allocated from:",
        "SUMMARY: AddressSanitizer: 24 byte(s) leaked in 1 allocation(s).")


class Failure(Exception):
    pass


# --------------------------------------------------------------------------
# Disposable children and cases
# --------------------------------------------------------------------------

CHILD = '''import json, os, resource, signal, sys, time
resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
for action, value in json.loads({steps!r}):
    if action == "out":
        sys.stdout.write(value + "\\n"); sys.stdout.flush()
    elif action == "raw":
        sys.stdout.write(value); sys.stdout.flush()
    elif action == "err":
        sys.stderr.write(value + "\\n"); sys.stderr.flush()
    elif action == "argv":
        if sys.argv[1:] != value:
            sys.stderr.write("argv mismatch: " + json.dumps(sys.argv[1:]) + "\\n"); sys.exit(9)
        sys.stdout.write("ARGV_OK\\n"); sys.stdout.flush()
    elif action == "sleep":
        time.sleep(value)
    elif action == "signal":
        if value != signal.SIGKILL:
            signal.signal(value, signal.SIG_DFL)
        os.kill(os.getpid(), value); time.sleep(5)
    elif action == "exit":
        sys.exit(value)
'''


@dataclass(frozen=True)
class Case:
    name: str
    launcher_args: tuple[str, ...]  # before "--"
    steps: tuple | None             # child behavior; None is a missing executable
    passes: bool
    diagnostic: str                 # regex the CTest output must contain (case-insensitive)
    child_args: tuple[str, ...] = ()
    also: tuple[str, ...] = ()      # literal text the CTest output must retain
    spaced_launcher: bool = False
    original: str | None = None     # register with PASS_REGULAR_EXPRESSION instead of the launcher


def contract_args(registration: Registration, **override) -> tuple[str, ...]:
    values = dict(mode=registration.mode, evidence=registration.evidence, expected_exit=registration.expected_exit,
                  child_timeout=registration.child_timeout)
    values.update(override)
    evidence = () if values["mode"] is None else (f"-D{values['mode']}={values['evidence']}",)
    exit_status = () if values["expected_exit"] == 0 else (f"-DEXPECTED_EXIT={values['expected_exit']}",)
    return (*evidence, *exit_status, f"-DCHILD_TIMEOUT={values['child_timeout']}")


def out(*lines) -> tuple:
    return tuple(("out", line) for line in lines)


def passed(registration: Registration) -> str:
    return rf"run_with_marker: child exit {registration.expected_exit} and " + (
        "marker verified" if registration.mode == "MARKER" else "output line verified")


def good_output(registration: Registration) -> tuple:
    if registration.mode == "MARKER":
        return out("PASS scenario", registration.evidence)
    return out(*FIXTURE_LINES) + (out(REFUSAL_LINE) if registration is REFUSAL else ())


EXIT = r"did not exit normally with status {} \(result: {}\)"
ABSENT = "marker line '.*' absent from stdout"
NO_LINE = "no stdout line matches LINE_REGEX"
TIMEOUT = "result: Process terminated due to timeout"
MISSING = "result: No such file or directory"


def control_cases(spaced: Path) -> list[Case]:
    marker = NATIVE.evidence  # the native completion line: ';' and parentheses
    ordinary, refusal, fixture = contract_args(NATIVE), contract_args(REFUSAL), contract_args(FIXTURE)
    fast_ordinary, fast_refusal = contract_args(NATIVE, child_timeout=1), contract_args(REFUSAL, child_timeout=1)
    gentl_refusal = out(*FIXTURE_LINES, REFUSAL_LINE)
    cases = [
        # Ordinary success contract.
        Case("ordinary_marker_exit_0", ordinary, out("PASS a", marker) + (("exit", 0),), True, passed(NATIVE)),
        Case("ordinary_marker_exit_1", ordinary, out(marker) + (("exit", 1),), False, EXIT.format(0, 1)),
        Case("ordinary_marker_exit_66", ordinary, out(marker) + (("exit", 66),), False, EXIT.format(0, 66)),
        Case("ordinary_marker_late_lsan_exit_23", ordinary,
             out(marker) + tuple(("err", line) for line in LSAN) + (("exit", 23),), False, EXIT.format(0, 23),
             also=LSAN),
        Case("ordinary_no_marker_exit_0", ordinary, out("PASS a") + (("exit", 0),), False, ABSENT),
        Case("ordinary_wrong_marker_exit_0", ordinary,
             out("DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE") + (("exit", 0),), False, ABSENT),
        Case("ordinary_marker_embedded_exit_0", ordinary, out(f"note: {marker} (late)") + (("exit", 0),), False,
             ABSENT),
        Case("ordinary_marker_twice_exit_0", ordinary, out(marker, marker) + (("exit", 0),), False,
             "printed more than once"),
        Case("ordinary_marker_stderr_only_exit_0", ordinary, (("err", marker), ("exit", 0)), False, ABSENT),
        Case("ordinary_marker_without_final_newline_exit_0", ordinary, (("raw", marker), ("exit", 0)), True,
             passed(NATIVE)),
        Case("ordinary_timeout_before_marker", fast_ordinary, (("sleep", 30),) + out(marker), False, TIMEOUT),
        Case("ordinary_timeout_after_marker", fast_ordinary, out(marker) + (("sleep", 30),), False, TIMEOUT),
        Case("ordinary_sigabrt_after_marker", ordinary, out(marker) + (("signal", 6),), False,
             "result: Subprocess aborted"),
        Case("ordinary_sigsegv_after_marker", ordinary, out(marker) + (("signal", 11),), False,
             "result: Segmentation fault"),
        Case("ordinary_sigkill_after_marker", ordinary, out(marker) + (("signal", 9),), False,
             "result: Subprocess killed"),
        Case("ordinary_missing_executable", ordinary, None, False, MISSING),
        # Expected GenTL refusal contract (exactly exit 3).
        Case("refusal_diagnostic_exit_3", refusal, gentl_refusal + (("exit", 3),), True, passed(REFUSAL)),
        Case("refusal_diagnostic_exit_0", refusal, gentl_refusal + (("exit", 0),), False, EXIT.format(3, 0)),
        Case("refusal_diagnostic_exit_1", refusal, gentl_refusal + (("exit", 1),), False, EXIT.format(3, 1)),
        Case("refusal_diagnostic_exit_66", refusal, gentl_refusal + (("exit", 66),), False, EXIT.format(3, 66)),
        Case("refusal_wrong_reason_exit_3", refusal,
             out(*FIXTURE_LINES, REFUSAL_LINE.replace("SensorWidth", "SensorHeight")) + (("exit", 3),), False,
             NO_LINE),
        Case("refusal_missing_diagnostic_exit_3", refusal, out(*FIXTURE_LINES) + (("exit", 3),), False, NO_LINE),
        Case("refusal_unexpected_open_exit_0", refusal,
             out(*FIXTURE_LINES, "sensor 640x480", "configuration 640x480 @ 30 Hz") + (("exit", 0),), False,
             EXIT.format(3, 0) + ".*" + NO_LINE),
        Case("refusal_diagnostic_stderr_only_exit_3", refusal,
             out(*FIXTURE_LINES) + (("err", REFUSAL_LINE), ("exit", 3)), False, NO_LINE),
        Case("refusal_diagnostic_twice_exit_3", refusal, out(REFUSAL_LINE, REFUSAL_LINE) + (("exit", 3),), False,
             r"2 stdout lines match LINE_REGEX .* \(ambiguous\)"),
        Case("refusal_diagnostic_embedded_exit_3", refusal, out("warning: " + REFUSAL_LINE) + (("exit", 3),),
             False, NO_LINE),
        Case("refusal_timeout_after_diagnostic", fast_refusal, out(REFUSAL_LINE) + (("sleep", 30),), False, TIMEOUT),
        Case("refusal_sigabrt_after_diagnostic", refusal, out(REFUSAL_LINE) + (("signal", 6),), False,
             "result: Subprocess aborted"),
        Case("refusal_sigsegv_after_diagnostic", refusal, out(REFUSAL_LINE) + (("signal", 11),), False,
             "result: Segmentation fault"),
        Case("refusal_missing_executable", refusal, None, False, MISSING),
    ]
    return cases + more_cases(spaced, ordinary, fixture, marker)


def more_cases(spaced: Path, ordinary: tuple, fixture: tuple, marker: str) -> list[Case]:
    cases = [
        # GenTL fixture enumeration contract (one whole device line, exit 0).
        Case("fixture_device_exit_0", fixture, out(*FIXTURE_LINES) + (("exit", 0),), True, passed(FIXTURE)),
        Case("fixture_device_exit_1", fixture, out(*FIXTURE_LINES) + (("exit", 1),), False, EXIT.format(0, 1)),
        Case("fixture_other_device_only_exit_0", fixture, out(FIXTURE_LINES[0], FIXTURE_LINES[2]) + (("exit", 0),),
             False, NO_LINE),
        Case("fixture_longer_device_id_exit_0", fixture,
             out("device gentl1:9:mock-if-0mock-dev-AB : x") + (("exit", 0),), False, NO_LINE),
        Case("fixture_device_stderr_only_exit_0", fixture, (("err", FIXTURE_LINES[1]), ("exit", 0)), False, NO_LINE),
        Case("fixture_device_twice_exit_0", fixture, out(FIXTURE_LINES[1], FIXTURE_LINES[1]) + (("exit", 0),),
             False, "ambiguous"),
        # Launcher configuration errors fail closed.
        Case("config_marker_and_regex", (*ordinary, f"-DLINE_REGEX={REFUSAL_REGEX}"), out(marker) + (("exit", 0),),
             False, "give MARKER or LINE_REGEX, not both"),
        Case("config_no_evidence", contract_args(NATIVE, mode=None), out(marker) + (("exit", 0),), False,
             "MARKER or LINE_REGEX is required"),
        Case("config_expected_exit_256", contract_args(REFUSAL, expected_exit=256),
             out(REFUSAL_LINE) + (("exit", 0),), False, "EXPECTED_EXIT must be an exit status from 0 to 255"),
        Case("config_expected_exit_text", contract_args(REFUSAL, expected_exit="three"),
             out(REFUSAL_LINE) + (("exit", 3),), False, "EXPECTED_EXIT must be an exit status"),
        # add_test itself refuses a second COMMAND, so execute_process keywords
        # in child arguments are checked by direct_keyword_control() instead.
    ]
    # Argument transport as in the real registrations (native profile
    # directory, GenTL composite device id, paths with spaces), plus hostile text.
    native_args = (str(spaced / "build tree" / "libgige_mel_provider_native.so"),
                   str(spaced / "build tree" / "controlled-profiles"))
    gentl_args = (str(spaced / "build tree" / "gentl_mock_producer.cti"), DEVICE)
    hostile = ("", "a;b", "[x", "y]", "$HOME", "${HOME}", 'q"d', "back\\slash", "trailing\\", "-DMARKER=x", "--",
               "sp ace")
    cases += [
        Case("arguments_native_registration", ordinary, (("argv", list(native_args)),) + out(marker) + (("exit", 0),),
             True, passed(NATIVE), child_args=native_args),
        Case("arguments_gentl_refusal_registration", contract_args(REFUSAL),
             (("argv", list(gentl_args)),) + out(REFUSAL_LINE) + (("exit", 3),), True, passed(REFUSAL),
             child_args=gentl_args, spaced_launcher=True),
        Case("arguments_hostile", ordinary,
             (("argv", [*native_args, *hostile]),) + out(marker) + (("exit", 0),), True, passed(NATIVE),
             child_args=(*native_args, *hostile)),
        Case("arguments_mismatch_detected", ordinary, (("argv", list(native_args)),) + out(marker) + (("exit", 0),),
             False, EXIT.format(0, 9), child_args=native_args[:1]),
    ]
    # Every changed and protected registration with its own evidence: its
    # successful output passes; the same output with a wrong status fails.
    for registration in REGISTRATIONS:
        wrong = 0 if registration.expected_exit else 1
        steps = good_output(registration)
        cases.append(Case(f"registration_{registration.name}_pass", contract_args(registration),
                          steps + (("exit", registration.expected_exit),), True, passed(registration)))
        cases.append(Case(f"registration_{registration.name}_exit_{wrong}", contract_args(registration),
                          steps + (("exit", wrong),), False, EXIT.format(registration.expected_exit, wrong)))
    return cases


def original_cases() -> list[Case]:
    """The six replaced PASS_REGULAR_EXPRESSION forms against wrong exit
    statuses, each beside its corrected launcher form."""
    cases = []
    for registration in REGISTRATIONS:
        if not registration.original:
            continue
        for status in ((0, 1, 66) if registration is REFUSAL else (1, 66)):
            base = f"{registration.name}_exit_{status}"
            child = good_output(registration) + (("exit", status),)
            cases.append(Case(f"original_{base}", (), child, True, "", original=registration.original))
            cases.append(Case(f"corrected_{base}", contract_args(registration), child, False,
                              EXIT.format(registration.expected_exit, status)))
    return cases


# --------------------------------------------------------------------------
# Disposable CTest project
# --------------------------------------------------------------------------

def bracket(text: str) -> str:
    if "]==]" in text:
        raise Failure(f"cannot quote {text!r}")
    return f"[==[{text}]==]"


def write_project(work: Path, cases: list[Case]) -> None:
    source, children = work / "project source", work / "child dir"
    source.mkdir(parents=True)
    children.mkdir()
    spaced_launcher = work / "launcher dir" / "run_with_marker.cmake"
    spaced_launcher.parent.mkdir()
    shutil.copyfile(LAUNCHER, spaced_launcher)
    if not filecmp.cmp(LAUNCHER, spaced_launcher, shallow=False):
        raise Failure("launcher copy differs")
    lines = ["cmake_minimum_required(VERSION 3.24)", "project(run_with_marker_controls NONE)", "enable_testing()"]
    for case in cases:
        if case.steps is None:
            child = [str(children / "missing child")]
        else:
            script = children / f"{case.name}.py"
            script.write_text(CHILD.format(steps=json.dumps(case.steps)), encoding="utf-8")
            child = [sys.executable, "-B", str(script)]
        if case.original is not None:
            command = [bracket(a) for a in (*child, *case.child_args)]
        else:
            launcher = spaced_launcher if case.spaced_launcher else LAUNCHER
            command = ["${CMAKE_COMMAND}", *(bracket(a) for a in (*case.launcher_args, "-P", str(launcher), "--",
                                                                  *child, *case.child_args))]
        lines.append(f"add_test(NAME {case.name} COMMAND {' '.join(command)})")
        extra = "" if case.original is None else f" PASS_REGULAR_EXPRESSION {bracket(case.original)}"
        lines.append(f"set_tests_properties({case.name} PROPERTIES TIMEOUT 20{extra})")
    (source / "CMakeLists.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")


def tool_version(binary: str) -> str:
    return subprocess.run([binary, "--version"], capture_output=True, text=True, check=True).stdout.splitlines()[0]


def direct_keyword_control(cmake: str) -> None:
    """A child argument equal to an execute_process keyword is refused, not
    reinterpreted (direct `cmake -P`; add_test cannot register it)."""
    for keyword in ("COMMAND", "TIMEOUT", "OUTPUT_QUIET"):
        run = subprocess.run([cmake, f"-DMARKER={NATIVE.evidence}", "-DCHILD_TIMEOUT=5", "-P", str(LAUNCHER), "--",
                              sys.executable, "-c", f"print({NATIVE.evidence!r})", keyword],
                             capture_output=True, text=True, check=False)
        flat = re.sub(r"\s+", " ", run.stderr)
        if run.returncode == 0 or f"child argument '{keyword}' is an execute_process keyword" not in flat:
            raise Failure(f"keyword argument {keyword} was not refused: exit {run.returncode}: {run.stderr[-300:]}")


def junit_results(path: Path) -> dict[str, dict]:
    results = {}
    for testcase in ET.parse(path).getroot().iter("testcase"):
        output = testcase.find("system-out")
        results[testcase.get("name")] = {"status": testcase.get("status"),
                                         "output": "" if output is None else "".join(output.itertext())}
    return results


def run_project(work: Path, cases: list[Case], cmake: str, ctest: str) -> list[dict]:
    work = work.resolve()  # ctest resolves --output-junit against the test directory
    write_project(work, cases)
    build = work / "project build"
    configure = subprocess.run([cmake, "-S", str(work / "project source"), "-B", str(build)],
                               capture_output=True, text=True, check=False)
    (work / "configure.log").write_text(configure.stdout + configure.stderr, encoding="utf-8")
    if configure.returncode != 0:
        raise Failure(f"disposable project configure failed: {configure.stderr.strip()[:400]}")
    junit = work / "results.xml"
    run = subprocess.run([ctest, "--test-dir", str(build), "-j", "8", "--output-on-failure",
                          "--output-junit", str(junit)], capture_output=True, text=True, check=False)
    (work / "ctest.log").write_text(run.stdout + run.stderr, encoding="utf-8")
    if not junit.is_file():
        raise Failure(f"ctest wrote no JUnit results (exit {run.returncode}): {run.stderr.strip()[:300]}")
    results = junit_results(junit)
    if set(results) != {c.name for c in cases}:
        raise Failure(f"JUnit cases differ from the registered cases: {sorted(set(results) ^ {c.name for c in cases})}")
    if (run.returncode == 0) != all(c.passes for c in cases):
        raise Failure(f"ctest exit {run.returncode} disagrees with the expected verdicts")
    records, problems = [], []
    for case in cases:
        result = results[case.name]
        verdict = (result["status"] == "run") == case.passes
        # CMake wraps FATAL_ERROR text across indented lines; match it unwrapped.
        flat = re.sub(r"\s+", " ", result["output"])
        found = not case.diagnostic or re.search(case.diagnostic, flat, re.I) is not None
        retained = all(text in result["output"] for text in case.also)
        if not (verdict and found and retained):
            problems.append(f"{case.name}: CTest {result['status']}, expected {'pass' if case.passes else 'fail'}; "
                            f"diagnostic {'found' if found else 'MISSING: ' + case.diagnostic}; retained "
                            f"{'yes' if retained else 'NO'}\n{result['output'][-700:]}")
        records.append({"case": case.name, "expected": "pass" if case.passes else "fail",
                        "ctest_status": result["status"], "diagnostic_found": found, "output_retained": retained,
                        "form": "original PASS_REGULAR_EXPRESSION" if case.original is not None else "launcher"})
    summary = {"cmake": tool_version(cmake), "ctest": tool_version(ctest), "ctest_exit": run.returncode,
               "launcher_sha256": hashlib.sha256(LAUNCHER.read_bytes()).hexdigest(), "cases": records}
    (work / "verdicts.json").write_text(json.dumps(summary, indent=1) + "\n", encoding="utf-8")
    if problems:
        raise Failure(f"{len(problems)} of {len(cases)} control(s) failed:\n" + "\n".join(problems))
    return records


# --------------------------------------------------------------------------
# Effective registration inventory
# --------------------------------------------------------------------------

def listing(ctest: str, build: Path) -> dict:
    shown = subprocess.run([ctest, "--test-dir", str(build), "--show-only=json-v1"], capture_output=True, text=True,
                           check=False)
    if shown.returncode != 0:
        raise Failure(f"ctest --show-only failed: {shown.stderr.strip()[:300]}")
    return json.loads(shown.stdout)


def cache_on(build: Path, key: str) -> bool:
    found = re.search(rf"^{re.escape(key)}:[A-Z]+=(.*)$", (build / "CMakeCache.txt").read_text(encoding="utf-8"),
                      re.M)
    return bool(found) and found[1].strip().upper() in ("ON", "TRUE", "YES", "Y", "1")


def properties(test: dict) -> dict:
    return {p["name"]: p["value"] for p in test.get("properties", [])}


def argument_matches(actual: str, wanted: str, build: Path) -> bool:
    if not wanted.startswith("{build}/"):
        return actual == wanted
    name = wanted.removeprefix("{build}/")
    path = Path(actual)
    if not path.is_absolute() or Path(os.path.realpath(path.parent)) != build:
        return False
    return path.name == name or (name.endswith(".so") and re.fullmatch(re.escape(name) + r"(\.\d+)+", path.name))


def configured_source(build: Path) -> Path:
    found = re.search(r"^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$", (build / "CMakeCache.txt").read_text(encoding="utf-8"),
                      re.M)
    if not found:
        raise Failure(f"{build}: no CMAKE_HOME_DIRECTORY")
    return Path(os.path.realpath(found[1]))


def check_registration(registration: Registration, test: dict, build: Path) -> list[str]:
    problems = []
    command = list(test.get("command") or [])
    if not command:
        return [f"{registration.name}: no resolved command (is the build tree built?)"]
    source = configured_source(build)
    if not filecmp.cmp(source / "tests" / LAUNCHER.name, LAUNCHER, shallow=False):
        return [f"{registration.name}: {source} has a different launcher than {LAUNCHER}"]
    head = registration.launcher_arguments(str(source / "tests" / LAUNCHER.name))
    actual_head = command[1:1 + len(head)]
    if len(actual_head) == len(head):
        script = head.index("-P") + 1
        actual_head[script] = os.path.realpath(actual_head[script])
    if Path(command[0]).name != "cmake" or actual_head != head:
        problems.append(f"{registration.name}: launcher command {command[:1 + len(head)]} != cmake {head}")
    # Compare the registered values themselves, independent of what is built:
    # a "{build}" argument is that file in the build tree, where a shared
    # library's $<TARGET_FILE> may carry its version suffix (.so.0.1.0).
    inner = command[1 + len(head):]
    wanted = [f"{{build}}/{registration.executable}", *registration.arguments]
    if len(inner) != len(wanted) or not all(argument_matches(a, w, build) for a, w in zip(inner, wanted)):
        problems.append(f"{registration.name}: child command {inner} != {wanted} with {{build}}={build}")
    wanted_props = {"TIMEOUT": registration.timeout}
    if registration.labels:
        wanted_props["LABELS"] = list(registration.labels)
    if registration.resource_lock:
        wanted_props["RESOURCE_LOCK"] = list(registration.resource_lock)
    actual_props = {k: v for k, v in properties(test).items() if k != "WORKING_DIRECTORY"}
    if actual_props != wanted_props:
        problems.append(f"{registration.name}: properties {actual_props} != {wanted_props}")
    if not registration.child_timeout < registration.timeout:
        problems.append(f"{registration.name}: child timeout {registration.child_timeout} s is not below "
                        f"the CTest TIMEOUT {registration.timeout} s")
    return problems


def check_inventory(ctest: str, build: Path, baseline: Path | None = None) -> dict:
    build = build.resolve()
    tests = listing(ctest, build)["tests"]
    summary = check_tests(tests, build, baseline)
    summary["inventory_controls"] = inventory_controls(tests, build)
    return summary


def inventory_controls(tests: list[dict], build: Path) -> int:
    """The checker must reject each single mutation of the real listing."""
    import copy

    def mutated(name: str, change) -> list[dict]:
        changed = copy.deepcopy(tests)
        for test in changed:
            if test["name"] == name:
                change(test)
        return changed

    def add_property(key, value):
        return lambda test: test.setdefault("properties", []).append({"name": key, "value": value})

    def set_property(key, value):
        def change(test):
            test["properties"] = [p for p in test.get("properties", []) if p["name"] != key]
            if value is not None:
                test["properties"].append({"name": key, "value": value})
        return change

    def edit_command(index, value):
        def change(test):
            test["command"][index] = value
        return change

    present = [r for r in REGISTRATIONS if any(t["name"] == r.name for t in tests)]
    cases = [("unrelated PASS_REGULAR_EXPRESSION", mutated(SELF, add_property("PASS_REGULAR_EXPRESSION", ["x"]))),
             ("new WILL_FAIL", mutated(SELF, add_property("WILL_FAIL", True))),
             ("DISABLED", mutated(SELF, add_property("DISABLED", True))),
             ("missing regression", [t for t in tests if t["name"] != SELF])]
    for registration in present:
        name = registration.name
        mode = registration.launcher_arguments("")[0]
        cases += [
            (f"{name}: removed", [t for t in tests if t["name"] != name]),
            (f"{name}: PASS_REGULAR_EXPRESSION", mutated(name, add_property("PASS_REGULAR_EXPRESSION", ["x"]))),
            (f"{name}: WILL_FAIL", mutated(name, add_property("WILL_FAIL", True))),
            (f"{name}: TIMEOUT", mutated(name, set_property("TIMEOUT", registration.timeout + 1))),
            (f"{name}: evidence", mutated(name, edit_command(1, mode + "x"))),
            (f"{name}: unwrapped", mutated(name, lambda test: test.__setitem__(
                "command", test["command"][1 + len(registration.launcher_arguments("")):]))),
            (f"{name}: child argument", mutated(name, edit_command(-1, "other"))),
            (f"{name}: child executable", mutated(name, edit_command(
                1 + len(registration.launcher_arguments("")), str(build / "other_executable")))),
        ]
        for index, argument in enumerate(registration.arguments):
            if argument.startswith("{build}/"):
                position = 2 + len(registration.launcher_arguments("")) + index
                cases += [
                    (f"{name}: argument {index} outside the build tree", mutated(name, edit_command(
                        position, str(Path("/elsewhere") / argument.removeprefix("{build}/"))))),
                    (f"{name}: argument {index} renamed", mutated(name, edit_command(
                        position, str(build / ("x" + argument.removeprefix("{build}/") + ".1"))))),
                ]
        if registration.expected_exit:
            cases.append((f"{name}: expected exit dropped", mutated(name, lambda test: test["command"].remove(
                f"-DEXPECTED_EXIT={registration.expected_exit}"))))
        else:
            cases.append((f"{name}: expected exit 3", mutated(name, lambda test: test["command"].insert(
                2, "-DEXPECTED_EXIT=3"))))
        if registration.labels:
            cases.append((f"{name}: label", mutated(name, set_property("LABELS", None))))
        if registration.resource_lock:
            cases.append((f"{name}: resource lock", mutated(name, set_property("RESOURCE_LOCK", None))))
    accepted = [label for label, listing_ in cases if not _rejects(listing_, build)]
    if accepted:
        raise Failure(f"inventory checker accepted mutated listings: {accepted}")
    return len(cases)


def _rejects(tests: list[dict], build: Path) -> bool:
    try:
        check_tests(tests, build, None)
    except Failure:
        return True
    return False


def check_tests(tests: list[dict], build: Path, baseline: Path | None) -> dict:
    names = [t["name"] for t in tests]
    if len(names) != len(set(names)):
        raise Failure("duplicate CTest names")
    by_name = {t["name"]: t for t in tests}
    problems = []
    for test in tests:
        props = properties(test)
        problems += [f"{test['name']}: has {p}" for p in FORBIDDEN_PROPERTIES if p in props]
        if "WILL_FAIL" in props and test["name"] not in WILL_FAIL_ALLOWED:
            problems.append(f"{test['name']}: has WILL_FAIL")
        if any(Path(a).name == LAUNCHER.name for a in test.get("command") or []) and test["name"] not in BY_NAME:
            problems.append(f"{test['name']}: unexpected launcher registration")
    checked = []
    for registration in REGISTRATIONS:
        enabled = all(cache_on(build, key) for key in registration.requires)
        test = by_name.get(registration.name)
        if (test is not None) != enabled:
            problems.append(f"{registration.name}: registered={test is not None}, configuration enables it={enabled}")
        elif test is not None:
            checked.append(registration.name)
            problems += check_registration(registration, test, build)
    own = (by_name.get(SELF) or {}).get("command") or []
    script = configured_source(build) / "tests" / Path(__file__).name
    if len(own) < 3 or Path(os.path.realpath(own[2])) != script or \
            not filecmp.cmp(script, Path(__file__).resolve(), shallow=False):
        problems.append(f"{SELF} is not registered with this script ({script})")
    comparison = compare_baseline(tests, baseline) if baseline else None
    if comparison:
        problems += comparison.pop("problems")
    if problems:
        raise Failure("effective registration inventory:\n  " + "\n  ".join(problems))
    return {"build": str(build), "tests": len(tests), "launcher_registrations": checked, "baseline": comparison}


def compare_baseline(tests: list[dict], baseline: Path) -> dict:
    """The same configuration before this change: identical names except the
    one added regression, identical properties except the six replaced
    PASS_REGULAR_EXPRESSION values (each must be the recorded original)."""
    old = {t["name"]: t for t in json.loads(baseline.read_text(encoding="utf-8"))["tests"]}
    new = {t["name"]: t for t in tests}
    added, removed = sorted(set(new) - set(old)), sorted(set(old) - set(new))
    problems = [] if (added == [SELF] and not removed) else [f"inventory changed: added {added}, removed {removed}"]

    def comparable(test: dict, drop_regex: bool) -> dict:
        props = properties(test)
        props.pop("WORKING_DIRECTORY", None)  # differs only by build directory
        if drop_regex:
            props.pop("PASS_REGULAR_EXPRESSION", None)
        return props

    for name in sorted(set(old) & set(new)):
        if name in CHANGED and properties(old[name]).get("PASS_REGULAR_EXPRESSION") != [BY_NAME[name].original]:
            problems.append(f"{name}: baseline PASS_REGULAR_EXPRESSION is not the recorded original")
        if comparable(old[name], name in CHANGED) != comparable(new[name], False):
            problems.append(f"{name}: properties changed: {properties(old[name])} -> {properties(new[name])}")
    replaced = sorted(n for n in old if "PASS_REGULAR_EXPRESSION" in properties(old[n]))
    if not set(replaced) <= CHANGED:
        problems.append(f"baseline PASS_REGULAR_EXPRESSION outside the six: {sorted(set(replaced) - CHANGED)}")
    return {"baseline": str(baseline), "baseline_tests": len(old), "added": added, "removed": removed,
            "replaced_pass_regular_expression": replaced, "problems": problems}


# --------------------------------------------------------------------------

def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cmake", default="cmake")
    parser.add_argument("--ctest", default="ctest")
    parser.add_argument("--build", type=Path, help="also check this build tree's effective registrations")
    parser.add_argument("--baseline", type=Path, help="ctest --show-only=json-v1 of the same configuration before")
    parser.add_argument("--inventory-only", action="store_true", help="skip the launcher controls")
    parser.add_argument("--keep", type=Path, help="retain the control project here (must not exist)")
    parser.add_argument("--reproduce-original", type=Path, metavar="DIR",
                        help="only reproduce the original defect, retained in DIR (must not exist)")
    args = parser.parse_args()
    try:
        if args.reproduce_original:
            args.reproduce_original.mkdir(parents=True)
            records = run_project(args.reproduce_original, original_cases(), args.cmake, args.ctest)
            for record in records:
                print(f"{record['case']}: {record['form']}: CTest {record['ctest_status']}")
            original = sum(r["form"] != "launcher" for r in records)
            print(f"ORIGINAL_DEFECT_REPRODUCED {original} original form(s) credited with a wrong exit status; "
                  f"{len(records) - original} corrected form(s) rejected ({tool_version(args.ctest)})")
            return 0
        if not args.inventory_only:
            if args.keep:
                args.keep.mkdir(parents=True)
                keep = args.keep.resolve()
                records = run_project(keep, control_cases(keep), args.cmake, args.ctest)
            else:
                with tempfile.TemporaryDirectory(prefix="run with marker ") as temp:
                    records = run_project(Path(temp), control_cases(Path(temp)), args.cmake, args.ctest)
            direct_keyword_control(args.cmake)
            passing = sum(r["expected"] == "pass" for r in records)
            print(f"LAUNCHER_CONTROLS_ACCEPTED {len(records)} CTest cases ({passing} pass, {len(records) - passing} "
                  f"fail) + 3 direct keyword refusals; {tool_version(args.ctest)}")
        if args.build:
            summary = check_inventory(args.ctest, args.build, args.baseline)
            print(f"REGISTRATION_INVENTORY_ACCEPTED {summary['tests']} tests; launcher registrations: "
                  f"{', '.join(summary['launcher_registrations'])}; {summary['inventory_controls']} mutated "
                  f"listings rejected")
            if summary["baseline"]:
                print(f"BASELINE_COMPARISON_ACCEPTED {json.dumps(summary['baseline'])}")
    except Failure as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
