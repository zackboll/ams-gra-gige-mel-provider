#!/usr/bin/env python3
"""Complete unsuppressed Aravis software TSan qualification matrix (GIGE-MEL-QA-004).

One complete matrix: every target of instrumented_tsan_lane.SOFTWARE_TARGETS,
exactly once, serially, through the UNCHANGED runner CLI
(scripts/instrumented_tsan_lane.py) and its fixed executable/mode contracts.
This script defines no target, executable or mode of its own and accepts no
caller-selected command or target subset.

  run      check the build tree, run the matrix into a FRESH evidence
           directory, independently accept every record, then write
           matrix-summary.json/.md and MANIFEST.sha256; exit 0 only when every
           required target passed (15/15 since GIGE-MEL-DEPLOY-005)
  verify   check a (downloaded) evidence directory against its manifest
  summary  print the Markdown job summary of an evidence directory
  list     print the fixed plan (target, CTest registration, executable, mode)

Acceptance does not rely on the runner's verdict alone. That verdict is
necessary but not sufficient. Any of the following fails the matrix: a
nonzero runner exit; a non-PASS or stale record; incomplete process cleanup;
unretained requested evidence; unapproved runtime flags or dependencies;
retained output that fails the target's output contract; any sanitizer
diagnostic in retained output; missing E3 native-child or selected-timing
analyzer evidence; a missing or duplicate target result.

Adding a software Aravis CTest registration to cmake/GigeMelAravis.cmake
requires a fixed runner contract in SOFTWARE_TARGETS and a CTEST_EQUIVALENTS
entry. Until both exist, `run` refuses the build tree (registration mismatch)
and the lane guard test fails. GIGE-MEL-DEPLOY-003-R1 adds one registration
made in CMakeLists.txt (native_deployment_image_agreements, listed in
lane.CTEST_SOURCES), so the qualified build also enables the test-only native
factory (GIGE_MEL_BUILD_NATIVE_FACTORY=ON, never its installation).
DEPLOY-005 adds the distinct native qualification factory and its delivery target.
"""

from __future__ import annotations

import argparse
import datetime
import json
import os
from pathlib import Path
import platform
import re
import shutil
import stat
import subprocess
import tempfile
import sys
import time
from typing import Callable

sys.path.insert(0, str(Path(__file__).resolve().parent))
import instrumented_tsan_lane as lane  # noqa: E402

REPOSITORY = Path(__file__).resolve().parents[1]
RUNNER = Path(lane.__file__).resolve()
SCHEMA = "gige-mel-qa004-matrix/1"
SUMMARY = "matrix-summary.json"
REPORT = "matrix-summary.md"
MANIFEST = "MANIFEST.sha256"
TARGET_DIR = "targets"

CONTRACTS = {c.name: c for c in lane.SOFTWARE_TARGETS}
TARGETS = tuple(c.name for c in lane.SOFTWARE_TARGETS)
CTEST_FOR = {target: ctest for ctest, target in lane.CTEST_EQUIVALENTS.items()}
# The qualified software configuration (CMake booleans).
REQUIRED_CACHE = (("BUILD_TESTING", True), ("GIGE_MEL_BUILD_ARAVIS", True), ("GIGE_MEL_BUILD_PLEORA", False),
                  ("GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE", True), ("GIGE_MEL_ARAVIS_HARDWARE_TESTS", False),
                  # GIGE-MEL-DEPLOY-003-R1: the test-only native factory build
                  # (never its installation with instrumented SDK libraries).
                  ("GIGE_MEL_BUILD_NATIVE_FACTORY", True), ("GIGE_MEL_INSTALL_NATIVE_FACTORY", False),
                  ("GIGE_MEL_BUILD_NATIVE_QUALIFICATION", True))
SUPPRESSION_UNITS = ("tsan_uninstrumented_sdk.cpp", "tsan_gige_loopback_sdk.cpp")
E3_OBJECT = "CMakeFiles/aravis_gige_loopback_contract_tests.dir/tests/aravis_gige_loopback_contract.cpp.o"
# The runner receives ONLY these inherited variables. Everything else is
# withheld: an inherited TSAN_OPTIONS (the ordinary hosted TSan job sets
# one), every loader/sanitizer override, and any credential. The runner sets
# its single approved reporting configuration itself and still rejects any
# override it is given.
ENVIRONMENT_ALLOWLIST = ("PATH", "HOME", "LANG", "LC_ALL", "LC_CTYPE", "TMPDIR", "USER", "LOGNAME")
OUTER_MARGIN = 180  # seconds beyond a target's own deadline (admission, cleanup, analyzer, retention)
MINIMUM_TARGET_SECONDS = 30  # a target is not started with less than this left before the matrix deadline
E3_NATIVE_ROLES = tuple(role for role, *_ in lane.E3_DIRECT) + tuple(lane.E3_COLLECTED)
E3_ORCHESTRATION_ROLES = ("collect", "collect-existing-output", "verify-offline")
ANALYZER_PREFIX = "Selected observer/analyzer: 3 reports validated"
ANALYZER_OUTPUTS = ("selected.jsonl", "zero.jsonl", "missing.jsonl")
SOCKET_AUDIT = "PASS S  socket audit: documented wildcard discovery listener; unrelated wildcard rejected"


class MatrixError(RuntimeError):
    """The matrix cannot be run, or its evidence cannot be trusted."""


# --------------------------------------------------------------------------
# Fixed plan and build-tree checks
# --------------------------------------------------------------------------

def plan(build: Path) -> list[tuple[str, Path]]:
    """(target, executable) for every required target, in declared order."""
    if len(set(TARGETS)) != len(TARGETS) or set(TARGETS) != set(lane.CTEST_EQUIVALENTS.values()):
        raise MatrixError("SOFTWARE_TARGETS and CTEST_EQUIVALENTS disagree")
    return [(name, build / CONTRACTS[name].executable) for name in TARGETS]


def registered_in(source: str, relative: str) -> bool:
    """SOURCE (absolute, from CTest's backtrace graph) is the project file RELATIVE."""
    source = source.replace("\\", "/")
    return source == relative or source.endswith("/" + relative)


def unwrap_launcher(name: str, command: list[str]) -> list[str]:
    """GIGE-MEL-QA-PASS-REGEX: a registration in lane.CTEST_LAUNCHED must run
    exactly `cmake -DMARKER=<completion> -DCHILD_TIMEOUT=<n> -P
    <repository>/tests/run_with_marker.cmake -- <command>`, with the target's
    own completion line and default expected exit 0; any other registration
    must not use the launcher. Returns the inner command."""
    launched = any(Path(argument).name == Path(lane.CTEST_LAUNCHER).name for argument in command)
    if name not in lane.CTEST_LAUNCHED:
        if launched:
            raise MatrixError(f"{name}: unexpected launcher registration {command}")
        return command
    contract = CONTRACTS[lane.CTEST_EQUIVALENTS[name]]
    expected = [f"-DMARKER={contract.completion}", f"-DCHILD_TIMEOUT={lane.CTEST_LAUNCHED[name]}", "-P",
                os.path.realpath(REPOSITORY / lane.CTEST_LAUNCHER), "--"]
    head = command[1:6]
    if len(head) == 5:
        head[3] = os.path.realpath(head[3])
    if not command or Path(command[0]).name != "cmake" or head != expected:
        raise MatrixError(f"{name}: CTest command {command} is not the fail-closed launcher form {expected}")
    return command[6:]


