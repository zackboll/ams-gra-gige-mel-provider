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
The regression's own registration must be exactly the CMakeLists.txt form with
this build's configured Python, CMake, CTest and build directory, so it cannot
silently skip the controls or check another tree.

Modes (see parse_args) are explicit: --build DIR (controls and inventory, the
CTest form), --controls-only, --inventory-only --build DIR (qualification
lanes) and --reproduce-original DIR. No mode, or a combination that would skip
or ignore a requested check, is refused with exit 2 before any work.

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


def cache_value(build: Path, key: str) -> str:
    found = re.search(rf"^{re.escape(key)}:[A-Z]+=(.*)$", (build / "CMakeCache.txt").read_text(encoding="utf-8"),
                      re.M)
    if not found or not found[1]:
        raise Failure(f"{build}: no {key} in CMakeCache.txt")
    return found[1]


SELF_TIMEOUT = 60.0


def expected_self_command(build: Path) -> list[str]:
    """The exact registration in CMakeLists.txt, with this build's configured
    values: `${Python3_EXECUTABLE} -B <source>/tests/run_with_marker_tests.py
    --cmake ${CMAKE_COMMAND} --ctest ${CMAKE_CTEST_COMMAND} --build
    ${CMAKE_BINARY_DIR}`. Any other option (--controls-only, --inventory-only,
    --baseline, --keep, --reproduce-original) would drop or replace a
    required control."""
    # FindPython3 sets ${Python3_EXECUTABLE} from this internal entry, also
    # when the user supplies -DPython3_EXECUTABLE.
    return [cache_value(build, "_Python3_EXECUTABLE"), "-B",
            f"{cache_value(build, 'CMAKE_HOME_DIRECTORY')}/tests/{Path(__file__).name}",
            "--cmake", cache_value(build, "CMAKE_COMMAND"), "--ctest", cache_value(build, "CMAKE_CTEST_COMMAND"),
            "--build", cache_value(build, "CMAKE_CACHEFILE_DIR")]


def check_self(test: dict | None, build: Path) -> list[str]:
    if test is None:
        return [f"{SELF}: not registered"]
    problems = []
    command, wanted = list(test.get("command") or []), expected_self_command(build)
    if command != wanted:
        problems.append(f"{SELF}: command {command} != {wanted}")
    if Path(os.path.realpath(wanted[-1])) != build:
        problems.append(f"{SELF}: CMAKE_CACHEFILE_DIR {wanted[-1]} is not the checked build tree {build}")
    script = Path(os.path.realpath(wanted[2]))
    if not script.is_file() or not filecmp.cmp(script, Path(__file__).resolve(), shallow=False):
        problems.append(f"{SELF}: registered script {script} differs from the running {Path(__file__).resolve()}")
    props = properties(test)
    # CTest runs the test in its own build directory; main() requires that
    # directory to be --build, so a registration naming another tree fails.
    directory = props.pop("WORKING_DIRECTORY", None)
    if directory is None or Path(os.path.realpath(directory)) != build:
        problems.append(f"{SELF}: WORKING_DIRECTORY {directory} is not {build}")
    if props != {"TIMEOUT": SELF_TIMEOUT}:
        problems.append(f"{SELF}: properties {props} != {{'TIMEOUT': {SELF_TIMEOUT}}}")
    return problems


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
    cases += self_mutations(tests, build, mutated, set_property)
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


