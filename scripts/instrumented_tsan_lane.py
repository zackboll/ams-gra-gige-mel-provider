#!/usr/bin/env python3
"""Fail-closed runner for the opt-in instrumented-dependency native TSan lane.

GIGE-MEL-QA-001 / QA-001-R1. Qualifies ONE named target (a fixed native
executable, mode and arguments) under unsuppressed ThreadSanitizer with
instrumented GLib/Aravis. Before execution it admits the actual ELF executable
(identity, SHA-256, executable-level TSan instrumentation evidence, trusted
build configuration, no embedded sanitizer hooks). It then executes exactly
the inspected inode and verifies, for the launched process only:

* the effective TSan flags printed by the runtime itself (help=1), including
  any executable-defined __tsan_default_options;
* that every sanitizer configuration hook resolved to the runtime's own
  definition (loader binding trace with LD_BIND_NOW=1);
* the loaded TSan runtime, every Aravis/GLib-family library (path,
  PROVENANCE SHA-256, instrumentation) and the project shared objects;
* zero sanitizer/runtime diagnostics, a successful exit within the deadline,
  exact path-marker counts, and exactly one completion line, which is the
  final output line.

It never accepts any sanitizer report and is not an exception mechanism. Symbol
and DWARF inspection cannot prove that every instruction of every translation
unit was instrumented (see docs/tasks/GIGE-MEL-QA-001-R1-design.md).
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

ARAVIS = "libaravis-0.8.so.0"
GLIB_FAMILY = ("libglib-2.0.so.0", "libgio-2.0.so.0", "libgobject-2.0.so.0", "libgmodule-2.0.so.0")
# Every library of these families that is loaded must be the fingerprinted
# instrumented one. libgthread/libgirepository have no PROVENANCE entry, so
# loading either fails closed.
WATCHED = (ARAVIS,) + GLIB_FAMILY + ("libgthread-2.0.so.0", "libgirepository-2.0.so.0")
LIBRARIES = (ARAVIS,) + GLIB_FAMILY
GLIB_ONLY = GLIB_FAMILY

TSAN_OPTIONS = "halt_on_error=1:second_deadlock_stack=1:help=1"
FORBIDDEN_ENVIRONMENT = ("LD_PRELOAD", "LD_AUDIT", "LD_DEBUG", "LD_DEBUG_OUTPUT", "LD_BIND_NOW", "LD_PROFILE",
                         "GLIBC_TUNABLES", "TSAN_OPTIONS", "TSAN_SYMBOLIZER_PATH", "SANCOV_OPTIONS",
                         "ASAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS", "QA001_NEGATIVE_CONTROL")
# Interposable configuration/reporting hooks of the pinned runtime. GCC 14
# libtsan.so.2 binds each to its own definition unless a loaded object defines it.
HOOKS = ("__tsan_default_options", "__tsan_default_suppressions", "__tsan_on_report",
         "_ZN6__tsan8OnReportEPKNS_10ReportDescEb", "_ZN6__tsan10OnFinalizeEb", "_ZN6__tsan12OnInitializeEv",
         "__tsan_symbolize_external", "__tsan_symbolize_external_ex", "__sanitizer_report_error_summary",
         "__sanitizer_on_print")
# Approved executable-defined default options: none.
APPROVED_DEFAULT_OPTIONS: tuple[str, ...] = ()
# Dynamic annotations that hide or ignore races at run time.
RACE_IGNORING_ANNOTATIONS = re.compile(
    r"^(Annotate(BenignRace\w*|IgnoreReads\w*|IgnoreWrites\w*|IgnoreSync\w*|ExpectRace|FlushExpectedRaces|"
    r"EnableRaceDetection)|WTFAnnotateBenignRaceSized|__tsan_ignore_thread_(begin|end))$")
# Effective runtime flags required for an unsuppressed, reporting run.
EXPECTED_FLAGS = {
    "halt_on_error": "true", "report_bugs": "true", "exitcode": "66", "suppressions": "",
    "print_suppressions": "false", "ignore_noninstrumented_modules": "false",
    "ignore_interceptors_accesses": "false", "enable_annotations": "true", "report_atomic_races": "true",
    "report_mutex_bugs": "true", "report_signal_unsafe": "true", "report_thread_leaks": "true",
    "report_destroy_locked": "true", "detect_deadlocks": "true", "second_deadlock_stack": "true",
    "log_path": "<null>", "log_to_syslog": "false", "include": "", "include_if_exists": "",
    "abort_on_error": "false", "external_symbolizer_path": "<null>", "force_seq_cst_atomics": "false",
}
DIAGNOSTIC = re.compile(r"ThreadSanitizer|AddressSanitizer|LeakSanitizer|UndefinedBehaviorSanitizer|"
                        r"Sanitizer:|runtime error:|^==\d+==|CRITICAL|-WARNING \*\*")
UNSAFE_PRODUCER = re.compile(r"-fno-sanitize|-fsanitize-(ignorelist|blacklist)")
COMPLETION_COMBINED = "Controlled Pleora multi-stream passed (real PvBuffers; not eBUS GVSP)"
CROSS_BACKEND = "Shared profile topology and MEL identities match Aravis wire discovery"


class LaneError(RuntimeError):
    """The run cannot be counted as an instrumented unsuppressed pass."""


@dataclass(frozen=True)
class Contract:
    """A named qualification target bound to one executable, mode and argument list."""
    name: str
    executable: str
    arguments: tuple[str, ...]
    completion: str
    path_markers: tuple[tuple[str, int], ...] = ()      # (exact line, exact count), in this order
    allowed_prefixes: tuple[str, ...] = ()              # other permitted functional output lines
    libraries: tuple[str, ...] = LIBRARIES              # must be loaded, instrumented and fingerprinted
    source_home: str = "."                              # CMAKE_HOME_DIRECTORY relative to the repository
    project: str = "ams_gra_gige_mel_provider"
    sanitizer_variable: str = "GIGE_MEL_SANITIZERS"
    required_options: tuple[tuple[str, str], ...] = ()  # further trusted CMake cache entries
    environment: tuple[tuple[str, str], ...] = ()       # set by the runner only
    negative_control: bool = False
    scratch_source: bool = False                        # built from an untracked copy of the provider tree
    timeout: int = 120


def _repro(name: str, executable: str, mode: str, count: str, libraries, control: bool = False) -> Contract:
    return Contract(name, executable, (mode, count), f"REPRO_COMPLETE {executable} {mode} {count}",
                    libraries=libraries, source_home="tests/repro/aravis_glib_tsan",
                    project="aravis_glib_tsan_repro", sanitizer_variable="REPRO_SANITIZERS",
                    negative_control=control)


# tests/pleora_multistream_contract.cpp: the default invocation runs
# mel_delivery(identical, true), mel_delivery(mixed, true) and
# mel_delivery(identical, false). Only the first two (virtual_time && !optics)
# print the cross-backend line, so a complete default run prints it twice.
# The "controlled ..." lines come from the earlier batch and failure blocks.
_COMBINED = dict(executable="pleora_multistream_contract", arguments=(), completion=COMPLETION_COMBINED,
                 path_markers=((CROSS_BACKEND, 2),),
                 allowed_prefixes=("controlled reversed batch, retirement and rejoin: ",
                                   "controlled failed preparation/command: "),
                 required_options=(("GIGE_MEL_BUILD_ARAVIS", "ON"), ("GIGE_MEL_BUILD_PLEORA", "ON")))

# GIGE-MEL-QA-002: the opt-in unsuppressed loopback fixture executable
# (cmake/GigeMelAravis.cmake GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK). It accepts
# no arguments and runs ONE fixed selection: every scenario of
# tests/aravis_gige_loopback_contract.cpp except E3, whose diagnostic child
# processes are outside this campaign. Each scenario's PASS line must appear
# exactly once, in this order, before the single final completion line.
LOOPBACK_SCENARIOS = (
    "T  register and exact memory transport over GVCP",
    "A  GigE discovery, exact identity and device ownership (GVCP)",
    "B  configuration through real GVCP",
    "C  real GVSP Mono8 transfer through ArvGvStream (every pixel)",
    "C2 Float32 real GVSP loopback, SDK extent and test-clock MEL delivery",
    "D1 GVCP AcquisitionStart/Stop, restart, lease lifetime and reopen",
    "D2 bounded cancellation of a blocked network receive",
    "E1 production capture_one() over GigE",
    "E2 production time_probe() over GigE (JSONL)",
    "M1 positive MEL publication of network pixels (TEST-ONLY virtual time)",
    "M2 negative control: production timestamps rejected",
    "L  SIMULATED GVSP packet loss (gvsp-lost-ratio 0.0 / 1.0)",
    "R  GVSP socket receive buffer: sufficient, insufficient (kernel clamp) and unknown",
    "Q1 confirmed control loss: blocked receive, sticky refusal and explicit recovery",
    "Q2 confirmed control loss: no writes/streams, exact source lease cleanup",
    "Q3 confirmed control loss: concurrent close and actual SDK emission",
    "Q4 confirmed control loss: MEL publication failure and destination ownership",
    "Q5 confirmed control loss: popped frame refused at admission",
    "Q6 confirmed control loss: validation-time open refusal and cleanup",
    "S  socket audit: documented wildcard discovery listener; unrelated wildcard rejected",
)
COMPLETION_LOOPBACK = ("QA002_LOOPBACK_FIXTURE_COMPLETE 19 transport scenarios (E3 excluded) "
                       "and 1 socket-audit case")
# Deadline: the suppressed complete default run takes about 93 s under TSan
# with instrumented dependencies, of which E3 is a minority; each scenario has
# its own 90 s in-process watchdog. 300 s bounds a hang well before the
# watchdog total while leaving 3x margin over the measured selection.
_LOOPBACK = dict(executable="aravis_gige_loopback_unsuppressed_tests", arguments=(),
                 completion=COMPLETION_LOOPBACK,
                 path_markers=tuple((f"PASS {name}", 1) for name in LOOPBACK_SCENARIOS),
                 # Scenario detail lines ("  ..."), the two header lines, and the
                 # production GIGE-MEL-019 receive-buffer advisory
                 # (src/backends/aravis/aravis_stream.cpp), which depends on the
                 # host net.core.rmem_max. Sanitizer lines are rejected before this.
                 allowed_prefixes=("  ", "Aravis runtime 0.8.36 (compiled 0.8.36) loaded from ",
                                   "Server: in-process ArvGvFakeCamera on 127.0.0.1:3956 ",
                                   "gige_mel aravis WARNING: GVSP receive buffer "),
                 required_options=(("GIGE_MEL_BUILD_ARAVIS", "ON"), ("GIGE_MEL_ARAVIS_UNSUPPRESSED_LOOPBACK", "ON")),
                 timeout=300)
CONTRACTS = {c.name: c for c in (
    Contract("combined-cross-backend", **_COMBINED),
    Contract("aravis-loopback-fixture", **_LOOPBACK),
    _repro("aravis-open-close", "aravis_gv_close", "open-close", "5", LIBRARIES),
    _repro("aravis-open-io-close", "aravis_gv_close", "open-io-close", "5", LIBRARIES),
    _repro("glib-cancel-join", "glib_cancellable_lifetime", "cancel-join", "200", GLIB_ONLY),
    _repro("glib-cancel-before", "glib_cancellable_lifetime", "cancel-before", "200", GLIB_ONLY),
    # Deliberate-race controls. They pass the same admission and checks, and
    # each must be rejected because of a sanitizer diagnostic after it ran.
    Contract("control-combined-project-race", **_COMBINED, negative_control=True, scratch_source=True,
             environment=(("QA001_NEGATIVE_CONTROL", "1"),)),
    _repro("control-glib-project-fd-conflict", "glib_cancellable_lifetime", "project-fd-conflict", "200",
           GLIB_ONLY, True),
    _repro("control-glib-project-race", "glib_cancellable_lifetime", "project-race", "200", GLIB_ONLY, True),
    _repro("control-aravis-project-race", "aravis_gv_close", "project-race", "5", LIBRARIES, True),
    # QA-002 regression control: the same fixed selection built from an
    # untracked scratch copy whose revoke_control() restores the original
    # direct arv_fake_camera_set_control_channel_privilege() write. It must be
    # admitted, run, and be rejected because of the resulting report.
    Contract("control-aravis-loopback-direct-revoke", **_LOOPBACK, negative_control=True, scratch_source=True),
)}


def tool(*command: str) -> str:
    result = subprocess.run(command, capture_output=True, text=True, errors="replace", check=False)
    if result.returncode != 0:
        raise LaneError(f"{command[0]} failed on {command[-1]}: {result.stderr.strip()[:200]}")
    return result.stdout


def sha256_fd(fd: int) -> str:
    digest = hashlib.sha256()
    os.lseek(fd, 0, os.SEEK_SET)
    while chunk := os.read(fd, 1 << 20):
        digest.update(chunk)
    return digest.hexdigest()


def sha256_path(path: str | Path) -> str:
    with open(path, "rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def provenance(prefix: Path) -> dict[str, str]:
    """Library digests plus the recorded TSan runtime path ('tsan-runtime')."""
    path = prefix / "PROVENANCE.txt"
    if not path.is_file():
        raise LaneError("instrumented prefix has no PROVENANCE.txt")
    digests = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] in WATCHED and re.fullmatch(r"[0-9a-f]{64}", parts[1]):
            digests[parts[0]] = parts[1]
        elif line.startswith("tsan runtime: "):
            digests["tsan-runtime"] = os.path.realpath(line.split(": ", 1)[1].strip())
    if not set(LIBRARIES) <= set(digests):
        raise LaneError("PROVENANCE.txt does not fingerprint every instrumented library")
    if "tsan-runtime" not in digests:
        raise LaneError("PROVENANCE.txt does not record the TSan runtime")
    return digests


def verify_environment(environment: dict[str, str]) -> None:
    inherited = [key for key in FORBIDDEN_ENVIRONMENT if key in environment]
    if inherited:
        raise LaneError("refusing inherited " + ", ".join(inherited))


# --------------------------------------------------------------------------
# Executable and project shared-object admission (static, before execution)
# --------------------------------------------------------------------------

SANITIZER_NAMESPACE = re.compile(r"^(__tsan_|__sanitizer_|_ZN6__tsan|_ZN11__sanitizer|__asan_|__ubsan_|__lsan_)")


def symbol_table(path: str, dynamic: bool = False) -> tuple[set[str], set[str], int]:
    """(defined, undefined, TSan module-constructor count); fails without a symbol table."""
    sections = tool("readelf", "-SW", path)
    if (".dynsym" if dynamic else ".symtab") not in sections:
        raise LaneError(f"unverifiable instrumentation: {path} has no {'dynamic' if dynamic else 'static'} "
                        "symbol table (stripped?)")
    defined, undefined, ctors = set(), set(), 0
    for line in tool("nm", *(["-D"] if dynamic else []), path).splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] in ("U", "w", "v"):
            undefined.add(parts[1].split("@")[0])
        elif len(parts) == 3:
            name = parts[2].split("@")[0]
            defined.add(name)
            if parts[1] == "t" and name == "_sub_I_00099_0":
                ctors += 1  # GCC's per-unit TSan module constructor (calls __tsan_init)
    return defined, undefined, ctors


def compile_units(path: str) -> list[tuple[str, str, tuple[int, int] | None]]:
    """(absolute source path, producer, (low_pc, size) or None) of every DWARF compile unit."""
    units = []
    text = tool("readelf", "--debug-dump=info", "--dwarf-depth=1", path)
    for block in text.split("Compilation Unit @ offset")[1:]:
        def attribute(name: str) -> str:
            found = re.search(rf"DW_AT_{name}\s*:\s*(?:\([^)]*\):\s*)?(.*)$", block, re.M)
            return found[1].strip() if found else ""
        source = os.path.normpath(os.path.join(attribute("comp_dir"), attribute("name")))
        low, high = attribute("low_pc"), attribute("high_pc")
        extent = (int(low, 0), int(high, 0)) if low and re.fullmatch(r"(0x)?[0-9a-f]+", high or "") else None
        units.append((source, attribute("producer"), extent))
    return units


def module_constructors(path: str) -> set[tuple[int, int]]:
    """(address, size) of GCC's TSan module constructors (_sub_I_00099_0)."""
    found = set()
    for line in tool("readelf", "-sW", path).splitlines():
        parts = line.split()
        if len(parts) >= 8 and parts[7] == "_sub_I_00099_0" and parts[3] == "FUNC":
            found.add((int(parts[1], 16), int(parts[2])))
    return found