def check_registrations(ctest: dict, build: Path | None = None) -> dict[str, list[str]]:
    """The build tree's software Aravis CTest registrations (every one made in
    cmake/GigeMelAravis.cmake, plus the DEPLOY-003-R1 native factory
    registration made in CMakeLists.txt) must be exactly CTEST_EQUIVALENTS,
    each running its contract's executable, mode and fixed build-relative
    arguments (inside the fail-closed launcher for lane.CTEST_LAUNCHED).
    Returns registration -> command."""
    graph = ctest.get("backtraceGraph", {})
    files, nodes = graph.get("files", []), graph.get("nodes", [])
    registered: dict[str, list[str]] = {}
    for test in ctest.get("tests", []):
        try:
            source = files[nodes[test["backtrace"]]["file"]]
        except (KeyError, IndexError, TypeError):
            continue
        name = test.get("name")
        # A registration counts only from its declared file: a CTEST_SOURCES
        # name made anywhere else is not the qualified registration.
        if registered_in(source, lane.ctest_source(name)) and (
                name in lane.CTEST_SOURCES or registered_in(source, lane.ARAVIS_CMAKE)):
            if name in registered:
                raise MatrixError(f"CTest registration {name} appears twice")
            registered[name] = list(test.get("command") or [])
    if set(registered) != set(lane.CTEST_EQUIVALENTS):
        missing = sorted(set(lane.CTEST_EQUIVALENTS) - set(registered))
        extra = sorted(set(registered) - set(lane.CTEST_EQUIVALENTS))
        raise MatrixError(f"software Aravis CTest registrations differ from CTEST_EQUIVALENTS: "
                          f"not registered {missing}, registered without a fixed runner target {extra}")
    for name, registration in registered.items():
        contract = CONTRACTS[lane.CTEST_EQUIVALENTS[name]]
        command = unwrap_launcher(name, registration)
        if command and Path(command[0]).name == contract.executable:
            fixed = len(contract.arguments)
            if command[1:1 + fixed] != list(contract.arguments) or len(command) != 1 + fixed + len(
                    contract.build_arguments):
                raise MatrixError(f"{name}: CTest arguments {command[1:]} != runner {list(contract.arguments)} "
                                  f"+ build {list(contract.build_arguments)}")
            if contract.build_arguments:
                if build is None:
                    raise MatrixError(f"{name}: build-relative arguments cannot be checked without the build tree")
                wanted = [os.path.realpath(build / relative) for relative in contract.build_arguments]
                actual = [os.path.realpath(argument) for argument in command[1 + fixed:]]
                if actual != wanted:
                    raise MatrixError(f"{name}: CTest build arguments {actual} != runner {wanted}")
        elif not (command and contract.post_validation and Path(command[-1]).name == contract.executable):
            raise MatrixError(f"{name}: CTest command {command} does not run {contract.executable}")
    return registered


def link_inputs(ninja: str, executable: str) -> list[str]:
    match = re.search(rf"^build {re.escape(executable)}: CXX_EXECUTABLE_LINKER\S* ([^|\n]*)", ninja, re.M)
    if not match:
        raise MatrixError(f"no link statement for {executable} in build.ninja")
    return match[1].split()


def compile_defines(ninja: str, obj: str) -> str:
    match = re.search(rf"^build {re.escape(obj)}: .*\n((?:  .*\n)*)", ninja, re.M)
    if not match:
        raise MatrixError(f"no compile statement for {obj} in build.ninja")
    defines = re.search(r"^  DEFINES = (.*)$", match[1], re.M)
    return defines[1] if defines else ""


def cmake_bool(value: str | None) -> bool | None:
    if value is None:
        return None
    return value.strip().upper() in ("ON", "TRUE", "YES", "Y", "1")


def ctest_listing(build: Path) -> dict:
    listed = subprocess.run(["ctest", "--test-dir", str(build), "--show-only=json-v1"], capture_output=True,
                            text=True, check=False)
    if listed.returncode != 0:
        raise MatrixError(f"ctest --show-only failed: {listed.stderr.strip()[:200]}")
    return json.loads(listed.stdout)


def check_build(build: Path, prefix: Path, ctest: dict | None = None) -> dict:
    """The qualified software configuration, checked before anything runs.
    The runner then admits each executable itself (instrumentation, hooks,
    up-to-date build, dependencies from the instrumented prefix)."""
    cache = lane.read_cache(build)
    wrong = [f"{key}={cache.get(key)!r}" for key, want in REQUIRED_CACHE if cmake_bool(cache.get(key)) is not want]
    if cache.get("GIGE_MEL_SANITIZERS") != "thread":
        wrong.append(f"GIGE_MEL_SANITIZERS={cache.get('GIGE_MEL_SANITIZERS')!r}")
    if os.path.realpath(cache.get("GIGE_MEL_ARAVIS_PREFIX", "") or "/nonexistent") != os.path.realpath(prefix):
        wrong.append(f"GIGE_MEL_ARAVIS_PREFIX={cache.get('GIGE_MEL_ARAVIS_PREFIX')!r} is not {prefix}")
    if wrong:
        raise MatrixError("build tree is not the qualified software configuration: " + "; ".join(wrong))
    ninja = (build / "build.ninja").read_text(encoding="utf-8", errors="replace")
    executables = sorted({c.executable for c in lane.SOFTWARE_TARGETS})
    for executable in executables:
        if not (build / executable).is_file():
            raise MatrixError(f"required executable not built: {build / executable}")
        linked = [i for i in link_inputs(ninja, executable) if any(u in i for u in SUPPRESSION_UNITS)]
        if linked:
            raise MatrixError(f"{executable} links an Aravis suppression unit: {linked}")
    compiled = sorted(u for u in SUPPRESSION_UNITS if re.search(rf"^build \S*{re.escape(u)}\.o:", ninja, re.M))
    if compiled:
        raise MatrixError(f"Aravis suppression unit(s) compiled in the qualification build: {compiled}")
    defines = compile_defines(ninja, E3_OBJECT)
    if "GIGE_LOOPBACK_UNSUPPRESSED_SOFTWARE=1" not in defines or "GIGE_EVIDENCE_TSAN" in defines:
        raise MatrixError("E3 is not built without its child suppression file (GIGE_LOOPBACK_UNSUPPRESSED_SOFTWARE)")
    for relative in sorted({a for c in lane.SOFTWARE_TARGETS for a in c.build_arguments}):
        if not (build / relative).exists():
            raise MatrixError(f"required build artifact not built: {build / relative}")
    registered = check_registrations(ctest_listing(build) if ctest is None else ctest, build)
    return {"build_tree": str(build), "build_type": cache.get("CMAKE_BUILD_TYPE", ""),
            "cxx_compiler": cache.get("CMAKE_CXX_COMPILER", ""), "sanitizers": "thread",
            "options": {key: cache.get(key) for key, _ in REQUIRED_CACHE},
            "aravis_prefix": cache.get("GIGE_MEL_ARAVIS_PREFIX"),
            "aravis_version": cache.get("GIGE_MEL_ARAVIS_VERSION"), "executables": executables,
            "suppression_units_linked": 0, "e3_child_suppression_file": False,
            "ctest_registrations": sorted(registered)}