def self_mutations(tests: list[dict], build: Path, mutated, set_property) -> list[tuple[str, list[dict]]]:
    """Single changes to run_with_marker_contract's own registration, each of
    which would weaken or misdirect the controls it is responsible for."""
    wanted = expected_self_command(build)
    python, script, cmake, ctest = wanted[0], wanted[2], wanted[4], wanted[6]
    other_build = str(build.parent / (build.name + "-other"))

    def command(new: list[str]):
        return lambda test: test.__setitem__("command", list(new))

    def without(option: str) -> list[str]:
        index = wanted.index(option)
        return wanted[:index] + wanted[index + 2:]

    def replaced(old: str, new: str) -> list[str]:
        return [new if argument == old else argument for argument in wanted]

    variants = [
        ("no-op: no arguments after the script", wanted[:3]),
        ("missing --build", without("--build")),
        ("launcher controls dropped (--inventory-only)", [*wanted[:3], "--inventory-only", *wanted[3:]]),
        ("inventory dropped (--controls-only)", [*wanted[:3], "--controls-only", *wanted[3:7]]),
        ("launcher controls dropped (--reproduce-original)",
         [*wanted[:3], "--reproduce-original", str(build / "original")]),
        ("unexpected --baseline", [*wanted, "--baseline", str(build / "baseline.json")]),
        ("unexpected --keep", [*wanted, "--keep", str(build / "keep")]),
        ("unexpected positional argument", [*wanted, "extra"]),
        ("build directory elsewhere", replaced(wanted[-1], other_build)),
        ("build directory relative", replaced(wanted[-1], ".")),
        ("missing --cmake", without("--cmake")),
        ("missing --ctest", without("--ctest")),
        ("CMake not the configured one", replaced(cmake, "cmake")),
        ("CTest not the configured one", replaced(ctest, str(Path(ctest).parent / "other" / "ctest"))),
        ("--cmake and --ctest swapped", [*wanted[:4], ctest, "--ctest", cmake, *wanted[7:]]),
        ("Python not the configured one", replaced(python, "/usr/bin/env")),
        ("-B dropped", [wanted[0], *wanted[2:]]),
        ("script from another checkout", replaced(script, "/elsewhere/tests/" + Path(script).name)),
        ("another script", replaced(script, str(Path(script).with_name("gentl_isolation_tests.py")))),
    ]
    cases = [(f"{SELF}: {label}", mutated(SELF, command(new))) for label, new in variants]
    cases += [(f"{SELF}: TIMEOUT", mutated(SELF, set_property("TIMEOUT", SELF_TIMEOUT + 60))),
              (f"{SELF}: TIMEOUT removed", mutated(SELF, set_property("TIMEOUT", None))),
              (f"{SELF}: extra LABELS", mutated(SELF, set_property("LABELS", ["slow"]))),
              (f"{SELF}: WORKING_DIRECTORY elsewhere", mutated(SELF, set_property("WORKING_DIRECTORY", other_build))),
              (f"{SELF}: WORKING_DIRECTORY removed", mutated(SELF, set_property("WORKING_DIRECTORY", None)))]
    return cases


def cli_controls() -> tuple[int, int]:
    """Each refused invocation must exit 2 with its reason before any work,
    creating no directory and running no CTest; valid ones parse to their
    mode. Runs the script itself as a child, exactly as CTest would."""
    with tempfile.TemporaryDirectory(prefix="run with marker cli ") as temp:
        root = Path(temp)
        build, baseline, existing = root / "build", root / "baseline.json", root / "existing"
        build.mkdir()
        existing.mkdir()
        (build / "CMakeCache.txt").write_text("", encoding="utf-8")
        baseline.write_text("{}", encoding="utf-8")
        new, other = root / "new", root / "other"
        b, j, n, o = str(build), str(baseline), str(new), str(other)
        refused = [
            # No-op or missing --build: a requested check would silently not run.
            ([], "no mode"),
            (["--cmake", "cmake", "--ctest", "ctest"], "no mode"),
            (["--keep", n], "no mode"),
            (["--inventory-only"], "--inventory-only requires --build"),
            (["--baseline", j], "--baseline requires --build"),
            (["--inventory-only", "--baseline", j], "--inventory-only requires --build"),
            (["--baseline", j, "--keep", n], "--baseline requires --build"),
            # Incompatible modes, or an option the mode would ignore.
            (["--controls-only", "--inventory-only", "--build", b], "are different modes"),
            (["--inventory-only", "--reproduce-original", n, "--build", b], "are different modes"),
            (["--controls-only", "--build", b], "--build would be ignored"),
            (["--controls-only", "--baseline", j], "--baseline would be ignored"),
            (["--inventory-only", "--build", b, "--keep", n], "--keep would be ignored"),
            (["--inventory-only", "--build", b, "--cmake", "cmake"], "--cmake would be ignored"),
            (["--reproduce-original", n, "--build", b], "--build would be ignored"),
            (["--reproduce-original", n, "--baseline", j], "--baseline would be ignored"),
            (["--reproduce-original", n, "--keep", o], "--keep would be ignored"),
            # A repeated option would replace the earlier value.
            (["--build", b, "--build", o], "--build given more than once"),
            (["--inventory-only", "--inventory-only", "--build", b], "--inventory-only given more than once"),
            # Invalid paths, abbreviations and extra arguments.
            (["--build", o], "not a configured CMake build tree"),
            (["--build", b, "--baseline", str(other / "missing.json")], "no such file"),
            (["--controls-only", "--keep", str(existing)], "already exists"),
            (["--reproduce-original", str(existing)], "already exists"),
            (["--inventory", "--build", b], "unrecognized arguments"),
            (["--build", b, "extra"], "unrecognized arguments"),
        ]
        # A build tree of this project, as CTest's working directory: only the
        # registered --build form may run there.
        project = root / "project build"
        project.mkdir()
        (project / "CMakeCache.txt").write_text(f"CMAKE_HOME_DIRECTORY:INTERNAL={ROOT}\n", encoding="utf-8")
        in_tree = "mode refused in a build tree of this project"
        refused += [(["--controls-only"], in_tree), (["--inventory-only", "--build", b], in_tree),
                    (["--reproduce-original", n], in_tree)]
        problems = []
        for argv, reason in refused:
            cwd = project if reason == in_tree else root
            try:
                run = subprocess.run([sys.executable, "-B", str(Path(__file__).resolve()), *argv], capture_output=True,
                                     text=True, check=False, timeout=10, cwd=cwd)
            except subprocess.TimeoutExpired:
                problems.append(f"{argv}: accepted and started work")
                continue
            flat = re.sub(r"\s+", " ", run.stderr)
            if run.returncode != 2 or reason not in flat:
                problems.append(f"{argv}: exit {run.returncode}, want 2 with {reason!r}: {flat[-300:]}")
            if sorted(p.name for p in root.iterdir()) != ["baseline.json", "build", "existing", "project build"] or \
                    any(existing.iterdir()) or [p.name for p in build.iterdir()] != ["CMakeCache.txt"] or \
                    [p.name for p in project.iterdir()] != ["CMakeCache.txt"]:
                problems.append(f"{argv}: created files before refusing")
        accepted = [(["--controls-only"], "controls"), (["--controls-only", "--keep", n, "--cmake", "c"], "controls"),
                    (["--build", b], "controls+inventory"),
                    (["--build", b, "--baseline", j, "--keep", n], "controls+inventory"),
                    (["--inventory-only", "--build", b], "inventory"),
                    (["--inventory-only", "--build", b, "--baseline", j, "--ctest", "ctest"], "inventory"),
                    (["--reproduce-original", n, "--cmake", "cmake", "--ctest", "ctest"], "reproduce-original")]
        for argv, mode in accepted:
            parsed = parse_args(argv, cwd=root).mode
            if parsed != mode:
                problems.append(f"{argv}: mode {parsed}, want {mode}")
        if problems:
            raise Failure("command-line controls:\n  " + "\n  ".join(problems))
        return len(refused), len(accepted)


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
    problems += check_self(by_name.get(SELF), build)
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