def check_hooks(path: str, defined: set[str], undefined: set[str]) -> None:
    if "__tsan_default_suppressions" in defined:
        raise LaneError(f"{path} defines embedded __tsan_default_suppressions")
    if "__tsan_default_options" in defined and "__tsan_default_options" not in APPROVED_DEFAULT_OPTIONS:
        raise LaneError(f"{path} defines unapproved embedded __tsan_default_options")
    hooks = sorted(name for name in defined if name in HOOKS or SANITIZER_NAMESPACE.match(name))
    if hooks:
        raise LaneError(f"{path} defines sanitizer runtime hook(s): {', '.join(hooks)}")
    annotations = sorted(name for name in undefined if RACE_IGNORING_ANNOTATIONS.match(name))
    if annotations:
        raise LaneError(f"{path} uses race-ignoring annotation(s): {', '.join(annotations)}")


def instrumentation_evidence(path: str, source_root: Path) -> dict:
    """Object-level evidence that the project's units were compiled with
    -fsanitize=thread. Necessary, not sufficient: it cannot prove that every
    instruction of every unit was instrumented."""
    defined, undefined, ctors = symbol_table(path)
    check_hooks(path, defined, undefined)
    missing = [s for s in ("__tsan_init", "__tsan_func_entry", "__tsan_func_exit") if s not in undefined]
    if missing or not any(re.match(r"__tsan_(read|write)\d", s) for s in undefined):
        raise LaneError(f"{path}: no TSan instrumentation calls in project code ({', '.join(missing) or 'accesses'})")
    units = compile_units(path)
    if not units:
        raise LaneError(f"unverifiable instrumentation: {path} has no DWARF compile units")
    root = os.path.realpath(source_root) + os.sep
    project = [(src, producer, extent) for src, producer, extent in units if src.startswith(root)]
    if not project:
        raise LaneError(f"unverifiable instrumentation: {path} has no compile unit from {root}")
    constructors = module_constructors(path)
    compiled = 0
    for src, producer, extent in project:
        if producer.startswith("GNU AS"):
            # A C++ unit with no definitions (e.g. src/provider/test_hooks.cpp
            # without GIGE_MEL_PROVIDER_TEST_SEAMS) yields no C++ DWARF unit; gas
            # then describes its only code, the TSan module constructor. Accept
            # exactly that, nothing else.
            if extent not in constructors:
                raise LaneError(f"{path}: assembler-only project unit {src} is not a TSan module constructor")
            continue
        compiled += 1
        if "-fsanitize=thread" not in producer or UNSAFE_PRODUCER.search(producer):
            raise LaneError(f"{path}: project unit {src} not compiled with -fsanitize=thread ({producer[:120]})")
    if ctors < compiled:
        raise LaneError(f"{path}: {compiled} instrumented project units but only {ctors} TSan module constructors")
    return {"project_units": compiled, "tsan_module_constructors": ctors,
            "units": sorted({os.path.relpath(src, root) for src, _, _ in project})}