# --------------------------------------------------------------------------
# Independent acceptance of one runner record
# --------------------------------------------------------------------------

def read_text(path: Path) -> str | None:
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return None


def diagnostic_lines(text: str) -> list[str]:
    return [line for line in lane.without_flag_dumps(text).splitlines() if lane.DIAGNOSTIC.search(line)]


def check_libraries(where: str, libraries, required, prefix: Path, digests: dict, problems: list) -> None:
    expected_dir = os.path.realpath(prefix / "lib")
    if not isinstance(libraries, dict) or not libraries:
        problems.append(f"{where}: no loaded-dependency evidence")
        return
    for name in required:
        if name not in libraries:
            problems.append(f"{where}: {name} not evidenced as loaded")
    for name, entry in libraries.items():
        if not isinstance(entry, dict) or os.path.dirname(str(entry.get("path", ""))) != expected_dir:
            problems.append(f"{where}: {name} not loaded from the instrumented prefix")
        elif entry.get("sha256") != digests.get(name):
            problems.append(f"{where}: {name} fingerprint differs from PROVENANCE.txt")


def check_runtime(where: str, evidence: dict, runtime: str, problems: list) -> None:
    """The approved runtime reporting configuration of one native process."""
    if (evidence.get("tsan_runtime") or {}).get("path") != runtime:
        problems.append(f"{where}: TSan runtime is not the PROVENANCE runtime {runtime}")
    hooks = evidence.get("hook_bindings")
    if not hooks or set(hooks.values()) != {runtime}:
        problems.append(f"{where}: runtime hook bindings not evidenced as the TSan runtime's own")
    if evidence.get("effective_flags") != lane.EXPECTED_FLAGS:
        problems.append(f"{where}: effective TSan flags are not the approved unsuppressed reporting set")


def accept(target: str, record: dict | None, runner_rc, runner_output: str, log: Path, executable: Path,
           prefix: Path, digests: dict, stale: bool = False) -> dict:
    """Independent acceptance of ONE target from its runner exit status, the
    runner's output, its JSON record and the retained evidence. The result's
    'accepted' is True only when no problem was found."""
    contract = CONTRACTS[target]
    problems: list[str] = []
    result: dict = {"target": target, "ctest": CTEST_FOR[target], "executable": contract.executable,
                    "arguments": list(contract.arguments), "runner_returncode": runner_rc,
                    "verdict": None, "stage": None, "seconds": None, "sanitizer_diagnostics": None,
                    "cleanup_complete": False, "retention_complete": False, "problems": problems}
    if runner_rc != 0:
        problems.append(f"runner rejected the target (exit {runner_rc})")
    if f"PASS: {target}: " not in runner_output:
        problems.append("runner did not report PASS for this target")
    if stale:
        problems.append("record predates this matrix execution (stale evidence)")
    if not isinstance(record, dict):
        problems.append("no JSON evidence record")
        result["accepted"] = False
        return result
    result.update(verdict=record.get("verdict"), stage=record.get("stage"), seconds=record.get("seconds"),
                  reason=record.get("reason"))
    if record.get("target") != target or record.get("negative_control") is not False:
        problems.append(f"record is for {record.get('target')!r}, not the required target")
    if (record.get("verdict"), record.get("stage")) != ("PASS", "complete"):
        problems.append(f"record verdict {record.get('verdict')} at stage {record.get('stage')}")
    if (record.get("executable") or {}).get("path") != os.path.realpath(executable):
        problems.append("record does not name the planned executable")
    if record.get("tsan_options") != lane.TSAN_OPTIONS:
        problems.append("record does not carry the runner's approved reporting configuration")
    if record.get("path_markers") != dict(contract.path_markers) or record.get("completion") != contract.completion:
        problems.append("record does not carry the target's fixed output contract")
    cleanup = record.get("cleanup") or {}
    result["cleanup_complete"] = cleanup.get("complete") is True and not cleanup.get("survivors")
    if not result["cleanup_complete"]:
        problems.append("process cleanup not recorded as complete")
    if contract.udp_3956 and record.get("udp_3956_after") != []:
        problems.append("UDP 3956 not recorded as free after the run")
    retention = record.get("retention") or {}
    result["retention_complete"] = (retention.get("complete") is True and not retention.get("errors")
                                    and retention.get("log") == str(log)
                                    and retention.get("work_area") == "removed"
                                    and Path(f"{log}.children").is_dir())
    if not result["retention_complete"]:
        problems.append(f"requested evidence not completely retained: {retention.get('errors') or retention}")
    runtime = digests.get("tsan-runtime", "")
    check_runtime("root", record, runtime, problems)
    check_libraries("root", record.get("libraries"), contract.libraries, prefix, digests, problems)
    if contract.required_project_objects:
        result["project_objects"] = check_project_objects(contract, record, executable, problems)

    # Retained output: the target's output contract is re-checked from the
    # retained bytes, not taken from the runner's conclusion.
    outputs = {"root": read_text(log)}
    if outputs["root"] is None:
        problems.append("retained root output missing")
    else:
        try:
            flags, rest = lane.split_flags(outputs["root"])
            lane.verify_flags(flags)
            lane.verify_output(record.get("returncode"), rest, contract)
        except lane.LaneError as error:
            problems.append(f"retained output fails the target contract: {error}")
        if not Path(f"{log}.ld.{record.get('pid')}").is_file():
            problems.append("retained loader trace of the root process missing")
    if contract.children == "e3":
        result["e3"] = check_e3(record, log, prefix, digests, problems, outputs)
    if contract.post_validation == "selected-timing":
        result["analyzer"] = check_analyzer(record, log, problems)
    if contract.children == "e3":
        markers = [m for m, _ in contract.path_markers]
        result["loopback"] = {"transport_scenarios": len([m for m in markers if m != SOCKET_AUDIT]),
                              "socket_audit": SOCKET_AUDIT in markers}
        if result["loopback"] != {"transport_scenarios": 20, "socket_audit": True}:
            problems.append(f"full loopback contract is not 20 scenarios plus the socket audit: {result['loopback']}")
    found = [line for text in outputs.values() if text is not None for line in diagnostic_lines(text)]
    result["sanitizer_diagnostics"] = len(found)
    if found:
        problems.append(f"{len(found)} sanitizer/runtime diagnostic line(s): {found[0].strip()[:160]}")
    result["accepted"] = not problems
    return result