class Once(argparse.Action):
    """Each option may be given at most once: argparse would otherwise let a
    repeated option silently replace the earlier value."""

    def __init__(self, *args, flag: bool = False, **kwargs):
        if flag:
            kwargs.update(nargs=0, default=False)
        self.flag = flag
        super().__init__(*args, **kwargs)

    def __call__(self, parser, namespace, values, option_string=None):
        given = vars(namespace).setdefault("_given", set())
        if self.dest in given:
            parser.error(f"{option_string} given more than once")
        given.add(self.dest)
        setattr(namespace, self.dest, True if self.flag else values)


# Mode option -> (mode, options it uses, whether --build is required). Every
# mode is explicit, so a registration that drops --build or a mode option
# fails closed instead of quietly running fewer checks.
MODES = {
    None: ("controls+inventory", {"build", "baseline", "keep", "cmake", "ctest"}, True),
    "controls_only": ("controls", {"keep", "cmake", "ctest"}, False),
    "inventory_only": ("inventory", {"build", "baseline", "ctest"}, True),
    "reproduce_original": ("reproduce-original", {"cmake", "ctest"}, False),
}


def parse_args(argv: list[str], cwd: Path | None = None) -> argparse.Namespace:
    """Exactly one execution mode; a combination that would skip or ignore a
    requested check is refused (exit 2) before any work starts:

      controls+inventory   --build DIR [--baseline JSON] [--keep DIR]   (the CTest form; run in DIR)
      controls             --controls-only [--keep DIR]
      inventory            --inventory-only --build DIR [--baseline JSON]
      reproduce-original   --reproduce-original DIR
    --cmake/--ctest are accepted where the mode uses them.
    """
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter,
                                     allow_abbrev=False)
    parser.add_argument("--cmake", action=Once, default="cmake")
    parser.add_argument("--ctest", action=Once, default="ctest")
    parser.add_argument("--build", action=Once, type=Path, help="also check this build tree's effective registrations")
    parser.add_argument("--baseline", action=Once, type=Path,
                        help="with --build: ctest --show-only=json-v1 of the same configuration before")
    parser.add_argument("--controls-only", action=Once, flag=True,
                        help="run only the command-line and launcher controls (no build tree)")
    parser.add_argument("--inventory-only", action=Once, flag=True,
                        help="with --build: check only the inventory, skipping the launcher controls")
    parser.add_argument("--keep", action=Once, type=Path, help="retain the control project here (must not exist)")
    parser.add_argument("--reproduce-original", action=Once, type=Path, metavar="DIR",
                        help="only reproduce the original defect, retained in DIR (must not exist)")
    args = parser.parse_args(argv)
    given = vars(args).pop("_given", set())

    def options(dests) -> str:
        return ", ".join("--" + d.replace("_", "-") for d in sorted(dests))

    selected = given & set(MODES)
    if len(selected) > 1:
        parser.error(f"{options(selected)} are different modes; give one")
    if not selected and args.build is None:
        parser.error(("--baseline requires --build: without it the comparison would be skipped"
                      if args.baseline is not None else
                      "no mode: give --build DIR, --controls-only, --inventory-only --build DIR or "
                      "--reproduce-original DIR"))
    option = next(iter(selected), None)
    args.mode, allowed, needs_build = MODES[option]
    if needs_build and args.build is None:
        parser.error(f"--{option.replace('_', '-')} requires --build: without it nothing would be checked")
    extra = given - allowed - {option}
    if extra:
        parser.error(f"{options(extra)} would be ignored in {args.mode} mode")
    # CTest runs the registration in its build tree. There, only the CTest
    # form may run, so a registration edited to --controls-only,
    # --inventory-only or --reproduce-original cannot skip this tree's checks.
    cwd = Path.cwd() if cwd is None else cwd
    here = cwd / "CMakeCache.txt"
    if args.mode != "controls+inventory" and here.is_file() and re.search(
            rf"^CMAKE_HOME_DIRECTORY:INTERNAL=({re.escape(str(ROOT))}|{re.escape(os.path.realpath(ROOT))})/?$",
            here.read_text(encoding="utf-8", errors="replace"), re.M):
        parser.error(f"{args.mode} mode refused in a build tree of this project ({cwd}); "
                     f"only the registered --build form runs here")
    # Paths are checked before any work, so a refused invocation creates nothing.
    if args.build is not None and not (args.build / "CMakeCache.txt").is_file():
        parser.error(f"--build {args.build}: not a configured CMake build tree (no CMakeCache.txt)")
    if args.baseline is not None and not args.baseline.is_file():
        parser.error(f"--baseline {args.baseline}: no such file")
    for option, path in (("--keep", args.keep), ("--reproduce-original", args.reproduce_original)):
        if path is not None and (path.exists() or path.is_symlink()):
            parser.error(f"{option} {path}: already exists")
    return args