def elf_identity(path: str) -> dict:
    with open(path, "rb") as stream:
        if stream.read(4) != b"\x7fELF":
            raise LaneError(f"{path} is not an ELF executable (interpreter or shell wrappers are refused)")
    text = tool("readelf", "-hlnWd", path)
    kind = re.search(r"^\s*Type:\s+(\w+)", text, re.M)
    if not kind or kind[1] not in ("EXEC", "DYN") or "Requesting program interpreter" not in text:
        raise LaneError(f"{path} is not a dynamically linked ELF executable")
    if "Advanced Micro Devices X86-64" not in text:
        raise LaneError(f"{path} is not an x86-64 executable")
    needed = re.findall(r"\(NEEDED\)\s+Shared library: \[(.+?)\]", text)
    if "libtsan.so.2" not in needed:
        raise LaneError(f"{path} is not linked with the TSan runtime (uninstrumented executable)")
    build_id = re.search(r"Build ID: ([0-9a-f]+)", text)
    return {"type": kind[1], "build_id": build_id[1] if build_id else None, "needed": needed}


def main_is_instrumented(path: str) -> None:
    text = tool("objdump", "-d", "--no-show-raw-insn", "--disassemble=main", path)
    if "<__tsan_func_entry@plt>" not in text:
        raise LaneError(f"{path}: main() does not call __tsan_func_entry")