def check_project_objects(contract, record: dict, executable: Path, problems: list) -> dict:
    """GIGE-MEL-DEPLOY-003-R1: the exact build-relative arguments the runner
    passed, and every required dynamically loaded project object (provider
    DSO and test-only profile modules) evidenced as loaded once from the
    admitted build tree with TSan instrumentation evidence."""
    build = Path(os.path.realpath(executable)).parent
    root = str(build) + os.sep
    wanted = [os.path.realpath(build / relative) for relative in contract.build_arguments]
    if record.get("build_arguments") != wanted:
        problems.append(f"record does not carry the fixed build arguments {wanted}")
    loaded = record.get("required_project_objects") or {}
    audited = (record.get("loaded_objects") or {}).get("project_objects") or {}
    summary = {}
    for name in contract.required_project_objects:
        entry = loaded.get(name) or {}
        path = str(entry.get("path") or "")
        if (not path.startswith(root) or not Path(path).name.startswith(name) or not entry.get("project_units")
                or not entry.get("sha256") or path not in audited):
            problems.append(f"required project object {name} not evidenced as an instrumented build-tree object")
        summary[name] = {"path": path, "sha256": entry.get("sha256"), "project_units": entry.get("project_units")}
    return summary


def check_e3(record: dict, log: Path, prefix: Path, digests: dict, problems: list, outputs: dict) -> dict:
    """All 11 native diagnostic invocations and all 3 Python orchestration
    invocations, each with its own retained evidence."""
    children = record.get("children") or {}
    native, orchestration = children.get("native") or [], children.get("orchestration") or []
    summary = {"native_children": len(native), "orchestration_children": len(orchestration),
               "native_roles": [c.get("role") for c in native],
               "orchestration_roles": [c.get("role") for c in orchestration]}
    if (children.get("native_diagnostic_invocations"), summary["native_roles"]) != (
            len(E3_NATIVE_ROLES), list(E3_NATIVE_ROLES)):
        problems.append(f"E3 native-child evidence incomplete: {summary['native_roles']}")
    if (children.get("orchestration_invocations"), summary["orchestration_roles"]) != (
            len(E3_ORCHESTRATION_ROLES), list(E3_ORCHESTRATION_ROLES)):
        problems.append(f"E3 orchestration evidence incomplete: {summary['orchestration_roles']}")
    runtime = digests.get("tsan-runtime", "")
    for child in native:
        where = f"E3 native child {child.get('role')}"
        if child.get("exit_code") != child.get("expected_exit") or not child.get("functional"):
            problems.append(f"{where}: exit/functional evidence missing")
        check_runtime(where, child, runtime, problems)
        check_libraries(where, child.get("libraries"), lane.LIBRARIES, prefix, digests, problems)
        if not Path(f"{log}.ld.{child.get('pid')}").is_file():
            problems.append(f"{where}: retained loader trace missing")
    for child in orchestration:
        if child.get("tsan_instrumented") is not False or child.get("exit_code") != child.get("expected_exit"):
            problems.append(f"E3 orchestration child {child.get('role')}: evidence incomplete")
    records = Path(f"{log}.children") / "records"
    launches = len(lane.E3_DIRECT) + len(E3_ORCHESTRATION_ROLES)
    if len(lane.read_jsonl(records / "e3-launches.jsonl")) != launches:
        problems.append("retained E3 launch records incomplete")
    for index in range(1, launches + 1):
        text = read_text(records / f"e3-launch-{index:02d}.log")
        if text is None:
            problems.append(f"retained E3 launch log {index:02d} missing")
        outputs[f"e3-launch-{index:02d}"] = text
    for name in lane.E3_COLLECTED:
        for stream in ("stdout", "stderr"):
            text = read_text(records / "e3-bundle" / f"{name}.{stream}.txt")
            if text is None:
                problems.append(f"retained collected {name} {stream} missing")
            outputs[f"e3-{name}-{stream}"] = text
    return summary


def check_analyzer(record: dict, log: Path, problems: list) -> dict:
    """The native producer completed AND the fixed analyzer validated its output."""
    observed = record.get("post_validation_orchestration") or {}
    invocation = observed.get("invocation") or {}
    status = {"summary": record.get("post_validation"), "outcome": invocation.get("outcome"),
              "returncode": invocation.get("returncode"), "tsan_instrumented": observed.get("tsan_instrumented")}
    if (not str(status["summary"] or "").startswith(ANALYZER_PREFIX) or status["outcome"] != "validated"
            or status["returncode"] != 0 or status["tsan_instrumented"] is not False):
        problems.append(f"selected-timing analyzer validation not evidenced: {status}")
    for name in ANALYZER_OUTPUTS:
        if not (Path(f"{log}.children") / "output" / name).is_file():
            problems.append(f"retained selected-timing output {name} missing")
    return status


def aggregate(results: list[dict]) -> dict:
    """Exactly one accepted result per required target and nothing else."""
    names = [r.get("target") for r in results]
    missing = sorted(set(TARGETS) - set(names))
    duplicate = sorted({n for n in names if names.count(n) > 1})
    unknown = sorted(set(names) - set(TARGETS))
    problems = ([f"missing target result(s): {missing}"] if missing else []) + (
        [f"duplicate target result(s): {duplicate}"] if duplicate else []) + (
        [f"unexpected target result(s): {unknown}"] if unknown else [])
    passed = sorted({r["target"] for r in results if r.get("accepted") is True and r.get("target") in TARGETS})
    e3 = next((r.get("e3") for r in results if r.get("target") == "aravis-gige-loopback-full"), None) or {}
    analyzer = next((r.get("analyzer") for r in results if r.get("target") == "aravis-selected-timing"), None) or {}
    complete = not problems and len(passed) == len(TARGETS) and len(results) == len(TARGETS)
    return {"expected_targets": len(TARGETS), "passed_targets": len(passed),
            "failed_targets": sorted(str(r.get("target")) for r in results if r.get("accepted") is not True),
            "sanitizer_reports": sum(r.get("sanitizer_diagnostics") or 0 for r in results),
            "e3_native_children": e3.get("native_children", 0),
            "e3_orchestration_children": e3.get("orchestration_children", 0),
            "analyzer_status": analyzer.get("outcome") or "missing",
            "cleanup_complete": bool(results) and all(r.get("cleanup_complete") for r in results),
            "retention_complete": bool(results) and all(r.get("retention_complete") for r in results),
            "outer_bound_expired": sorted(str(r.get("target")) for r in results
                                          if (r.get("supervision") or {}).get("timed_out")),
            "fallback_evidence": sorted(str(r.get("target")) for r in results
                                        if ((r.get("supervision") or {}).get("fallback") or {}).get("retained")),
            "matrix_problems": problems, "verdict": "PASS" if complete else "FAIL"}


# --------------------------------------------------------------------------
# Execution (one complete matrix, serial, fresh evidence directory)
# --------------------------------------------------------------------------