def main() -> int:
    args = parse_args(sys.argv[1:])
    try:
        if args.mode == "reproduce-original":
            args.reproduce_original.mkdir(parents=True)
            records = run_project(args.reproduce_original, original_cases(), args.cmake, args.ctest)
            for record in records:
                print(f"{record['case']}: {record['form']}: CTest {record['ctest_status']}")
            original = sum(r["form"] != "launcher" for r in records)
            print(f"ORIGINAL_DEFECT_REPRODUCED {original} original form(s) credited with a wrong exit status; "
                  f"{len(records) - original} corrected form(s) rejected ({tool_version(args.ctest)})")
            return 0
        if args.mode == "controls+inventory":
            # The CTest form. It must run in the tree it checks: a registration
            # whose --build names another configured tree would otherwise
            # check that tree's (correct) registrations instead of its own.
            # Its own registration is checked first, before the slower
            # controls, so a weakened registration fails with that reason.
            build = args.build.resolve()
            if Path.cwd().resolve() != build:
                raise Failure(f"controls+inventory mode runs in the build tree it checks (CTest's working "
                              f"directory); working directory {Path.cwd()} is not --build {build}")
            # List with the tree's configured CTest, not --ctest: a registration
            # passing the wrong tools must fail as a registration mismatch,
            # not as an unrelated tool error.
            configured = {"--cmake": cache_value(build, "CMAKE_COMMAND"),
                          "--ctest": cache_value(build, "CMAKE_CTEST_COMMAND")}
            own = [t for t in listing(configured["--ctest"], build)["tests"] if t["name"] == SELF]
            problems = check_self(own[0] if own else None, build)
            # This invocation must be the registered one too (also when run by
            # hand in the build tree), so its controls use the configured tools.
            problems += [f"invocation {option} {given} is not the configured {configured[option]}"
                         for option, given in (("--cmake", args.cmake), ("--ctest", args.ctest))
                         if given != configured[option]]
            if problems:
                raise Failure("own registration:\n  " + "\n  ".join(problems))
            print(f"SELF_REGISTRATION_ACCEPTED {build}")
        if args.mode in ("controls", "controls+inventory"):
            refused, accepted = cli_controls()
            print(f"CLI_CONTROLS_ACCEPTED {refused} invocations refused before any work; {accepted} valid "
                  f"invocations parsed to their mode")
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
        if args.mode in ("controls+inventory", "inventory"):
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