EMPTY_CACHE_ENTRIES = ("CMAKE_C_FLAGS", "CMAKE_CXX_FLAGS", "CMAKE_EXE_LINKER_FLAGS", "CMAKE_SHARED_LINKER_FLAGS",
                       "CMAKE_MODULE_LINKER_FLAGS", "CMAKE_C_STANDARD_LIBRARIES", "CMAKE_CXX_STANDARD_LIBRARIES")


def read_cache(build: Path) -> dict[str, str]:
    cache = build / "CMakeCache.txt"
    if not cache.is_file():
        raise LaneError(f"no CMakeCache.txt beside the executable: {build} is not a trusted local build")
    entries = {}
    for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
        found = re.match(r"^([A-Za-z0-9_.+-]+):[A-Z]+=(.*)$", line)
        if found:
            entries[found[1]] = found[2]
    return entries


def verify_build(contract: Contract, build: Path, repository: Path, prefix: Path, executable: str) -> dict:
    """The trusted local-build model: a CMake/Ninja tree configured from this
    repository (or its reproducer), TSan selected, no extra flags or libraries,
    dependencies from the instrumented prefix, and the executable up to date."""
    cache = read_cache(build)
    home = os.path.realpath(cache.get("CMAKE_HOME_DIRECTORY", ""))
    expected_home = os.path.realpath(repository / contract.source_home)
    if contract.scratch_source:
        # Race controls are built from an untracked scratch copy of the provider
        # tree whose only difference is the documented race (QA-001: the
        # environment-gated block; QA-002: the restored direct fixture write).
        if not Path(home, "tests/pleora_multistream_contract.cpp").is_file():
            raise LaneError(f"control build source {home} is not a provider tree")
    elif home != expected_home:
        raise LaneError(f"build configured from {home or '?'}, not {expected_home}")
    problems = []
    if cache.get("CMAKE_PROJECT_NAME") != contract.project:
        problems.append(f"CMAKE_PROJECT_NAME={cache.get('CMAKE_PROJECT_NAME')}")
    if cache.get(contract.sanitizer_variable) != "thread":
        problems.append(f"{contract.sanitizer_variable}={cache.get(contract.sanitizer_variable)!r}")
    for key, value in contract.required_options:
        if cache.get(key) != value:
            problems.append(f"{key}={cache.get(key)!r}")
    problems += [f"{key}={cache[key]!r}" for key in EMPTY_CACHE_ENTRIES if cache.get(key)]
    if cache.get("CMAKE_GENERATOR") != "Ninja":
        problems.append(f"CMAKE_GENERATOR={cache.get('CMAKE_GENERATOR')!r}")
    lib = os.path.realpath(prefix / "lib") + os.sep
    deps = {k: v for k, v in cache.items() if k.startswith("pkgcfg_lib_") and "-ADVANCED" not in k
            and re.search(r"_(glib|gio|gobject|aravis)-", k)}
    if (contract.libraries and not deps) or any(not os.path.realpath(v).startswith(lib) for v in deps.values()):
        problems.append("Aravis/GLib pkg-config libraries not from the instrumented prefix")
    if problems:
        raise LaneError("untrusted build configuration: " + "; ".join(problems))
    stale = subprocess.run(["ninja", "-C", str(build), "-n", "-d", "explain", os.path.basename(executable)],
                           capture_output=True, text=True, check=False)
    rebuilt = [line for line in stale.stderr.splitlines() if "explain:" in line and "verify_upstream" not in line]
    if stale.returncode != 0 or rebuilt:
        raise LaneError(f"executable is out of date with its build tree: {(rebuilt or [stale.stderr])[0][:160]}")
    return {"build_tree": str(build), "source_home": home, "project": contract.project,
            "build_type": cache.get("CMAKE_BUILD_TYPE", ""), "compiler": cache.get("CMAKE_CXX_COMPILER", ""),
            "sanitizers": cache.get(contract.sanitizer_variable), "dependencies": sorted(deps.values())}