def runner_environment(environment: dict[str, str]) -> tuple[dict[str, str], list[str]]:
    """The allowlisted runner environment, and the inherited names withheld
    from it that the runner would refuse or that alter loader/sanitizer behavior."""
    clean = {k: v for k, v in environment.items() if k in ENVIRONMENT_ALLOWLIST}
    withheld = sorted(k for k in environment if k in lane.FORBIDDEN_ENVIRONMENT or k.startswith(("LD_", "TSAN")))
    return clean, withheld


# A launcher returns the supervision outcome of one runner invocation (see
# supervise()): returncode (None after the outer bound), timed_out,
# bound_seconds, retirement (a lane.retire_tree() outcome), launch_error and,
# for UDP 3956 users, udp_3956_after.
Launcher = Callable[[str, Path, Path, Path, Path, dict, int], dict]
PORT_LOCK_BOUND = 60.0  # seconds to obtain the cross-invocation UDP 3956 lock


def supervise(argv: list[str], env: dict, output: Path, bound: float, cwd: str | None = None) -> dict:
    """Run ARGV (a runner) with its output appended to OUTPUT, then retire
    its whole tree (GIGE-MEL-QA-004-R1).

    This reuses the accepted QA-003-R1 retirement of the runner itself.
    While the runner runs, the matrix is a child subreaper. A descendant
    orphaned by the runner's death, or by its own parent's exit, is
    therefore adopted here, whatever its session or process group (native
    test roots and collector-launched diagnostics have their own).

    After the runner exits, or when BOUND expires, lane.retire_tree()
    retires the runner and every descendant:
    - SIGTERM, then SIGKILL after the grace period;
    - members are signalled through a pidfd after their membership is
      verified, so an unrelated process is never signalled;
    - adopted members are reaped by PID.

    Every wait is bounded: BOUND for the runner, lane.CLEANUP_BOUND for
    retirement, and lane.ROOT_REAP_BOUND if retirement itself raises.
    Retirement also runs after a normal exit, so it finds any process the
    runner left behind."""
    before = lane.preexisting()
    outcome: dict = {"returncode": None, "timed_out": False, "bound_seconds": bound, "retirement": None,
                     "launch_error": None}
    lane.set_child_subreaper(True)
    try:
        try:
            with open(output, "ab") as out:
                process = subprocess.Popen(argv, env=env, stdout=out, stderr=subprocess.STDOUT,
                                           start_new_session=True, cwd=cwd)
        except OSError as error:
            outcome["launch_error"] = f"{type(error).__name__}: {error}"
            outcome["retirement"] = {"complete": True, "survivors": [], "signalled": [], "reaped_adopted": [],
                                     "seconds": 0.0, "bound_seconds": lane.CLEANUP_BOUND}
            return outcome
        try:
            outcome["returncode"] = process.wait(timeout=bound)
        except subprocess.TimeoutExpired:
            outcome["timed_out"] = True
        finally:
            # Also on an interruption (SIGINT/SIGTERM of the matrix): the tree
            # is retired before the exception propagates.
            try:
                outcome["retirement"] = lane.retire_tree(process, before)
            except Exception as error:  # noqa: BLE001 - converted into an explicit rejection
                outcome["retirement"] = lane.emergency_retirement(process, before, error)
    finally:
        lane.set_child_subreaper(False)
    retirement = outcome["retirement"]
    if outcome["timed_out"] or retirement["signalled"] or not retirement["complete"]:
        with open(output, "ab") as out:
            if outcome["timed_out"]:
                out.write(f"\nMATRIX: runner exceeded the outer bound of {bound} s\n".encode())
            out.write((f"MATRIX: tree retirement {'complete' if retirement['complete'] else 'INCOMPLETE'} in "
                       f"{retirement['seconds']} s; {len(retirement['signalled'])} process(es) signalled, "
                       f"{len(retirement.get('reaped_adopted') or [])} adopted descendant(s) reaped, "
                       f"{len(retirement['survivors'])} survivor(s)\n").encode())
    return outcome


def hold_port_lock(bound: float = PORT_LOCK_BOUND):
    """The runner's cross-invocation UDP 3956 lock (lane.PORT_LOCK in the
    matrix's own temporary directory), taken here because the runner gets a
    dedicated TMPDIR. Bounded: a lock still held after BOUND is an error."""
    import fcntl
    stream = open(lane.PORT_LOCK, "a+")
    deadline = time.monotonic() + bound
    while True:
        try:
            fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
            return stream
        except BlockingIOError:
            if time.monotonic() >= deadline:
                stream.close()
                raise MatrixError(f"{lane.PORT_LOCK} still held after {bound} s") from None
            time.sleep(0.1)


def launch_runner(target: str, executable: Path, prefix: Path, log: Path, record: Path, env: dict,
                  bound: int) -> dict:
    """One runner invocation, with stdout/stderr in <target>.runner. The
    runner bounds the test itself; the matrix's outer bound is a backstop.
    Either way supervise() retires the runner's whole tree, and a UDP 3956
    target must leave the port free."""
    argv = [sys.executable, "-B", str(RUNNER), "--target", target, "--executable", str(executable),
            "--prefix", str(prefix), "--log", str(log), "--record", str(record)]
    if not CONTRACTS[target].udp_3956:
        return supervise(argv, env, log.with_suffix(".runner"), bound, str(REPOSITORY))
    try:
        lock = hold_port_lock()
    except (MatrixError, OSError) as error:
        return {"returncode": None, "timed_out": False, "bound_seconds": bound, "launch_error": str(error),
                "retirement": {"complete": True, "survivors": [], "signalled": [], "seconds": 0.0},
                "udp_3956_after": lane.udp_port_holders()}
    with lock:
        outcome = supervise(argv, env, log.with_suffix(".runner"), bound, str(REPOSITORY))
        outcome["udp_3956_after"] = lane.await_port_free(5)
    return outcome


# --------------------------------------------------------------------------
# Fallback evidence (GIGE-MEL-QA-004-R1)
# --------------------------------------------------------------------------

FALLBACK_DIR = "fallback"


def regular(path: Path) -> bool:
    return stat.S_ISREG(path.lstat().st_mode)


def copy_entry(source: Path, destination: Path) -> tuple[list[str], list[str]]:
    """Copy SOURCE (a directory or regular file) to DESTINATION: directories
    and regular files only. Symbolic links are never followed and special
    files are never opened, so nothing outside SOURCE is read. Returns
    (entries not copied, with the reason; errors)."""
    skipped: list[str] = []
    errors: list[str] = []
    if source.is_symlink() or not source.is_dir():
        if source.is_symlink() or not regular(source):
            return [f"{source.name}: not a regular file or directory"], []
        shutil.copyfile(source, destination, follow_symlinks=False)
        return [], []
    destination.mkdir(parents=True)
    for directory, subdirectories, files in os.walk(source, followlinks=False):
        relative = Path(directory).relative_to(source)
        for name in sorted(subdirectories) + sorted(files):
            path, target = Path(directory) / name, destination / relative / name
            label = (Path(source.name) / relative / name).as_posix()
            try:
                if path.is_symlink():
                    skipped.append(f"{label}: symbolic link (not followed)")
                elif path.is_dir():
                    target.mkdir()
                elif regular(path):
                    shutil.copyfile(path, target, follow_symlinks=False)
                else:
                    skipped.append(f"{label}: special file (not opened)")
            except OSError as error:
                errors.append(f"{label}: {type(error).__name__}: {error}")
    return skipped, errors