# --------------------------------------------------------------------------
# Launched-process evidence (loader trace and the runtime's own flag dump)
# --------------------------------------------------------------------------

def process_trace(directory: Path, pid: int) -> str:
    """The loader trace of exactly the launched process (LD_DEBUG_OUTPUT.<pid>)."""
    path = directory / f"ld.{pid}"
    if not path.is_file():
        raise LaneError(f"no loader trace for launched process {pid}")
    return path.read_text(errors="replace")


def initialized(trace: str) -> list[str]:
    return [os.path.realpath(p) for p in re.findall(r"^\s*\d+:\s+calling init: (.+?)\s*$", trace, re.M)]


def loaded_libraries(trace: str) -> dict[str, list[str]]:
    loaded: dict[str, list[str]] = {name: [] for name in WATCHED}
    for path in re.findall(r"^\s*\d+:\s+calling init: (.+?)\s*$", trace, re.M):
        name = Path(path).name
        if name in loaded:
            loaded[name].append(os.path.realpath(path))
    return loaded


def verify_program(trace: str, executable: str) -> None:
    programs = set(re.findall(r"^\s*\d+:\s+(?:initialize program|transferring control): (.+?)\s*$", trace, re.M))
    if not programs or {os.path.realpath(p) for p in programs} != {os.path.realpath(executable)}:
        raise LaneError(f"launched program {sorted(programs)} is not the admitted executable {executable}")


def hook_bindings(trace: str) -> dict[str, set[str]]:
    """symbol -> set of defining objects for every runtime hook lookup."""
    bindings: dict[str, set[str]] = {}
    pattern = re.compile(r"binding file (\S+) \[\d+\] to (\S+) \[\d+\]: \w+ symbol `([^']+)'")
    for source, target, symbol in pattern.findall(trace):
        symbol = symbol.split("@")[0]
        if symbol in HOOKS or RACE_IGNORING_ANNOTATIONS.match(symbol):
            bindings.setdefault(symbol, set()).add(os.path.realpath(target))
    return bindings


def runtime_hooks(runtime: str) -> tuple[str, ...]:
    """The configuration hooks that this runtime itself defines (and therefore
    binds through the loader). The two configuration hooks are mandatory."""
    exported = {line.split()[-1].split("@")[0] for line in tool("nm", "-D", "--defined-only", runtime).splitlines()
                if line.strip()}
    # Only hooks the runtime itself reaches through a dynamic relocation are
    # interposable, and only those appear in the loader binding trace.
    relocated = {line.split()[4].split("@")[0] for line in tool("readelf", "-rW", runtime).splitlines()
                 if len(line.split()) >= 5 and re.search(r"R_X86_64_(JUMP_SLOT|GLOB_DAT|64)", line)}
    hooks = tuple(h for h in HOOKS if h in exported and h in relocated)
    if not {"__tsan_default_options", "__tsan_default_suppressions"} <= set(hooks):
        raise LaneError(f"reporting configuration not established: {runtime} exports no default hooks")
    return hooks


def verify_hook_bindings(trace: str, runtime: str, hooks: tuple[str, ...] | None = None) -> dict:
    """Every hook must have been looked up (LD_BIND_NOW=1) and resolved to the
    runtime itself; absent evidence is not evidence of absence."""
    hooks = hooks if hooks is not None else runtime_hooks(runtime)
    bindings = hook_bindings(trace)
    missing = [h for h in hooks if h not in bindings]
    if missing:
        raise LaneError(f"reporting configuration not established: no binding evidence for {', '.join(missing)}")
    for symbol, targets in sorted(bindings.items()):
        if RACE_IGNORING_ANNOTATIONS.match(symbol):
            raise LaneError(f"race-ignoring annotation {symbol} is bound in the launched process")
        foreign = sorted(t for t in targets if t != runtime)
        if foreign:
            raise LaneError(f"{symbol} is defined by {foreign[0]}, not the TSan runtime (embedded configuration)")
    return {h: runtime for h in hooks}


FLAG = re.compile(r"^\t([A-Za-z0-9_]+)\n\t\t- [^\n]*?\(Current Value: ([^\n]*)\)$", re.M)


def split_flags(output: str) -> tuple[dict[str, str], str]:
    """Separate the runtime's help=1 flag dump from the child's own output."""
    start = output.find("Available flags for ThreadSanitizer:\n")
    if start < 0:
        raise LaneError("reporting configuration not established: runtime printed no effective flags")
    block = output[start:]
    flags = dict(FLAG.findall(block))
    # The dump ends with the last flag's description line.
    last = None
    for match in FLAG.finditer(block):
        last = match
    if not last or len(flags) < 100:
        raise LaneError("reporting configuration not established: incomplete effective-flag dump")
    end = start + last.end() + 1
    return flags, output[:start] + output[end:]


def verify_flags(flags: dict[str, str]) -> dict[str, str]:
    wrong = {k: flags.get(k) for k, v in EXPECTED_FLAGS.items() if flags.get(k) != v}
    if wrong:
        raise LaneError("unapproved effective TSan configuration: "
                        + ", ".join(f"{k}={v!r}" for k, v in sorted(wrong.items())))
    return {k: flags[k] for k in EXPECTED_FLAGS}


def verify_runtime(paths: list[str], recorded: str) -> dict:
    runtimes = sorted({p for p in paths if re.search(r"/libtsan\.so", p)})
    if len(runtimes) != 1:
        raise LaneError(f"expected exactly one TSan runtime, found {runtimes}")
    if runtimes[0] != recorded:
        raise LaneError(f"TSan runtime {runtimes[0]} is not the PROVENANCE runtime {recorded}")
    return {"path": runtimes[0], "sha256": sha256_path(runtimes[0])}


def is_instrumented(path: str) -> bool:
    result = subprocess.run(["nm", "-D", "--undefined-only", path], capture_output=True, text=True, check=False)
    return result.returncode == 0 and "__tsan_func_entry" in result.stdout


def verify_loaded(prefix: Path, trace: str, digests: dict[str, str], instrumented=None,
                  required: tuple[str, ...] = LIBRARIES) -> dict[str, dict]:
    instrumented = instrumented or is_instrumented
    expected_dir = os.path.realpath(prefix / "lib")
    evidence = {}
    for name, paths in loaded_libraries(trace).items():
        # Outside a narrowed required set a library may be absent; if it IS
        # loaded it must still be exactly the instrumented, fingerprinted one.
        if not paths and name not in required:
            continue
        if len(set(paths)) != 1:
            raise LaneError(f"{name}: expected exactly one initialized library, found {sorted(set(paths))}")
        path = paths[0]
        if os.path.dirname(path) != expected_dir:
            raise LaneError(f"{name}: loaded from {path}, not the instrumented prefix")
        if name not in digests:
            raise LaneError(f"{name}: loaded but not fingerprinted in PROVENANCE.txt")
        digest = sha256_path(path)
        if digest != digests[name]:
            raise LaneError(f"{name}: SHA-256 differs from PROVENANCE.txt")
        if not instrumented(path):
            raise LaneError(f"{name}: not TSan-instrumented")
        evidence[name] = {"path": path, "sha256": digest}
    return evidence