def retain_fallback(scratch: Path, output: Path, target: str) -> dict:
    """Retain what a runner left in its DEDICATED temporary directory SCRATCH
    in OUTPUT/fallback/TARGET. Examples are a work area kept after a failed
    evidence copy or an outer-bound kill, or an interrupted analyzer
    directory. Every entry in SCRATCH belongs to this target: targets run
    serially and each runner has its own SCRATCH. The runner's own UDP 3956
    lock file is ignored. Only directories and regular files are copied.

    An entry is removed from SCRATCH only after a complete copy; otherwise
    it stays in place and the error is recorded. 'complete' is True only when
    nothing remains outside the evidence directory."""
    outcome: dict = {"retained": [], "skipped": [], "errors": [], "left_in_place": []}
    for entry in sorted(scratch.iterdir()):
        if entry.name == lane.PORT_LOCK.name and not entry.is_symlink() and regular(entry):
            entry.unlink()
            continue
        relative = f"{FALLBACK_DIR}/{target}/{entry.name}"
        destination = output / relative
        try:
            destination.parent.mkdir(parents=True, exist_ok=True)
            skipped, errors = copy_entry(entry, destination)
        except OSError as error:
            skipped, errors = [], [f"{entry.name}: {type(error).__name__}: {error}"]
        outcome["skipped"] += skipped
        if errors:
            outcome["errors"] += errors
            outcome["left_in_place"].append(str(entry))
            continue
        if destination.exists():
            outcome["retained"].append(relative)
        if entry.is_dir() and not entry.is_symlink():
            shutil.rmtree(entry, ignore_errors=True)
        else:
            entry.unlink(missing_ok=True)
        if entry.exists() or entry.is_symlink():
            outcome["left_in_place"].append(str(entry))
    if outcome["skipped"]:
        listing = output / FALLBACK_DIR / f"{target}.not-copied.txt"
        listing.parent.mkdir(parents=True, exist_ok=True)
        listing.write_text("".join(f"{line}\n" for line in outcome["skipped"]), encoding="utf-8")
    outcome["complete"] = not outcome["errors"] and not outcome["left_in_place"]
    return outcome


def supervision_problems(result: dict, outcome: dict, fallback: dict) -> None:
    """Fold the matrix's own supervision of one runner into its result: an
    outer-bound expiry, an incomplete retirement of the runner's tree, an
    occupied UDP 3956 or fallback evidence present or not retainable each
    reject the target, whatever the runner's record says."""
    problems = result["problems"]
    retirement = outcome.get("retirement") or {"complete": False, "survivors": [], "signalled": []}
    result["supervision"] = {
        "outer_bound_seconds": outcome.get("bound_seconds"), "timed_out": bool(outcome.get("timed_out")),
        "launch_error": outcome.get("launch_error"), "retirement": retirement,
        "udp_3956_after": outcome.get("udp_3956_after"), "fallback": fallback}
    if outcome.get("launch_error"):
        problems.append(f"runner not launched: {outcome['launch_error']}")
    if outcome.get("timed_out"):
        problems.append(f"runner exceeded the matrix's outer bound of {outcome.get('bound_seconds')} s; "
                        f"{len(retirement.get('signalled') or [])} process(es) of its tree retired")
    if not retirement.get("complete"):
        problems.append("matrix-level " + lane.cleanup_failure(retirement) if "seconds" in retirement
                        else "matrix-level process-tree retirement not established")
        result["cleanup_complete"] = False
    elif retirement.get("signalled") and not outcome.get("timed_out"):
        # The runner exited but left part of its tree running.
        problems.append(f"runner left {len(retirement['signalled'])} process(es) running; retired by the matrix")
        result["cleanup_complete"] = False
    if outcome.get("udp_3956_after"):
        problems.append(f"UDP {lane.GVCP_PORT} still bound after the runner's tree was retired: "
                        f"{outcome['udp_3956_after']}")
        result["cleanup_complete"] = False
    if fallback["retained"] or fallback["skipped"]:
        problems.append(f"runner left fallback evidence; retained in {FALLBACK_DIR}/{result['target']}/: "
                        f"{fallback['retained']}")
        result["retention_complete"] = False
    if not fallback["complete"]:
        problems.append(f"fallback evidence NOT completely retained (left in place: {fallback['left_in_place']}; "
                        f"errors: {fallback['errors'][:3]})")
        result["retention_complete"] = False
    result["accepted"] = not problems


def not_run(target: str, executable: Path, reason: str) -> dict:
    result = accept(target, None, None, "", Path("/nonexistent"), executable, Path("/nonexistent"), {})
    result["problems"].insert(0, f"not run: {reason}")
    result.update(not_run=True, accepted=False)
    return result