def audit_loaded_objects(paths: list[str], runtime: str, build: Path, repository: Path) -> dict:
    """Static audit of every initialized object: no object but the runtime may
    define a sanitizer hook; project shared objects must come from the admitted
    build tree and carry instrumentation evidence."""
    build_root = os.path.realpath(build) + os.sep
    project = {}
    for path in sorted(set(paths)):
        if path == runtime:
            continue
        defined, undefined, _ = symbol_table(path, dynamic=True)
        check_hooks(path, defined, undefined)
        if Path(path).name.startswith("libgige_mel") or path.startswith(build_root):
            if not path.startswith(build_root):
                raise LaneError(f"project object {path} is not from the admitted build tree {build}")
            project[path] = {"sha256": sha256_path(path),
                             **instrumentation_evidence(path, repository_home(build, repository))}
    return {"audited_objects": len(set(paths)) - 1, "project_objects": project}


def repository_home(build: Path, repository: Path) -> Path:
    try:
        return Path(read_cache(build).get("CMAKE_HOME_DIRECTORY") or repository)
    except LaneError:
        return repository


def verify_output(returncode, output: str, contract: Contract) -> None:
    """Exact-line functional evidence for a named target."""
    diagnostics = [line for line in output.splitlines() if DIAGNOSTIC.search(line)]
    if diagnostics:
        raise LaneError(f"sanitizer/runtime diagnostic: {diagnostics[0].strip()}")
    if returncode is None or returncode < 0:
        raise LaneError(f"test terminated abnormally ({returncode})")
    if returncode != 0:
        raise LaneError(f"test exited with {returncode}")
    lines = [line for line in output.splitlines() if line.strip()]
    completions = [i for i, line in enumerate(lines) if line == contract.completion]
    if not completions:
        if any(contract.completion in line for line in lines):
            raise LaneError("completion marker present only as a substring of another line")
        raise LaneError("completion line missing")
    if len(completions) != 1:
        raise LaneError(f"completion line repeated {len(completions)} times")
    done = completions[0]
    for marker, count in contract.path_markers:
        seen = [i for i, line in enumerate(lines) if line == marker]
        if not seen:
            raise LaneError(f"required path marker missing: {marker}")
        if len(seen) != count:
            raise LaneError(f"path marker count {len(seen)} != {count}: {marker}")
        if max(seen) > done:
            raise LaneError(f"completion appeared before the required path: {marker}")
    if done != len(lines) - 1:
        raise LaneError(f"output after the completion line: {lines[done + 1][:120]}")
    expected = {contract.completion, *(marker for marker, _ in contract.path_markers)}
    for line in lines:
        if line not in expected and not line.startswith(contract.allowed_prefixes or ("\0",)):
            raise LaneError(f"unexpected output line: {line[:160]}")


# --------------------------------------------------------------------------
# Admission and execution
# --------------------------------------------------------------------------

@dataclass
class Admitted:
    path: str
    fd: int
    stat: os.stat_result
    sha256: str
    record: dict


def identity_key(st: os.stat_result) -> tuple:
    return (st.st_dev, st.st_ino, st.st_size, st.st_mtime_ns, st.st_ctime_ns)


def admit(contract: Contract, executable: Path, prefix: Path, repository: Path) -> Admitted:
    path = os.path.realpath(executable)
    if Path(path).name != contract.executable:
        raise LaneError(f"target {contract.name} requires executable {contract.executable}, got {Path(path).name}")
    fd = os.open(path, os.O_RDONLY | os.O_CLOEXEC)
    try:
        before = os.fstat(fd)
        if not os.path.samestat(before, os.stat(path)):
            raise LaneError(f"{path} changed during admission")
        digest = sha256_fd(fd)
        build = Path(path).parent
        record = {"path": path, "sha256": digest, "elf": elf_identity(path)}
        home = Path(read_cache(build).get("CMAKE_HOME_DIRECTORY") or repository)
        record["instrumentation"] = instrumentation_evidence(path, home)
        main_is_instrumented(path)
        record["instrumentation"]["main_calls_tsan_func_entry"] = True
        record["build"] = verify_build(contract, build, repository, prefix, path)
        # Inspection used the path; it must still name the same, unchanged inode.
        after = os.fstat(fd)
        if (identity_key(before) != identity_key(after) or not os.path.samestat(after, os.stat(path))
                or sha256_fd(fd) != digest):
            raise LaneError(f"{path} changed between inspection and execution (fingerprint differs)")
        return Admitted(path, fd, after, digest, record)
    except BaseException:
        os.close(fd)
        raise


def child_environment(environment: dict[str, str], contract: Contract, prefix: Path, trace_dir: Path) -> dict:
    library_path = os.path.realpath(prefix / "lib")
    inherited = environment.get("LD_LIBRARY_PATH", "")
    env = dict(environment)
    env.update(contract.environment)
    env.update(TSAN_OPTIONS=TSAN_OPTIONS, LD_DEBUG="libs,bindings", LD_BIND_NOW="1",
               LD_DEBUG_OUTPUT=str(trace_dir / "ld"),
               # The prefix also governs NEEDED entries of objects without RUNPATH
               # (e.g. GIO's libgmodule); every loaded GLib-family object is checked.
               LD_LIBRARY_PATH=library_path + (":" + inherited if inherited else ""))
    return env


def execute(admitted: Admitted, contract: Contract, env: dict, timeout: int) -> tuple[int | None, str, float, int]:
    started = time.monotonic()
    process = subprocess.Popen([admitted.path, *contract.arguments], executable=f"/proc/self/fd/{admitted.fd}",
                               pass_fds=(admitted.fd,), cwd=os.path.dirname(admitted.path), env=env,
                               stdout=subprocess.PIPE, stderr=subprocess.STDOUT, start_new_session=True)
    try:
        raw, _ = process.communicate(timeout=timeout)
        returncode = process.returncode
    except subprocess.TimeoutExpired:
        os.killpg(process.pid, 9)
        raw, _ = process.communicate()
        returncode = None
    return returncode, raw.decode(errors="replace"), time.monotonic() - started, process.pid