def run_matrix(targets: list[tuple[str, Path]], prefix: Path, output: Path, environment: dict[str, str],
               launch: Launcher = launch_runner, deadline: float | None = None) -> list[dict]:
    """Run every planned target once, serially, into the FRESH directory OUTPUT.
    Nothing pre-existing can supply a result: OUTPUT must not exist, every
    target's files must be absent before it runs, and its record must have
    been written after it was launched.

    DEADLINE (seconds from the start, optional) bounds the whole matrix
    below the CI step timeout. Each runner's outer bound is cut to the time
    that remains, and a target that cannot start in time fails as not run.
    Either way the summary and manifest are still written."""
    matrix_started = time.monotonic()
    if output.exists():
        raise MatrixError(f"evidence directory {output} already exists; a fresh directory is required")
    digests = lane.provenance(prefix)
    output.mkdir(parents=True)
    directory = output / TARGET_DIR
    directory.mkdir()
    base_env, _ = runner_environment(environment)
    results = []
    for target, executable in targets:
        log, record = directory / f"{target}.log", directory / f"{target}.json"
        if any(directory.glob(f"{target}.*")):
            raise MatrixError(f"{target}: evidence exists before its execution")
        bound = CONTRACTS[target].timeout + OUTER_MARGIN
        if deadline is not None:
            remaining = int(deadline - (time.monotonic() - matrix_started))
            if remaining < MINIMUM_TARGET_SECONDS:
                results.append(not_run(target, executable, f"the matrix deadline of {deadline} s expired"))
                print(f"matrix: {target}: FAIL: not run (matrix deadline expired)", flush=True)
                continue
            bound = min(bound, remaining)
        # The launch reference comes from the evidence filesystem's own clock
        # (its timestamps can lag time.time_ns() by a scheduler tick).
        runner_file = log.with_suffix(".runner")
        runner_file.touch(exist_ok=False)
        launched = runner_file.stat().st_mtime_ns
        started = time.monotonic()
        print(f"matrix: {target} ...", flush=True)
        # QA-004-R1: a dedicated, initially empty TMPDIR per runner. Whatever
        # the runner leaves there (e.g. a work area kept as the only copy of
        # failure evidence) is this target's, and is retained below.
        scratch = Path(tempfile.mkdtemp(prefix=f"gige-tsan-matrix-{target}-"))
        env = dict(base_env, TMPDIR=str(scratch))
        try:
            outcome = launch(target, executable, prefix, log, record, env, bound)
        finally:
            fallback = retain_fallback(scratch, output, target)
            if fallback["complete"]:
                shutil.rmtree(scratch, ignore_errors=True)
        runner_output = read_text(log.with_suffix(".runner")) or ""
        try:
            stale = record.stat().st_mtime_ns < launched
            data = json.loads(record.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            stale, data = False, None
        result = accept(target, data, outcome.get("returncode"), runner_output, log, executable, prefix, digests,
                        stale)
        supervision_problems(result, outcome, fallback)
        result["wall_seconds"] = round(time.monotonic() - started, 3)
        results.append(result)
        status = "PASS" if result["accepted"] else "FAIL: " + "; ".join(result["problems"])[:400]
        print(f"matrix: {target}: {status}", flush=True)
    return results


# --------------------------------------------------------------------------
# Identity, manifest and summary
# --------------------------------------------------------------------------

def first_line(*command: str) -> str:
    try:
        result = subprocess.run(command, capture_output=True, text=True, check=False)
    except OSError as error:
        return f"unavailable ({error.strerror})"
    text = (result.stdout or result.stderr).strip()
    return text.splitlines()[0] if text else ""


def identity(build_check: dict, prefix: Path, environment: dict[str, str]) -> dict:
    def git(*arguments: str) -> str:
        return first_line("git", "-C", str(REPOSITORY), *arguments)
    changes = subprocess.run(["git", "-C", str(REPOSITORY), "status", "--porcelain", "--untracked-files=no"],
                             capture_output=True, text=True, check=False).stdout.splitlines()
    digests = lane.provenance(prefix)
    runtime = digests["tsan-runtime"]
    _, withheld = runner_environment(environment)
    os_release = {}
    if Path("/etc/os-release").is_file():
        for line in Path("/etc/os-release").read_text(encoding="utf-8").splitlines():
            key, _, value = line.partition("=")
            if key in ("PRETTY_NAME", "ID", "VERSION_ID"):
                os_release[key] = value.strip('"')
    compiler = build_check.get("cxx_compiler") or "c++"
    return {"commit": git("rev-parse", "HEAD"), "tree": git("rev-parse", "HEAD^{tree}"),
            "tracked_changes": len(changes),
            "github": {k: environment[k] for k in ("GITHUB_SHA", "GITHUB_REF", "GITHUB_RUN_ID", "GITHUB_RUN_ATTEMPT",
                                                    "GITHUB_EVENT_NAME", "RUNNER_OS", "ImageOS", "ImageVersion")
                       if k in environment},
            "host": {"os": os_release, "kernel": platform.release(), "machine": platform.machine(),
                     "cpus": os.cpu_count()},
            "compiler": {"cxx": compiler, "version": first_line(compiler, "--version")},
            "tsan_runtime": {"path": runtime, "sha256": lane.sha256_path(runtime)},
            "python": platform.python_version(), "cmake": first_line("cmake", "--version"),
            "ninja": first_line("ninja", "--version"),
            "prefix": {"path": str(prefix), "provenance_sha256": lane.sha256_path(prefix / "PROVENANCE.txt"),
                       "libraries": {k: v for k, v in digests.items() if k != "tsan-runtime"}},
            "runner": {"path": str(RUNNER.relative_to(REPOSITORY)), "sha256": lane.sha256_path(RUNNER)},
            "matrix": {"path": str(Path(__file__).resolve().relative_to(REPOSITORY)),
                       "sha256": lane.sha256_path(Path(__file__).resolve())},
            "runner_environment": list(ENVIRONMENT_ALLOWLIST), "withheld_inherited_variables": withheld}


def evidence_files(root: Path) -> list[Path]:
    return sorted(p for p in root.rglob("*") if p.is_file() and not p.is_symlink() and p != root / MANIFEST)


def write_manifest(root: Path) -> tuple[int, int]:
    files = evidence_files(root)
    lines = [f"{lane.sha256_path(p)}  {p.relative_to(root).as_posix()}" for p in files]
    (root / MANIFEST).write_text("".join(f"{line}\n" for line in lines), encoding="utf-8")
    return len(files), sum(p.stat().st_size for p in files)


def verify_manifest(root: Path) -> dict:
    """A (downloaded) evidence directory equals its manifest and holds the
    summary plus the record, log and runner output of every required target."""
    manifest = root / MANIFEST
    if not manifest.is_file():
        raise MatrixError(f"{MANIFEST} missing in {root}")
    listed: dict[str, str] = {}
    for line in manifest.read_text(encoding="utf-8").splitlines():
        digest, _, name = line.partition("  ")
        if not re.fullmatch(r"[0-9a-f]{64}", digest) or not name or name in listed:
            raise MatrixError(f"malformed manifest line: {line[:120]}")
        listed[name] = digest
    present = {p.relative_to(root).as_posix(): p for p in evidence_files(root)}
    if set(present) != set(listed):
        raise MatrixError(f"evidence differs from the manifest: missing {sorted(set(listed) - set(present))[:5]}, "
                          f"unlisted {sorted(set(present) - set(listed))[:5]}")
    changed = [name for name, path in present.items() if lane.sha256_path(path) != listed[name]]
    if changed:
        raise MatrixError(f"evidence bytes differ from the manifest: {changed[:5]}")
    required = [SUMMARY, REPORT] + [f"{TARGET_DIR}/{t}.{s}" for t in TARGETS for s in ("json", "log", "runner")]
    absent = [name for name in required if name not in listed]
    if absent:
        raise MatrixError(f"required evidence absent: {absent[:5]}")
    return {"files": len(listed), "bytes": sum(p.stat().st_size for p in present.values())}


def markdown(summary: dict | None, artifact_status: str = "", artifact_url: str = "") -> str:
    """The GitHub job summary: a convenience view of matrix-summary.json."""
    title = "## Aravis instrumented TSan (unsuppressed software qualification)"
    if not summary:
        return (f"{title}\n\n**Verdict: FAIL**: no qualification summary was produced. Provisioning, build or "
                "build-tree checks failed before the matrix ran; see the job log.\n\n"
                f"Artifact retention: {artifact_status or 'not recorded'}\n")
    m, ident = summary["matrix"], summary.get("identity", {})
    verdict = m["verdict"]
    if artifact_status and not artifact_status.startswith("retained"):
        verdict = "FAIL (evidence not published)"
    lines = [
        title, "",
        f"**Verdict: {verdict}**. TSan-instrumented GLib 2.84.4 / Aravis 0.8.36, no active Aravis "
        "suppression in the qualified software scope. This is separate from the stock-library compatibility lane.", "",
        "| Check | Result |", "| --- | --- |",
        f"| Required targets passed | {m['passed_targets']}/{m['expected_targets']} |",
        f"| Sanitizer reports | {m['sanitizer_reports']} |",
        f"| E3 native children | {m['e3_native_children']}/11 (plus {m['e3_orchestration_children']}/3 "
        "Python orchestration) |",
        f"| Selected-timing analyzer | {m['analyzer_status']} |",
        f"| Process cleanup complete | {'yes' if m['cleanup_complete'] else 'NO'} |",
        f"| Requested evidence retained | {'yes' if m['retention_complete'] else 'NO'} |",
        f"| Outer matrix bound expired | {', '.join(m.get('outer_bound_expired') or []) or 'none'} |",
        f"| Fallback evidence retained | {', '.join(m.get('fallback_evidence') or []) or 'none'} |",
        f"| Artifact retention | {artifact_status or 'not recorded'} |",
        f"| Tested commit / tree | `{ident.get('commit', '?')}` / `{ident.get('tree', '?')}` |",
        f"| Compiler | {ident.get('compiler', {}).get('version', '?')} |",
        f"| TSan runtime | `{ident.get('tsan_runtime', {}).get('path', '?')}` "
        f"(`{str(ident.get('tsan_runtime', {}).get('sha256', '?'))[:16]}...`) |",
        f"| Matrix duration / evidence size | {summary.get('duration_seconds')} s / "
        f"{summary.get('evidence_bytes')} bytes |", ""]
    if artifact_url:
        lines += [f"Evidence artifact: {artifact_url}", ""]
    if m["matrix_problems"]:
        lines += ["Matrix problems: " + "; ".join(m["matrix_problems"]), ""]
    lines += ["| Target | Result | Stage | Seconds | Diagnostics | Cleanup | Retained | Problems |",
              "| --- | --- | --- | --- | --- | --- | --- | --- |"]
    for r in summary["targets"]:
        problems = "; ".join(r.get("problems") or []).replace("|", "/")[:300]
        lines.append(f"| `{r['target']}` | {'PASS' if r.get('accepted') else 'FAIL'} | {r.get('stage')} | "
                     f"{r.get('seconds')} | {r.get('sanitizer_diagnostics')} | "
                     f"{'yes' if r.get('cleanup_complete') else 'NO'} | "
                     f"{'yes' if r.get('retention_complete') else 'NO'} | {problems} |")
    lines += ["", "This summary is a convenience view. The evidence is in the artifact's per-target records, "
              "logs and loader traces (MANIFEST.sha256)."]
    return "\n".join(lines) + "\n"


def extract(output: Path, target: str, key: str, name: str) -> None:
    """Copy one section of a target record to a top-level convenience file."""
    try:
        record = json.loads((output / TARGET_DIR / f"{target}.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return
    if key in record:
        (output / name).write_text(json.dumps(record[key], indent=1, sort_keys=True) + "\n", encoding="utf-8")


def run(build: Path, prefix: Path, output: Path, environment: dict[str, str], deadline: float | None = None) -> int:
    started = time.monotonic()
    started_at = datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds")
    if output.exists():
        raise MatrixError(f"evidence directory {output} already exists; a fresh directory is required")
    build, prefix = build.resolve(strict=True), prefix.resolve(strict=True)
    build_check = check_build(build, prefix)
    ident = identity(build_check, prefix, environment)
    results = run_matrix(plan(build), prefix, output, environment, deadline=deadline)
    matrix = aggregate(results)
    (output / "provenance").mkdir()
    (output / "provenance" / "PROVENANCE.txt").write_bytes((prefix / "PROVENANCE.txt").read_bytes())
    extract(output, "aravis-gige-loopback-full", "children", "e3-native-children.json")
    extract(output, "aravis-selected-timing", "post_validation_orchestration", "selected-timing-analyzer.json")
    summary = {"schema": SCHEMA, "task": "GIGE-MEL-QA-004", "started": started_at,
               "duration_seconds": round(time.monotonic() - started, 1), "identity": ident, "build": build_check,
               "matrix": matrix, "targets": results}
    summary["evidence_bytes"] = sum(p.stat().st_size for p in evidence_files(output))
    (output / SUMMARY).write_text(json.dumps(summary, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    (output / REPORT).write_text(markdown(summary), encoding="utf-8")
    files, size = write_manifest(output)
    print(f"matrix: {matrix['passed_targets']}/{matrix['expected_targets']} targets passed; "
          f"{matrix['sanitizer_reports']} sanitizer reports; E3 native children {matrix['e3_native_children']}; "
          f"analyzer {matrix['analyzer_status']}; {files} evidence files, {size} bytes; verdict {matrix['verdict']}")
    return 0 if matrix["verdict"] == "PASS" else 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    run_parser = sub.add_parser("run", help="run the complete matrix into a fresh evidence directory")
    run_parser.add_argument("--build", required=True, type=Path, help="qualified software build tree")
    run_parser.add_argument("--prefix", required=True, type=Path, help="instrumented dependency prefix")
    run_parser.add_argument("--output", required=True, type=Path, help="fresh (nonexistent) evidence directory")
    run_parser.add_argument("--deadline", type=float,
                            help="seconds for the whole matrix (below the CI step timeout); targets that cannot "
                                 "start in time fail as not run, and the summary is still written")
    verify_parser = sub.add_parser("verify", help="verify an evidence directory against its manifest")
    verify_parser.add_argument("--evidence", required=True, type=Path)
    verify_parser.add_argument("--require-pass", action="store_true", help="also require the recorded PASS verdict")
    summary_parser = sub.add_parser("summary", help="print the Markdown summary of an evidence directory")
    summary_parser.add_argument("--evidence", required=True, type=Path)
    summary_parser.add_argument("--artifact-status", default="")
    summary_parser.add_argument("--artifact-url", default="")
    sub.add_parser("list", help="print the fixed plan")
    args = parser.parse_args()
    try:
        if args.command == "run":
            return run(args.build, args.prefix, args.output, dict(os.environ), args.deadline)
        if args.command == "verify":
            outcome = verify_manifest(args.evidence)
            summary = json.loads((args.evidence / SUMMARY).read_text(encoding="utf-8"))
            verdict = summary["matrix"]["verdict"]
            if args.require_pass and (verdict != "PASS" or aggregate(summary["targets"])["verdict"] != "PASS"):
                raise MatrixError(f"recorded qualification verdict is {verdict}")
            print(f"evidence verified against {MANIFEST}: {outcome['files']} files, {outcome['bytes']} bytes; "
                  f"recorded verdict {verdict}")
            return 0
        if args.command == "summary":
            try:
                summary = json.loads((args.evidence / SUMMARY).read_text(encoding="utf-8"))
            except (OSError, ValueError):
                summary = None
            sys.stdout.write(markdown(summary, args.artifact_status, args.artifact_url))
            return 0
        for target in TARGETS:
            contract = CONTRACTS[target]
            print(f"{target}\t{CTEST_FOR[target]}\t{contract.executable}\t{' '.join(contract.arguments) or '-'}")
        return 0
    except (MatrixError, lane.LaneError, OSError, ValueError, KeyError) as error:
        print(f"FAIL: instrumented TSan matrix: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