def verify_unchanged(admitted: Admitted) -> None:
    current = os.fstat(admitted.fd)
    if (identity_key(current) != identity_key(admitted.stat) or not os.path.samestat(current, os.stat(admitted.path))
            or sha256_fd(admitted.fd) != admitted.sha256):
        raise LaneError(f"{admitted.path} changed between inspection and execution (fingerprint differs)")


def run(contract: Contract, executable: Path, prefix: Path, environment: dict[str, str],
        repository: Path, log: Path | None = None, record: Path | None = None,
        timeout: int | None = None, expect_sha256: str | None = None) -> dict:
    evidence: dict = {"target": contract.name, "executable_name": contract.executable,
                      "arguments": list(contract.arguments), "negative_control": contract.negative_control,
                      "completion": contract.completion, "path_markers": dict(contract.path_markers),
                      "required_libraries": list(contract.libraries), "tsan_options": TSAN_OPTIONS,
                      "stage": "admission", "verdict": "REJECTED"}
    admitted = None
    try:
        verify_environment(environment)
        digests = provenance(prefix)
        admitted = admit(contract, executable, prefix, repository)
        evidence["executable"] = admitted.record
        if expect_sha256 and admitted.sha256 != expect_sha256:
            raise LaneError(f"executable SHA-256 {admitted.sha256} differs from expected {expect_sha256}")
        build = Path(admitted.path).parent
        with tempfile.TemporaryDirectory() as directory:
            env = child_environment(environment, contract, prefix, Path(directory))
            verify_unchanged(admitted)
            evidence["stage"] = "execution"
            deadline = timeout or contract.timeout
            returncode, raw, seconds, pid = execute(admitted, contract, env, deadline)
            evidence.update(returncode=returncode, seconds=round(seconds, 3), pid=pid, deadline=deadline)
            if log:
                log.write_text(raw)
            try:
                trace = process_trace(Path(directory), pid)
            finally:
                if log:
                    for item in Path(directory).glob("ld.*"):
                        Path(f"{log}.{item.name}").write_bytes(item.read_bytes())
        verify_unchanged(admitted)
        if returncode is None:
            raise LaneError(f"timed out after {deadline} s")
        evidence["stage"] = "runtime-configuration"
        verify_program(trace, admitted.path)
        paths = initialized(trace)
        evidence["tsan_runtime"] = verify_runtime(paths, digests["tsan-runtime"])
        runtime = evidence["tsan_runtime"]["path"]
        evidence["hook_bindings"] = verify_hook_bindings(trace, runtime)
        flags, output = split_flags(raw)
        evidence["effective_flags"] = verify_flags(flags)
        evidence["stage"] = "loaded-dependencies"
        evidence["libraries"] = verify_loaded(prefix, trace, digests, required=contract.libraries)
        evidence["loaded_objects"] = audit_loaded_objects(paths, runtime, build, repository)
        evidence["stage"] = "functional-output"
        verify_output(returncode, output, contract)
        if contract.negative_control:
            evidence["stage"] = "control-undetected"
            raise LaneError("deliberate race control completed WITHOUT a sanitizer report (detection failed)")
        evidence.update(stage="complete", verdict="PASS")
        return evidence
    except LaneError as error:
        evidence["reason"] = str(error)
        raise
    finally:
        if admitted:
            os.close(admitted.fd)
        if record:
            record.write_text(json.dumps(evidence, indent=1, sort_keys=True) + "\n", encoding="utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--target", required=True, choices=sorted(CONTRACTS), help="named qualification target")
    parser.add_argument("--executable", required=True, type=Path,
                        help="the native test executable itself (no wrapper, no arguments)")
    parser.add_argument("--prefix", required=True, type=Path, help="instrumented dependency prefix")
    parser.add_argument("--expect-sha256", help="refuse unless the executable has this SHA-256")
    parser.add_argument("--timeout", type=int, help="lower the target's deadline (seconds)")
    parser.add_argument("--log", type=Path, help="complete child output (always written, pass or fail)")
    parser.add_argument("--record", type=Path, help="JSON evidence record (always written, pass or fail)")
    args = parser.parse_args()
    contract = CONTRACTS[args.target]
    if args.timeout is not None and not 0 < args.timeout <= contract.timeout:
        parser.error(f"--timeout must be in 1..{contract.timeout}")
    try:
        evidence = run(contract, args.executable, args.prefix.resolve(strict=True), dict(os.environ),
                       Path(__file__).resolve().parents[1], args.log, args.record, args.timeout,
                       args.expect_sha256)
    except (LaneError, OSError) as error:
        print(f"FAIL: instrumented-dependency TSan lane [{args.target}]: {error}", file=sys.stderr)
        return 1
    markers = ", ".join(f"{count}x {line!r}" for line, count in contract.path_markers) or "none"
    print(f"PASS: {args.target}: {evidence['executable']['path']} sha256={evidence['executable']['sha256']}")
    print(f"PASS: path markers {markers}; single final completion line; no sanitizer diagnostic")
    print("PASS: unsuppressed TSan (runtime-owned hooks, approved effective flags), "
          "instrumented executable and dependencies verified for the launched process")
    return 0


if __name__ == "__main__":
    sys.exit(main())
