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

GIGE-MEL-QA-003 adds the 13 software Aravis targets (one per CTest
registration, built with GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE=ON), declared
marker ORDER, a runner-created output directory and fixed post-run analyzer
validation for selected timing, and, for the full loopback target, individual
qualification of every native process E3 launches (each with its own loader
trace, hook bindings, flag dump, dependencies, exit status and output), with
bounded termination and reaping of the whole process tree.

GIGE-MEL-QA-003-R1 completes the bounded execution contract. Every wait is
bounded. The root is signalled, escalated to SIGKILL when needed and reaped
through its Popen object. Adopted descendants are reaped by PID. An
unretired process or a cleanup error rejects the run explicitly, and failure
evidence is retained on every exit path. The selected-timing analyzer runs
under a documented deadline and is recorded as uninstrumented orchestration.

GIGE-MEL-QA-004 makes requested evidence part of the verdict: when --log was
given and copying it fails, an otherwise passing run is rejected at stage
evidence-retention and its work area is kept. The complete software matrix
is orchestrated by scripts/instrumented_tsan_matrix.py (also in hosted CI).

It never accepts any sanitizer report and is not an exception mechanism. Symbol
and DWARF inspection cannot prove that every instruction of every translation
unit was instrumented (see docs/tasks/GIGE-MEL-QA-001-R1-design.md).
"""

from __future__ import annotations

import argparse
from dataclasses import dataclass, field, replace
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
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
                         "ASAN_OPTIONS", "UBSAN_OPTIONS", "LSAN_OPTIONS", "QA001_NEGATIVE_CONTROL",
                         "GIGE_EVIDENCE_QUALIFICATION_RECORDS", "ARV_DEBUG")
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
    # GIGE-MEL-QA-003. The runner (never the caller) creates a fresh empty
    # directory and passes it as the final argument.
    output_directory: bool = False
    post_validation: str = ""                           # fixed post-run check ("selected-timing")
    children: str = ""                                  # fixed native child plan ("e3"); else one process only
    single_process: bool = False                        # every loader trace must be the launched process
    udp_3956: bool = False                              # needs the loopback GVCP port free before and after
    # GIGE-MEL-DEPLOY-003-R1. Fixed paths RELATIVE TO THE ADMITTED BUILD TREE,
    # resolved by the runner (never the caller) to existing absolute paths and
    # passed after `arguments`; and dynamically loaded project objects (name
    # prefixes) that must each be loaded from that build tree with
    # instrumentation evidence.
    build_arguments: tuple[str, ...] = ()
    required_project_objects: tuple[str, ...] = ()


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
# --------------------------------------------------------------------------
# GIGE-MEL-QA-003: the complete unsuppressed software Aravis selection.
# Every target below requires a build tree configured with
# GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE=ON (no Aravis suppression unit linked,
# no child suppression file). Each equals one CTest registration of
# cmake/GigeMelAravis.cmake: same executable, mode and arguments.
# --------------------------------------------------------------------------
_SOFTWARE = (("GIGE_MEL_BUILD_ARAVIS", "ON"), ("GIGE_MEL_ARAVIS_UNSUPPRESSED_SOFTWARE", "ON"))
RUNTIME_LINE = "Aravis runtime 0.8.36 (compiled 0.8.36) loaded from "
RECEIVE_BUFFER_ADVISORY = "gige_mel aravis WARNING: GVSP receive buffer "
ADAPTER_SCENARIOS = (
    "GVSP receive-buffer assessment and warning text (SDK-free, GIGE-MEL-019)",
    "construction without I/O and copied discovery", "exact device selection",
    "catalog selection and shared profile semantics", "Cognex shared module through native Fake features",
    "ownership and failed-open cleanup", "concurrent open across adapters",
    "real capabilities and two valid configurations", "SDK quantization and truthful readback",
    "late write failure and explicit recovery", "fresh SDK exposure limit enforced before the first write",
    "fresh SDK Width grid enforced before the first write", "unsafe SDK ROI facts rejected before the first write",
    "known SDK ROI maxima rejected before the first write", "SDK float increment absence versus invalid values",
    "optional string feature query error is not absence", "optional Boolean feature query error is not absence",
    "exposure feature query error does not fall back",
    "legacy AcquisitionFrameRateAbs and Integer identity (GIGE-MEL-018)",
    "close, destruction and lightweight stream wrapper",
)
STREAM_SCENARIOS = (
    "selected profile stream lifetime and frame dispatch", "dynamic module native receive and lifetime",
    "Cognex module native frame IDs and lease lifetime", "A start, commands and single acquisition owner",
    "B real SDK pixels and descriptors", "C bounded pool, held pixels and release",
    "D prompt cancellation of a blocked receive, and its failure cleanup (x3)",
    "E lease lifetime, retirement order and reopen", "F restart policy",
    "G native command failure cleanup and recovery", "H invalid native facts (SDK arrangements)",
    "H decoded-facts seam through the production validator", "I exception unwind while receive is blocked",
    "J direct capture helper and independent PGM check",
    "K start outcomes: pre-execution, compensated, uncertain and recovered",
    "L uncertain outcome then close without a native stream",
    "M recovery ownership across wrappers and the lease rule", "N fresh acquisition preflight before side effects",
    "O GVSP receive-buffer policy does not touch the Fake stream (GIGE-MEL-019)",
)
TIMESTAMP_SCENARIOS = (
    "O1 native SDK timestamp observation (read-only, unqualified)",
    "O2 time-probe argument validation before device I/O",
    "O3 time-probe against the private Fake interface (JSONL)",
    "P1 R1 rendered timing provenance (A1-A4, production formatter)",
    "P2 R1 exact UTF-8 and malformed-input policy (B1-B6, production encoder)",
    "P3 R1 SDK identity UTF-8 through the Fake GenICam (time_probe)",
    "P4 R1 exclusive output and exception cleanup (C1-C5)",
    "P5 R1 operational failure after stream start; separate cleanup error (C6)",
    "V0 virtual clock model and checked arithmetic",
    "V1 positive MEL Image publication of genuine SDK pixels (virtual time)",
    "V2 backpressure, held buffers and explicit release", "V2 ModeCmd commanded Standby retained SDK pixels and restart",
    "V3 disable, reconfigure and restart generation", "N1 unqualified timestamps rejected per frame",
    "N2 rejected initial frame does not establish the clock baseline",
    "N3 terminal clock discontinuity and explicit recovery",
    "N4 native acquisition failure versus deliberate cancellation", "C  control: no virtual clock restores rejection",
)
MONO = ("PASS simulated {}: exact pixels, native pool/restart, format-change rejection, MEL delivery, "
        "production timestamp rejection, negative controls")
MULTISTREAM_LABELS = tuple(f"{label}: " for label in (
    "batch, local retirement, live rejoin, final stop", "rollback and explicit restart",
    "selector and destination fences", "batch-only refusal and explicit recovery",
    "standard sequential MEL enable and Standby", "production invalid-time rejection"))
# The complete loopback selection in its declared order, E3 in its place.
LOOPBACK_FULL_SCENARIOS = (LOOPBACK_SCENARIOS[:9] + ("E3 actual diagnostic collector and offline verification",)
                           + LOOPBACK_SCENARIOS[9:])
COMPLETION_LOOPBACK_FULL = "QA003_LOOPBACK_COMPLETE 20 transport scenarios (E3 included) and 1 socket-audit case"
# Deadline: the unsuppressed complete run took about 94 s (E3 included). 600 s
# is the ordinary CTest bound and exceeds E3's own 420 s watchdog and the
# collector's 120 s per-command bound, so those fire first inside E3; the
# runner's process-tree cleanup covers anything that still survives.
_FULL = dict(executable="aravis_gige_loopback_contract_tests", arguments=(), completion=COMPLETION_LOOPBACK_FULL,
             path_markers=tuple((f"PASS {name}", 1) for name in LOOPBACK_FULL_SCENARIOS),
             allowed_prefixes=_LOOPBACK["allowed_prefixes"], required_options=_SOFTWARE,
             children="e3", udp_3956=True, timeout=600)
_MULTI = dict(executable="aravis_multistream_contract_tests", allowed_prefixes=(RECEIVE_BUFFER_ADVISORY,),
              required_options=_SOFTWARE, single_process=True, udp_3956=True)
HELP_LINES = ("Option (before COMMAND, at most once; default off):",
              "Internal tool for the experimental Aravis adapter; not a supported MEL image profile.",
              "Exit status: 0 success, 1 failure/unsupported/readback differs/cleanup failure or an")
HELP_COMPLETION = "unusable discovery interface, 2 usage."
_ONE = dict(required_options=_SOFTWARE, single_process=True)
# GIGE-MEL-DEPLOY-003-R1: tests/native_agreement_consumer/main.cpp, in order.
_ADMITTED, _REJECTED = "exported factory admitted", "exported factory composed; init rejected with no capabilities"
NATIVE_ADMISSION_MARKERS = (
    "PASS malformed nonselected version 3 rows: no manager, no module load",
    f"PASS two-color: {_ADMITTED} 3 Image products", f"PASS reordered: {_ADMITTED} 3 Image products",
    *(f"PASS {name}: {_REJECTED}" for name in ("missing-100", "missing-200", "none", "empty", "mono16", "unknown",
                                               "singleton", "wrong-device")),
    f"PASS two-color (differential control): {_ADMITTED} 3 Image products", f"PASS two-color: {_REJECTED}",
    "PASS version 2: Float32 topology rejected at init; image_agreements rejected at composition",
    f"PASS integer (version 2): {_ADMITTED} 2 Image products", f"PASS integer (version 3): {_ADMITTED} 2 Image products",
    f"PASS integer: {_REJECTED}",
)
NATIVE_ADMISSION_COMPLETION = ("DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE "
                               "(admission only; no Image delivery or timestamp claim)")
# Identity lines, per-product geometry, and exactly the three expected
# composition rejections the factory reports on stderr.
NATIVE_ADMISSION_PREFIXES = ("Resolved MEL factories in ", "Loaded Aravis: ", "Mapped profile module: ", "  ",
                             "gige-mel getAPI_Manager: duplicate image agreement product_id",
                             "gige-mel getAPI_Manager: image agreement product_id must be an integer in [0, 4294967295]",
                             "gige-mel getAPI_Manager: unknown deployment instance member")
# As registered in CMakeLists.txt: $<TARGET_FILE:gige_mel_provider_native> and
# the controlled module directory, both inside the build tree.
NATIVE_ADMISSION_ARGUMENTS = ("libgige_mel_provider_native.so", "controlled-profiles")
NATIVE_ADMISSION_OBJECTS = ("libgige_mel_provider_native.so", "libcontrolled_two_gvsp_profile.so",
                            "libcontrolled_mono16_gvsp_profile.so")
NATIVE_QUALIFICATION_ARGUMENTS = ("libgige_mel_provider_native_qualification.so", "controlled-profiles")
NATIVE_QUALIFICATION_OBJECTS = (NATIVE_QUALIFICATION_ARGUMENTS[0], *NATIVE_ADMISSION_OBJECTS[1:])
NATIVE_QUALIFICATION_MARKERS = (
    "PASS deployment cannot select test time",
    "PASS multipart 100/300 timestamp, bytes and retirement",
    "PASS plain 200 timestamp, bytes, restart and retirement",
    "PASS absent source rejected native multipart leases",
    "PASS invalid time rejected native plain leases",
    "PASS wrong domain rejected native multipart leases",
    "PASS reception event rejected native plain leases",
    "PASS missing agreements rejected before acquisition",
    "PASS incompatible agreements rejected before acquisition",
    "PASS failed receiver activation retired",
    "PASS integer 100 timestamp, bytes and retirement",
    "PASS integer 200 timestamp, bytes and retirement",
)
NATIVE_QUALIFICATION_COMPLETION = ("DEPLOY005_QUALIFICATION_COMPLETE "
                                  "(test-generated integration start, exact Image bytes, fixtures retired)")
SOFTWARE_TARGETS = (
    Contract("aravis-adapter", "aravis_adapter_tests", (), "20 Aravis adapter scenarios passed",
             tuple((f"PASS {n}", 1) for n in ADAPTER_SCENARIOS), (RUNTIME_LINE,), **_ONE),
    Contract("aravis-register-contract", "aravis_register_tests", (), "native Aravis register contracts passed",
             **_ONE, timeout=30),
    Contract("aravis-mel-embedding", "aravis_embedding_probe", (),
             "PASS Aravis MEL configuration-path and negative timestamp-admission embedding probe",
             allowed_prefixes=("Aravis runtime 0.8.36 loaded from ",), **_ONE),
    Contract("aravis-stream-contract", "aravis_stream_contract_tests", (), "19 Aravis stream contract scenarios passed",
             tuple((f"PASS {n}", 1) for n in STREAM_SCENARIOS), (RUNTIME_LINE,), **_ONE),
    Contract("aravis-mono12-simulated", "aravis_mono12_tests", (), MONO.format("Mono12"), **_ONE, timeout=30),
    Contract("aravis-mono16-simulated", "aravis_mono12_tests", ("mono16",), MONO.format("Mono16"), **_ONE, timeout=30),
    Contract("aravis-timestamp-contract", "aravis_timestamp_contract_tests", (),
             "18 Aravis timestamp contract scenarios passed (virtual-clock MEL publication is test-qualified only; "
             "no hardware timestamp qualification)",
             tuple((f"PASS {n}", 1) for n in TIMESTAMP_SCENARIOS), ("  ", RUNTIME_LINE), **_ONE, timeout=600),
    Contract("aravis-gige-loopback-full", **_FULL),
    Contract("aravis-multistream-contract", arguments=(), completion="ARAVIS_MULTISTREAM_COMPLETE default",
             **dict(_MULTI, allowed_prefixes=MULTISTREAM_LABELS + (RECEIVE_BUFFER_ADVISORY,)), timeout=90),
    # CTest runs tests/aravis_selected_timing_compatibility.py, which launches
    # this native mode into a temporary directory and then the analyzer. Here
    # the runner launches the native mode itself into a fresh directory it
    # creates, then applies the SAME analyzer validation (post_validation).
    Contract("aravis-selected-timing", arguments=("timing",),
             completion="ARAVIS_MULTISTREAM_COMPLETE timing (evidence directory)",
             output_directory=True, post_validation="selected-timing", **_MULTI, timeout=45),
    Contract("aravis-auxiliary-payload", arguments=("auxiliary",), completion="ARAVIS_MULTISTREAM_COMPLETE auxiliary",
             path_markers=(("PASS prepared MEL batch: 2 receivers, 3 products, 1 Start, 1 Stop, dormant leases retired", 1),
                           ("PASS strict Aravis admission refused and pinned finalizer attempted writes verified", 1),
                           # GIGE-MEL-MSTREAM-007 completion marker in the same fixed target.
                           ("PASS native multi-image timing: ConfigSet, ordered device-wide writes, restart freeze, "
                            "partial failure and drift refusal", 1),
                           ("PASS native timing recovery: zero exposure repaired without acquisition activity; layout drift refused", 1)),
             **dict(_MULTI, allowed_prefixes=_MULTI["allowed_prefixes"] + (
                 "Wire retirement ", "Native timing writes:", "Native zero-exposure repair:")),
             timeout=60),
    Contract("aravis-product-image-fov", arguments=("optics",), completion="ARAVIS_MULTISTREAM_COMPLETE optics",
             **_MULTI, timeout=45),
    Contract("aravis-diagnostic-help", "gige_mel_aravis_diagnostic", ("--help",), HELP_COMPLETION,
             (("Usage:", 1), ("Commands:", 1)), ("  ",) + HELP_LINES, **_ONE),
    # GIGE-MEL-DEPLOY-003-R1: the actual exported native getAPI_Manager,
    # reached only through dlopen by a standalone consumer, composing version 3
    # deployments with the two test-only matched profile modules over the
    # controlled loopback wire camera. Admission only.
    Contract("native-deployment-image-agreements", "native_agreement_consumer", (), NATIVE_ADMISSION_COMPLETION,
             tuple((line, 1) for line in NATIVE_ADMISSION_MARKERS), NATIVE_ADMISSION_PREFIXES,
             required_options=_SOFTWARE + (("GIGE_MEL_BUILD_NATIVE_FACTORY", "ON"),), single_process=True,
             udp_3956=True, timeout=300, build_arguments=NATIVE_ADMISSION_ARGUMENTS,
             required_project_objects=NATIVE_ADMISSION_OBJECTS),
    Contract("native-qualification-image-delivery", "native_qualification_consumer", (), NATIVE_QUALIFICATION_COMPLETION,
             tuple((line, 1) for line in NATIVE_QUALIFICATION_MARKERS), ("Qualification factory: ", "  product ",
                 "gige-mel getAPI_Manager: unknown deployment instance member", RECEIVE_BUFFER_ADVISORY),
             required_options=_SOFTWARE + (("GIGE_MEL_BUILD_NATIVE_FACTORY", "ON"),
                                           ("GIGE_MEL_BUILD_NATIVE_QUALIFICATION", "ON")),
             single_process=True, udp_3956=True, timeout=120, build_arguments=NATIVE_QUALIFICATION_ARGUMENTS,
             required_project_objects=NATIVE_QUALIFICATION_OBJECTS),
)
# CTest registration (cmake/GigeMelAravis.cmake) -> equivalent runner target.
CTEST_EQUIVALENTS = {
    "aravis_adapter": "aravis-adapter", "aravis_register_contract": "aravis-register-contract",
    "aravis_mel_embedding": "aravis-mel-embedding", "aravis_stream_contract": "aravis-stream-contract",
    "aravis_mono12_simulated": "aravis-mono12-simulated", "aravis_mono16_simulated": "aravis-mono16-simulated",
    "aravis_timestamp_contract": "aravis-timestamp-contract",
    "aravis_gige_loopback_contract": "aravis-gige-loopback-full",
    "aravis_multistream_contract": "aravis-multistream-contract", "aravis_selected_timing": "aravis-selected-timing",
    "aravis_auxiliary_payload": "aravis-auxiliary-payload", "aravis_product_image_fov": "aravis-product-image-fov",
    "aravis_diagnostic_help": "aravis-diagnostic-help",
    "native_deployment_image_agreements": "native-deployment-image-agreements",
    "native_qualification_image_delivery": "native-qualification-image-delivery",
}
# The file that makes each registration. Every other one is made in
# cmake/GigeMelAravis.cmake (GIGE-MEL-DEPLOY-003-R1).
CTEST_SOURCES = {"native_deployment_image_agreements": "CMakeLists.txt",
                 "native_qualification_image_delivery": "CMakeLists.txt"}
ARAVIS_CMAKE = "cmake/GigeMelAravis.cmake"
# GIGE-MEL-QA-PASS-REGEX: registrations that CTest runs through the fail-closed
# launcher (child exit 0 and the target's exact completion line once). The
# runner still launches the contract's executable itself; the matrix unwraps
# exactly this form and checks the inner command as before.
CTEST_LAUNCHER = "tests/run_with_marker.cmake"
CTEST_LAUNCHED = {"native_deployment_image_agreements": 110}  # registration -> CHILD_TIMEOUT (s)


def ctest_source(registration: str) -> str:
    return CTEST_SOURCES.get(registration, ARAVIS_CMAKE)

CONTRACTS = {c.name: c for c in (
    *SOFTWARE_TARGETS,
    # QA-003 controls: untracked scratch copies with ONE documented change in
    # tools/aravis_diagnostic.cpp `capture` (a deliberate project race, or a
    # hang). Both run the complete loopback selection. The race control must
    # be rejected for the CHILD's TSan report. The timeout control's fixed
    # deadline expires while the collector-launched capture hangs; it must be
    # rejected for the timeout with the whole process tree terminated and reaped.
    Contract("control-aravis-loopback-child-race", **_FULL, negative_control=True, scratch_source=True),
    Contract("control-aravis-loopback-child-timeout", **dict(_FULL, timeout=60), negative_control=True,
             scratch_source=True),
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
    # QA-003: a BUILD_ALWAYS ExternalProject (the Cognex and test profile
    # modules, loaded at run time by some Aravis tests) is ALWAYS dirty in the
    # parent graph through its stamp nodes. Only those stamp nodes are
    # discounted; the nested sub-build itself must then report no work.
    external = set(re.findall(r"([\w.+-]+)-prefix/src/\1-stamp/", "\n".join(rebuilt)))
    if external:
        names = "|".join(re.escape(n) for n in sorted(external))
        stamp = re.compile(rf"explain: (output )?((?:{names})-prefix/src/(?:{names})-stamp/\S+|"
                           rf"CMakeFiles/(?:{names})(?:-complete)?)( |$)")
        rebuilt = [line for line in rebuilt if not stamp.search(line)]
        for nested in sorted(p.parent for p in build.glob("*/build.ninja") if (p.parent / "CMakeCache.txt").is_file()):
            sub = subprocess.run(["ninja", "-C", str(nested), "-n", "-d", "explain"], capture_output=True,
                                 text=True, check=False)
            if sub.returncode != 0 or "explain:" in sub.stderr:
                raise LaneError(f"nested build {nested.name} is out of date: {sub.stderr.strip()[:160]}")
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


def resolve_build_arguments(contract: Contract, build: Path) -> tuple[str, ...]:
    """GIGE-MEL-DEPLOY-003-R1: the contract's fixed build-relative arguments as
    existing absolute paths inside the admitted build tree (never caller input)."""
    root = os.path.realpath(build) + os.sep
    resolved = []
    for relative in contract.build_arguments:
        path = os.path.realpath(build / relative)
        if not path.startswith(root) or not os.path.exists(path):
            raise LaneError(f"fixed build argument {relative} is not present in the admitted build tree {build}")
        resolved.append(path)
    return tuple(resolved)


def verify_project_objects(contract: Contract, paths: list[str], audit: dict, build: Path) -> dict:
    """GIGE-MEL-DEPLOY-003-R1: every required dynamically loaded project object
    was initialized in the launched process exactly once, from the admitted
    build tree, and carries the audit's instrumentation evidence."""
    root = os.path.realpath(build) + os.sep
    evidence = {}
    for name in contract.required_project_objects:
        found = sorted({p for p in paths if Path(p).name.startswith(name)})
        if len(found) != 1:
            raise LaneError(f"required project object {name}: expected exactly one loaded copy, found {found}")
        path = found[0]
        record = (audit.get("project_objects") or {}).get(path)
        if not path.startswith(root) or not record or not record.get("project_units"):
            raise LaneError(f"required project object {path} is not an instrumented object of the build tree {build}")
        evidence[name] = {"path": path, **record}
    return evidence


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
    # GIGE-MEL-QA-003 (PR #80 finding): the markers must also appear in their
    # declared order, each repeated marker contiguously in the sequence.
    declared = [marker for marker, count in contract.path_markers for _ in range(count)]
    markers = {marker for marker, _ in contract.path_markers}
    observed = [line for line in lines if line in markers]
    if observed != declared:
        wrong = next(i for i, (a, b) in enumerate(zip(observed, declared)) if a != b)
        raise LaneError(f"path markers out of declared order at position {wrong + 1}: "
                        f"{observed[wrong][:100]!r} where {declared[wrong][:100]!r} is required")
    if done != len(lines) - 1:
        raise LaneError(f"output after the completion line: {lines[done + 1][:120]}")
    expected = {contract.completion, *(marker for marker, _ in contract.path_markers)}
    for line in lines:
        if line not in expected and not line.startswith(contract.allowed_prefixes or ("\0",)):
            raise LaneError(f"unexpected output line: {line[:160]}")


# --------------------------------------------------------------------------
# Process tree, loopback port and serialization (GIGE-MEL-QA-003)
# --------------------------------------------------------------------------

GVCP_PORT = 3956
PORT_LOCK = Path(tempfile.gettempdir()) / "gige-mel-gvcp-3956.lock"
# GIGE-MEL-QA-003-R1 process-tree retirement bounds (seconds, monotonic):
# SIGTERM to the root and every member, CLEANUP_GRACE to exit, then SIGKILL to
# everything still alive; retirement (root reaped through Popen, every member
# gone or reaped) must be complete CLEANUP_BOUND after the first signal.
CLEANUP_GRACE = 2.0
CLEANUP_BOUND = 15.0
CLEANUP_POLL = 0.02
# Last-resort bound on reaping a SIGKILLed root when retirement itself raised.
ROOT_REAP_BOUND = 5.0
# The root's combined output, written directly into the run's work area.
ROOT_OUTPUT = "root-output.txt"


def set_child_subreaper(enabled: bool) -> None:
    """Orphaned descendants (e.g. the collector's own-session diagnostics)
    are re-parented to this runner, so it can always find and reap them."""
    import ctypes
    if ctypes.CDLL(None, use_errno=True).prctl(36, int(enabled), 0, 0, 0) != 0:
        raise LaneError("PR_SET_CHILD_SUBREAPER failed")


def process_table() -> dict[int, tuple[int, int, str, int]]:
    """pid -> (ppid, pgid, state, start time in clock ticks) from /proc."""
    table = {}
    for entry in os.listdir("/proc"):
        if not entry.isdigit():
            continue
        try:
            stat = Path(f"/proc/{entry}/stat").read_text()
        except OSError:
            continue
        fields = stat[stat.rfind(")") + 2:].split()
        table[int(entry)] = (int(fields[1]), int(fields[2]), fields[0], int(fields[19]))
    return table


def descendants(ancestor: int, table: dict | None = None) -> list[int]:
    table = table if table is not None else process_table()
    found, frontier = [], [ancestor]
    while frontier:
        parent = frontier.pop()
        for pid, (ppid, *_) in table.items():
            if ppid == parent and pid not in found:
                found.append(pid)
                frontier.append(pid)
    return found


def preexisting() -> dict[int, int]:
    """The runner's descendants before a run, keyed pid -> start time, so a
    recycled PID is never mistaken for one of them (QA-003-R1)."""
    table = process_table()
    return {pid: table[pid][3] for pid in descendants(os.getpid(), table)}


def excluded(pid: int, start: int, exclude: dict[int, int]) -> bool:
    return exclude.get(pid) == start


def command_line(pid: int) -> list[str]:
    try:
        return [a.decode(errors="replace") for a in Path(f"/proc/{pid}/cmdline").read_bytes().split(b"\0") if a]
    except OSError:
        return []


def tree_members(exclude: dict[int, int], table: dict | None = None) -> list[int]:
    """Live or zombie processes of the qualification tree: descendants of this
    runner that are neither one of EXCLUDE (the runner's pre-existing
    descendants, pid -> start time; never part of the run) nor below one. As
    a child subreaper the runner adopts orphans (e.g. the collector's
    own-session diagnostics), so they remain members. Includes the root while
    it exists."""
    table = table if table is not None else process_table()
    found, frontier = [], [os.getpid()]
    while frontier:
        parent = frontier.pop()
        for pid, (ppid, _, _, start) in table.items():
            if ppid == parent and not excluded(pid, start, exclude) and pid not in found:
                found.append(pid)
                frontier.append(pid)
    return found


def in_tree(pid: int, exclude: dict[int, int]) -> bool:
    """Whether PID descends from this runner without passing through an
    excluded process, re-read from /proc (parent chain)."""
    me, seen = os.getpid(), set()
    while pid not in seen and pid > 1:
        seen.add(pid)
        try:
            stat = Path(f"/proc/{pid}/stat").read_text()
        except OSError:
            return False
        fields = stat[stat.rfind(")") + 2:].split()
        if excluded(pid, int(fields[19]), exclude):
            return False
        pid = int(fields[1])
        if pid == me:
            return True
    return False


def signal_member(pid: int, sig: int, exclude: dict[int, int]) -> bool:
    """Signal ONE non-root tree member through a pidfd. The descriptor pins
    the process, and membership is re-verified once it is held, so a recycled
    PID of an unrelated process is never signalled. False if it is gone or no
    longer a member."""
    import signal as signals
    try:
        fd = os.pidfd_open(pid)
    except ProcessLookupError:
        return False
    try:
        if not in_tree(pid, exclude):
            return False
        signals.pidfd_send_signal(fd, sig)
        return True
    except ProcessLookupError:
        return False
    finally:
        os.close(fd)


def reap_adopted(exclude: dict[int, int], root: int, table: dict) -> list[int]:
    """Reap exited members that are children of this runner (adopted orphans),
    each by its own PID; never waitpid(-1). The root is NEVER reaped here: it
    stays owned by its Popen object, which alone reaps it."""
    reaped = []
    for pid in tree_members(exclude, table):
        if pid != root and table[pid][0] == os.getpid() and table[pid][2] == "Z":
            try:
                if os.waitpid(pid, os.WNOHANG)[0] == pid:
                    reaped.append(pid)
            except ChildProcessError:
                pass
    return reaped


def retire_tree(process: subprocess.Popen, exclude: dict[int, int], grace: float | None = None,
                bound: float | None = None) -> dict:
    """GIGE-MEL-QA-003-R1 bounded retirement of the WHOLE qualification tree:
    the root, owned and reaped only through PROCESS (Popen), and every other
    member, including adopted descendants (reaped here by PID).

    SIGTERM goes to the live root and every live member (and to members that
    appear later), then after GRACE SIGKILL goes to everything still alive,
    repeated until retirement. Every wait is a non-blocking poll against one
    monotonic deadline, BOUND after the start. Retirement is complete only
    when the root has been reaped by Popen and no member, live or zombie,
    remains. Survivors never raise here: the outcome is returned and the
    caller rejects an incomplete retirement explicitly."""
    grace = CLEANUP_GRACE if grace is None else grace
    bound = CLEANUP_BOUND if bound is None else bound
    started = time.monotonic()
    root = process.pid
    exited_before = process.poll() is not None
    signalled: dict[int, dict] = {}
    adopted: set[int] = set()
    reaped: set[int] = set()

    def note(pid: int, sig: int, argv: list[str]) -> None:
        entry = signalled.setdefault(pid, {"pid": pid, "argv": argv, "root": pid == root, "signals": []})
        entry["signals"].append(sig)

    def signal_all(sig: int, new_only: bool) -> None:
        # Popen.send_signal polls first, so a reaped root (whose PID could be
        # reused) is never signalled; an unreaped root's PID cannot be reused.
        if process.poll() is None and not (new_only and root in signalled):
            argv = command_line(root)
            process.send_signal(sig)
            note(root, sig, argv)
        table = process_table()
        for pid in tree_members(exclude, table):
            if pid == root or table[pid][2] == "Z" or (new_only and pid in signalled):
                continue
            argv = command_line(pid)
            if signal_member(pid, sig, exclude):
                note(pid, sig, argv)

    def retired() -> bool:
        process.poll()
        table = process_table()
        adopted.update(p for p in tree_members(exclude, table) if p != root and table[p][0] == os.getpid())
        reaped.update(reap_adopted(exclude, root, table))
        return process.returncode is not None and not [p for p in tree_members(exclude) if p != root]

    escalated_at = None
    if not retired():
        signal_all(15, new_only=False)
        while not retired():
            elapsed = time.monotonic() - started
            if elapsed >= bound:
                break
            if elapsed >= grace:
                escalated_at = escalated_at if escalated_at is not None else round(elapsed, 3)
                signal_all(9, new_only=False)
            else:
                signal_all(15, new_only=True)
            time.sleep(CLEANUP_POLL)
    table = process_table()
    survivors = [{"pid": p, "ppid": table[p][0], "state": table[p][2], "argv": command_line(p)}
                 for p in tree_members(exclude, table) if p != root]
    if process.returncode is None:
        survivors.insert(0, {"pid": root, "root": True, "state": table.get(root, (0, 0, "?"))[2],
                             "argv": command_line(root)})
    root_signals = signalled.get(root, {}).get("signals", [])
    disposition = ("exited before cleanup" if exited_before else "NOT REAPED" if process.returncode is None
                   else "killed (SIGKILL)" if 9 in root_signals else "terminated (SIGTERM)")
    return {"complete": not survivors, "grace_seconds": grace, "bound_seconds": bound,
            "seconds": round(time.monotonic() - started, 3), "escalated_to_sigkill_at": escalated_at,
            "root": {"pid": root, "disposition": disposition, "returncode": process.returncode,
                     "reaped_by": "Popen" if process.returncode is not None else None},
            "signalled": list(signalled.values()), "adopted": sorted(adopted), "reaped_adopted": sorted(reaped),
            "survivors": survivors}


def emergency_retirement(process: subprocess.Popen, exclude: dict[int, int], error: BaseException) -> dict:
    """retire_tree() itself raised. Best effort, still bounded: SIGKILL the
    root through Popen and reap it within ROOT_REAP_BOUND, SIGKILL every
    member still found, then record what remains. Always incomplete: a
    cleanup error rejects the run whatever happened afterwards."""
    started = time.monotonic()
    notes: list[str] = []
    survivors: list[dict] = []
    try:
        if process.poll() is None:
            process.kill()
    except OSError as failure:
        notes.append(f"root: {type(failure).__name__}: {failure}")
    try:
        # Poll (never block) until the root is reaped and no member remains,
        # or ROOT_REAP_BOUND expires: SIGKILL live members, reap adopted ones.
        while True:
            process.poll()
            table = process_table()
            for pid in tree_members(exclude, table):
                if pid != process.pid and table[pid][2] != "Z":
                    signal_member(pid, 9, exclude)
            reap_adopted(exclude, process.pid, table)
            table = process_table()
            survivors = [{"pid": p, "ppid": table[p][0], "state": table[p][2], "argv": command_line(p)}
                         for p in tree_members(exclude, table) if p != process.pid]
            if (process.returncode is not None and not survivors) or time.monotonic() - started >= ROOT_REAP_BOUND:
                break
            time.sleep(CLEANUP_POLL)
    except Exception as failure:  # noqa: BLE001 - recorded; the run is rejected regardless
        notes.append(f"members: {type(failure).__name__}: {failure}")
    if process.returncode is None:
        survivors.insert(0, {"pid": process.pid, "root": True, "state": "?", "argv": command_line(process.pid)})
    return {"complete": False, "error": f"{type(error).__name__}: {error}", "emergency_notes": notes,
            "seconds": round(time.monotonic() - started, 3), "bound_seconds": ROOT_REAP_BOUND,
            "root": {"pid": process.pid, "disposition": "emergency SIGKILL" if process.returncode is not None
                     else "NOT REAPED", "returncode": process.returncode,
                     "reaped_by": "Popen" if process.returncode is not None else None},
            "signalled": [], "adopted": [], "reaped_adopted": [], "survivors": survivors}


def cleanup_failure(outcome: dict) -> str:
    """The explicit rejection reason for an incomplete retirement."""
    names = ", ".join(f"{'root ' if s.get('root') else ''}{s['pid']} [{s['state']}] "
                      f"{' '.join(s['argv'][:2])[:80]}" for s in outcome["survivors"])
    error = f"; cleanup raised {outcome['error']}" if outcome.get("error") else ""
    return (f"process-tree cleanup INCOMPLETE after {outcome['seconds']} s (bound {outcome['bound_seconds']} s)"
            f"{error}: {len(outcome['survivors'])} process(es) not retired" + (f": {names}" if names else ""))


def udp_port_holders(port: int = GVCP_PORT) -> list[str]:
    """Local UDP endpoints bound to PORT in this network namespace."""
    holders = []
    for table in ("/proc/net/udp", "/proc/net/udp6"):
        try:
            lines = Path(table).read_text().splitlines()[1:]
        except OSError:
            continue
        for line in lines:
            local = line.split()[1]
            if int(local.rsplit(":", 1)[1], 16) == port:
                holders.append(f"{table}:{local}")
    return holders


def await_port_free(bound: float) -> list[str]:
    end = time.monotonic() + bound
    while (holders := udp_port_holders()) and time.monotonic() < end:
        time.sleep(0.1)
    return holders


# --------------------------------------------------------------------------
# E3 native-child plan (GIGE-MEL-QA-003). Fixed: it mirrors
# tests/aravis_gige_loopback_contract.cpp evidence_collection() and
# scripts/aravis_evidence.py collect(); nothing here is caller-selected.
# --------------------------------------------------------------------------

E3_DEVICE = "Aravis-Fake-GVTest"
E3_INTERFACE = "lo"
NO_DISCOVERY = "Add interface"
# (role, arguments after the diagnostic path, expected exit, required output, discovery expected)
E3_DIRECT = (
    ("help", ("--help",), 0, HELP_COMPLETION, False),
    ("help-restricted", ("--discovery-interface", E3_INTERFACE, "--help"), 0, HELP_COMPLETION, False),
    ("invalid-missing-name", ("--discovery-interface",), 2,
     "--discovery-interface requires a network interface name (IFNAME)", False),
    ("invalid-empty-name", ("--discovery-interface", "", "list"), 2,
     "--discovery-interface requires a network interface name (IFNAME)", False),
    ("invalid-repeated", ("--discovery-interface", E3_INTERFACE, "--discovery-interface", E3_INTERFACE, "list"), 2,
     "--discovery-interface was given more than once", False),
    ("invalid-malformed", ("--discovery-interface=lo", "list"), 2,
     "malformed option '--discovery-interface=lo'", False),
    ("nonexistent-interface", ("--discovery-interface", "gige-no-such0", "list"), 1,
     "error (discovery_interface): network interface 'gige-no-such0' does not exist", False),
    ("wrong-device-id", ("--discovery-interface", E3_INTERFACE, "inspect", "NOT-" + E3_DEVICE), 1,
     "no other device or alias was tried", True),
)
E3_COLLECTED = ("inspect", "capture", "time-probe")
E3_COLLECTED_OUTPUT = {
    "inspect": f"Device {E3_DEVICE} via GigEVision (read-only inspection)",
    "capture": f"Captured device {E3_DEVICE}: 64x48 Mono8",
    "time-probe": f"Observed 8 frame(s) from {E3_DEVICE} via ArvGvDevice; wrote ",
}
EVIDENCE_SUCCESS = "EVIDENCE_COLLECTED_AND_VERIFIED (NOT hardware/timestamp qualification)"


def read_jsonl(path: Path) -> list[dict]:
    if not path.is_file():
        return []
    return [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]


def without_flag_dumps(text: str) -> str:
    """Remove every complete help=1 flag dump (one per TSan process)."""
    while "Available flags for ThreadSanitizer:\n" in text:
        try:
            _, text = split_flags(text)
        except LaneError:
            break
    return text


def scan_child_reports(records: Path) -> None:
    """Any sanitizer/runtime diagnostic in ANY retained child output rejects
    the run, whatever the orchestration concluded (checked first)."""
    outputs = sorted(records.glob("e3-launch-*.log")) + sorted((records / "e3-bundle").glob("*.std*.txt"))
    for path in outputs:
        for line in without_flag_dumps(path.read_text(errors="replace")).splitlines():
            if DIAGNOSTIC.search(line):
                raise LaneError(f"native child {path.name}: sanitizer/runtime diagnostic: {line.strip()[:160]}")


@dataclass
class ChildContext:
    """Per-run facts shared by every child check."""
    prefix: Path
    digests: dict
    build: Path
    repository: Path
    runtime: str
    hooks: tuple
    traces: Path
    diagnostic: str
    python: str
    script: str
    audited: dict = field(default_factory=dict)


def native_child(ctx: ChildContext, pid: int, role: str, argv: list, output: str, exit_code, expected_exit: int,
                 required: str, discovery: bool | None) -> dict:
    """Complete evidence for ONE native diagnostic invocation: its own loader
    trace, runtime, hooks, single flag dump, dependencies, exit and output."""
    try:
        if not argv or argv[0] != ctx.diagnostic:
            raise LaneError(f"launched {argv[:1]}, not the admitted diagnostic {ctx.diagnostic}")
        trace = process_trace(ctx.traces, pid)
        verify_program(trace, ctx.diagnostic)
        paths = initialized(trace)
        evidence = {"role": role, "pid": pid, "argv": argv, "exit_code": exit_code, "expected_exit": expected_exit,
                    "tsan_runtime": verify_runtime(paths, ctx.digests["tsan-runtime"])}
        evidence["hook_bindings"] = verify_hook_bindings(trace, ctx.runtime, ctx.hooks)
        if output.count("Available flags for ThreadSanitizer:\n") != 1:
            raise LaneError("reporting configuration not established: expected exactly one effective-flag dump")
        flags, rest = split_flags(output)
        evidence["effective_flags"] = verify_flags(flags)
        evidence["libraries"] = verify_loaded(ctx.prefix, trace, ctx.digests)
        key = tuple(sorted(set(paths)))
        if key not in ctx.audited:
            ctx.audited[key] = audit_loaded_objects(paths, ctx.runtime, ctx.build, ctx.repository)
        evidence["loaded_objects"] = ctx.audited[key]
        diagnostics = [line for line in rest.splitlines() if DIAGNOSTIC.search(line)]
        if diagnostics:
            raise LaneError(f"sanitizer/runtime diagnostic: {diagnostics[0].strip()[:160]}")
        if exit_code != expected_exit:
            raise LaneError(f"exit status {exit_code}, expected {expected_exit}")
        if required not in rest:
            raise LaneError(f"required output missing: {required!r}")
        if discovery is False and NO_DISCOVERY in rest:
            raise LaneError("device discovery started in a case that must refuse before any discovery")
        if discovery and (f"{NO_DISCOVERY} 127.0.0.1 " not in rest
                          or f"discovery restricted to interface {E3_INTERFACE} (UP, IPv4" not in rest):
            raise LaneError("restricted loopback discovery is not evidenced")
        evidence["functional"] = required
        return evidence
    except LaneError as error:
        raise LaneError(f"native child {role} (pid {pid}): {error}") from None


def orchestration_child(ctx: ChildContext, pid: int, role: str, argv: list, exit_code, expected_exit: int,
                        output: str, required: str) -> dict:
    """A Python collector/verifier: identity and role only. NOT instrumented."""
    where = f"orchestration child {role} (pid {pid})"
    if argv[:2] != [ctx.python, ctx.script]:
        raise LaneError(f"{where}: launched {argv[:2]}, not {ctx.python} {ctx.script}")
    verify_program(process_trace(ctx.traces, pid), ctx.python)
    if exit_code != expected_exit:
        raise LaneError(f"{where}: exit status {exit_code}, expected {expected_exit}")
    if required not in output:
        raise LaneError(f"{where}: required output missing: {required!r}")
    return {"role": role, "pid": pid, "argv": argv, "exit_code": exit_code, "expected_exit": expected_exit,
            "interpreter": {"path": ctx.python, "sha256": sha256_path(ctx.python)},
            "script": {"path": ctx.script, "sha256": sha256_path(ctx.script)},
            "tsan_instrumented": False, "functional": required}


def collect_argv(ctx: ChildContext, bundle: str) -> list[str]:
    return [ctx.python, ctx.script, "collect", "--diagnostic", ctx.diagnostic, "--device-id", E3_DEVICE,
            "--discovery-interface", E3_INTERFACE, "--output", bundle, "--acquire", "--frames", "8"]


def collected_argv(ctx: ChildContext, bundle: str, name: str) -> list[str]:
    argv = [ctx.diagnostic, "--discovery-interface", E3_INTERFACE, name, E3_DEVICE]
    if name == "capture":
        argv.append(f"{bundle}/capture.pgm")
    if name == "time-probe":
        argv += ["8", f"{bundle}/time-probe.jsonl"]
    return argv


def verify_e3_children(ctx: ChildContext, records: Path, root_pid: int) -> dict:
    """Associate and check every E3 launch against the fixed plan: 8 direct
    diagnostics, collect (3 native diagnostics), repeated collect (none),
    offline verify (none). Nothing unexamined may have run."""
    launches = read_jsonl(records / "e3-launches.jsonl")
    plan = len(E3_DIRECT) + 3
    if len(launches) != plan:
        raise LaneError(f"E3 launch records: {len(launches)} != {plan} (missing or extra child evidence)")
    for index, launch in enumerate(launches, 1):
        if launch.get("launch") != index or not launch.get("exited") or "signal" in launch:
            raise LaneError(f"E3 launch {index}: abnormal or out-of-order record {launch}")
        if Path(launch["log"]) != records / f"e3-launch-{index:02d}.log" or not Path(launch["log"]).is_file():
            raise LaneError(f"E3 launch {index}: own output log missing")
    native, orchestration = [], []
    for launch, (role, args, expected, required, discovery) in zip(launches, E3_DIRECT):
        if launch["argv"] != [ctx.diagnostic, *args]:
            raise LaneError(f"E3 launch {launch['launch']} ({role}): argv {launch['argv'][1:]} != {list(args)}")
        native.append(native_child(ctx, launch["pid"], role, launch["argv"], Path(launch["log"]).read_text(
            errors="replace"), launch["exit_code"], expected, required, discovery))
    first, repeat, offline = launches[len(E3_DIRECT):]
    bundle = first["argv"][10] if len(first["argv"]) > 10 else ""
    if Path(bundle).name != "bundle" or first["argv"] != collect_argv(ctx, bundle) or repeat["argv"] != first["argv"]:
        raise LaneError(f"E3 collector argv differs from the fixed plan: {first['argv'][2:]}")
    moved = str(Path(bundle).parent / "moved")
    if offline["argv"] != [ctx.python, ctx.script, "verify", "--input", moved]:
        raise LaneError(f"E3 offline verification argv differs from the fixed plan: {offline['argv'][2:]}")
    for launch, role, expected, required in ((first, "collect", 0, EVIDENCE_SUCCESS),
                                             (repeat, "collect-existing-output", 1, "File exists"),
                                             (offline, "verify-offline", 0, EVIDENCE_SUCCESS)):
        orchestration.append(orchestration_child(ctx, launch["pid"], role, launch["argv"], launch["exit_code"],
                                                 expected, Path(launch["log"]).read_text(errors="replace"), required))
    # The collector's own launch records (scripts/aravis_evidence.py).
    events = read_jsonl(records / "collector-launches.jsonl")
    expected_events = [(event, name) for name in E3_COLLECTED for event in ("started", "finished")]
    if [(e.get("event"), e.get("name")) for e in events] != expected_events:
        raise LaneError(f"collector launch records {[(e.get('event'), e.get('name')) for e in events]} "
                        f"!= {expected_events} (a repeated collection or verification must launch none)")
    collected_pids = []
    for name in E3_COLLECTED:
        started, finished = [e for e in events if e["name"] == name]
        if (started["collector_pid"], finished["collector_pid"]) != (first["pid"], first["pid"]):
            raise LaneError(f"collected {name} was not launched by the first collector")
        if started["argv"] != collected_argv(ctx, bundle, name) or started["pid"] != finished["pid"]:
            raise LaneError(f"collected {name}: argv/PID differs from the fixed plan: {started['argv'][1:]}")
        if (finished.get("exit_code"), finished.get("status")) != (0, "succeeded"):
            raise LaneError(f"collected {name}: {finished.get('status')} (exit {finished.get('exit_code')})")
        streams = [records / "e3-bundle" / f"{name}.{s}.txt" for s in ("stderr", "stdout")]
        if not all(p.is_file() for p in streams):
            raise LaneError(f"collected {name}: retained stdout/stderr missing")
        output = "".join(p.read_text(errors="replace") for p in streams)
        native.append(native_child(ctx, started["pid"], name, started["argv"], output, finished["exit_code"], 0,
                                   E3_COLLECTED_OUTPUT[name], True))
        collected_pids.append(started["pid"])
    # Every loader trace must belong to an examined process.
    known = {root_pid, *(launch["pid"] for launch in launches), *collected_pids}
    traced = {int(p.name.split(".", 1)[1]) for p in ctx.traces.glob("ld.*")}
    if traced - known:
        raise LaneError(f"unexamined process(es) ran (loader traces without an E3 plan entry): "
                        f"{sorted(traced - known)}")
    return {"native_diagnostic_invocations": len(native), "orchestration_invocations": len(orchestration),
            "native": native, "orchestration": orchestration}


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


@dataclass
class Execution:
    """One bounded execution: the root's own status within the deadline (None
    on timeout), its complete output, and the process-tree retirement outcome."""
    returncode: int | None
    raw: str
    seconds: float
    pid: int
    cleanup: dict
    process: subprocess.Popen | None = field(default=None, repr=False)  # the root's owner (Popen)


def execute(admitted: Admitted, contract: Contract, env: dict, timeout: int,
            extra: tuple[str, ...], output: Path) -> Execution:
    """Run the admitted inode with every wait bounded (QA-003-R1).

    As a child subreaper the runner adopts every orphaned descendant. After
    the root exits, or when the deadline expires, retire_tree() retires the
    whole tree (root through Popen, adopted members by PID) within
    CLEANUP_BOUND. If retirement itself raises, emergency_retirement() still
    kills and reaps the root within a bound. Output goes to OUTPUT, a file in
    the run's work area (not a pipe: an orphan holding the descriptor can never
    block collection), so it is retained whatever happens afterwards."""
    started = time.monotonic()
    before = preexisting()
    set_child_subreaper(True)
    try:
        with open(output, "wb") as out:
            process = subprocess.Popen([admitted.path, *contract.arguments, *extra],
                                       executable=f"/proc/self/fd/{admitted.fd}", pass_fds=(admitted.fd,),
                                       cwd=os.path.dirname(admitted.path), env=env, stdout=out,
                                       stderr=subprocess.STDOUT, start_new_session=True)
        returncode = None
        try:
            returncode = process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            pass
        finally:
            try:
                outcome = retire_tree(process, before)
            except Exception as error:  # noqa: BLE001 - converted into an explicit rejection
                outcome = emergency_retirement(process, before, error)
    finally:
        set_child_subreaper(False)
    raw = output.read_bytes().decode(errors="replace")
    return Execution(returncode, raw, time.monotonic() - started, process.pid, outcome, process)


def build_python(build: Path) -> str:
    """The interpreter the build tree records (CTest's ${Python3_EXECUTABLE})."""
    cache = read_cache(build)
    python = cache.get("_Python3_EXECUTABLE") or cache.get("Python3_EXECUTABLE", "")
    if not python or not os.path.isfile(python):
        raise LaneError("build tree records no Python3 interpreter for orchestration")
    return python


def post_validate(contract: Contract, output_directory: Path, home: Path, python: str,
                  observed: dict | None = None, timeout: float | None = None) -> str:
    """Fixed post-run functional validation of the runner-created directory.

    QA-003-R1: the shared validate() of tests/aravis_selected_timing_compatibility.py
    runs the analyzer under PYTHON (the build's recorded interpreter, as in
    CTest) with that module's documented ANALYZER_TIMEOUT. OBSERVED receives
    the invocation as UNINSTRUMENTED orchestration (interpreter, compatibility
    script and analyzer paths with SHA-256, argv, deadline, status, duration
    and outcome), on failure too. A timeout or a failed check rejects."""
    observed = {} if observed is None else observed
    if contract.post_validation != "selected-timing":
        raise LaneError(f"unknown post-run validation {contract.post_validation!r}")
    import importlib.util
    path = home / "tests" / "aravis_selected_timing_compatibility.py"
    spec = importlib.util.spec_from_file_location("aravis_selected_timing_compatibility", path)
    if spec is None or spec.loader is None or not path.is_file():
        raise LaneError(f"selected-timing analyzer validation unavailable: {path}")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    deadline = module.ANALYZER_TIMEOUT if timeout is None else timeout
    observed.update(role="selected-timing-analyzer", tsan_instrumented=False,
                    interpreter={"path": python, "sha256": sha256_path(python)},
                    compatibility_script={"path": str(path), "sha256": sha256_path(path)},
                    script={"path": str(module.ANALYZER), "sha256": sha256_path(module.ANALYZER)})
    observed["invocation"] = invocation = {}
    try:
        summary = module.validate(output_directory, python=python, timeout=deadline, observed=invocation)
    except SystemExit as failure:
        invocation.setdefault("outcome", "rejected before the analyzer ran")
        raise LaneError(f"selected-timing analyzer validation failed: {failure}") from None
    if not isinstance(summary, str) or not summary.startswith("Selected observer/analyzer: 3 reports validated"):
        raise LaneError("selected-timing analyzer validation produced no result")
    return summary


def e3_context(contract: Contract, build: Path, repository: Path, prefix: Path, digests: dict,
               runtime: str, traces: Path) -> tuple[ChildContext, Admitted]:
    """Admit the diagnostic that E3 launches (same build tree, same checks as
    the root) and fix the interpreter/script identities of the orchestration."""
    diagnostic = admit(replace(contract, executable="gige_mel_aravis_diagnostic"),
                       build / "gige_mel_aravis_diagnostic", prefix, repository)
    python = build_python(build)
    script = str(Path(read_cache(build).get("CMAKE_HOME_DIRECTORY") or repository) / "scripts" / "aravis_evidence.py")
    return ChildContext(prefix, digests, build, repository, runtime, runtime_hooks(runtime), traces,
                        diagnostic.path, python, script), diagnostic


class PortLock:
    """Serializes UDP 3956 users across runner invocations (flock), and
    requires the port to be free before execution."""

    def __init__(self, enabled: bool):
        self.enabled, self.stream = enabled, None

    def __enter__(self):
        if self.enabled:
            import fcntl
            self.stream = open(PORT_LOCK, "a+")
            fcntl.flock(self.stream, fcntl.LOCK_EX)
            if holders := await_port_free(10):
                raise LaneError(f"UDP {GVCP_PORT} is occupied before execution: {holders}")
        return self

    def __exit__(self, *_):
        if self.stream:
            self.stream.close()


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
    admitted = diagnostic = None
    executed = False
    work = Path(tempfile.mkdtemp(prefix="gige-tsan-lane-"))
    try:
        verify_environment(environment)
        digests = provenance(prefix)
        admitted = admit(contract, executable, prefix, repository)
        evidence["executable"] = admitted.record
        if expect_sha256 and admitted.sha256 != expect_sha256:
            raise LaneError(f"executable SHA-256 {admitted.sha256} differs from expected {expect_sha256}")
        build = Path(admitted.path).parent
        traces, records, outdir, scratch = work / "traces", work / "records", work / "output", work / "tmp"
        for directory in (traces, records, outdir, scratch):
            directory.mkdir(mode=0o700)
        env = child_environment(environment, contract, prefix, traces)
        # Every temporary file of the tree (e.g. E3's evidence directory) lives
        # in the run's own work area: retained with the evidence, then removed,
        # even when a timeout kills the test before its own cleanup.
        env["TMPDIR"] = str(scratch)
        ctx = None
        if contract.children == "e3":
            # The diagnostic E3 will launch is admitted like the root, before execution.
            ctx, diagnostic = e3_context(contract, build, repository, prefix, digests,
                                         digests["tsan-runtime"], traces)
            evidence["diagnostic_executable"] = diagnostic.record
            env["GIGE_EVIDENCE_QUALIFICATION_RECORDS"] = str(records)
        extra = resolve_build_arguments(contract, build) + ((str(outdir),) if contract.output_directory else ())
        if contract.build_arguments:
            evidence["build_arguments"] = list(extra[:len(contract.build_arguments)])
        evidence["stage"] = "execution"
        deadline = timeout or contract.timeout
        with PortLock(contract.udp_3956):
            verify_unchanged(admitted)
            if diagnostic:
                verify_unchanged(diagnostic)
            executed = True
            result = execute(admitted, contract, env, deadline, extra, work / ROOT_OUTPUT)
            returncode, raw, pid, cleanup = result.returncode, result.raw, result.pid, result.cleanup
            evidence.update(returncode=returncode, seconds=round(result.seconds, 3), pid=pid, deadline=deadline,
                            cleanup=cleanup,
                            terminated_descendants=[{"pid": s["pid"], "argv": s["argv"]} for s in cleanup["signalled"]])
            if contract.udp_3956:
                evidence["udp_3956_after"] = await_port_free(5)
        if not cleanup["complete"]:
            # QA-003-R1: an unretired root or member (or a cleanup error)
            # rejects the run before anything else is concluded.
            raise LaneError((f"timed out after {deadline} s; " if returncode is None else "")
                            + cleanup_failure(cleanup))
        trace = process_trace(traces, pid)
        verify_unchanged(admitted)
        if diagnostic:
            verify_unchanged(diagnostic)
        if returncode is None:
            # A hang in any descendant (e.g. a collector-launched diagnostic)
            # fails the run; the record names what had to be terminated
            # (the root first) and how the tree was retired.
            signalled = cleanup["signalled"]
            raise LaneError(f"timed out after {deadline} s; terminated {len(signalled)} descendant process(es)"
                            + (f": {' '.join(signalled[0]['argv'][:4])}" if signalled else "")
                            + f"; root {cleanup['root']['disposition']}, tree retired in {cleanup['seconds']} s")
        if contract.udp_3956 and evidence["udp_3956_after"]:
            raise LaneError(f"UDP {GVCP_PORT} still bound after the run: {evidence['udp_3956_after']}")
        if contract.single_process:
            others = sorted(int(p.name.split(".", 1)[1]) for p in traces.glob("ld.*")) != [pid]
            if others:
                raise LaneError("a single-process target launched other processes")
        if ctx:
            evidence["stage"] = "child-processes"
            scan_child_reports(records)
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
        if contract.required_project_objects:
            evidence["required_project_objects"] = verify_project_objects(contract, paths, evidence["loaded_objects"],
                                                                          build)
        evidence["stage"] = "functional-output"
        verify_output(returncode, output, contract)
        if ctx:
            evidence["stage"] = "child-processes"
            evidence["children"] = verify_e3_children(ctx, records, pid)
        if contract.post_validation:
            evidence["stage"] = "post-validation"
            evidence["post_validation_orchestration"] = analyzer = {}
            evidence["post_validation"] = post_validate(contract, outdir, repository_home(build, repository),
                                                        build_python(build), analyzer)
        if contract.negative_control:
            evidence["stage"] = "control-undetected"
            raise LaneError("deliberate race control completed WITHOUT a sanitizer report (detection failed)")
        evidence.update(stage="complete", verdict="PASS")
    except BaseException as error:
        evidence["reason"] = str(error) if isinstance(error, LaneError) else f"{type(error).__name__}: {error}"
        raise
    finally:
        if admitted:
            os.close(admitted.fd)
        if diagnostic:
            os.close(diagnostic.fd)
        evidence["retention"] = retention = retain(work, log, executed, evidence["verdict"] == "PASS")
        if evidence["verdict"] == "PASS" and not retention["complete"]:
            # GIGE-MEL-QA-004 (PR #81 review): requested evidence that could not
            # be retained turns an otherwise passing run into a rejection.
            evidence.update(stage="evidence-retention", verdict="REJECTED", reason=(
                "every execution check passed, but the requested evidence could not be retained: "
                + "; ".join(retention["errors"])))
        if record:
            record.write_text(json.dumps(evidence, indent=1, sort_keys=True) + "\n", encoding="utf-8")
    if evidence["verdict"] != "PASS":
        raise LaneError(evidence["reason"])
    return evidence


def retain(work: Path, log: Path | None, executed: bool, passed: bool) -> dict:
    """QA-003-R1 evidence retention, run on EVERY exit path (including a
    cleanup error). With --log L: the root output to L, each loader trace to
    L.ld.<pid> and the complete work area (traces, launch records, per-launch
    logs, collector output, the run's temporary tree) to L.children/.

    The work area is removed only when every requested item was copied, or
    when nothing was executed, or for a pass for which no copy was requested.
    Otherwise it is kept in place and its path is recorded, so the only copy
    of the evidence is never deleted. GIGE-MEL-QA-004: a requested copy that
    failed keeps the work area even for a pass and sets complete=False, which
    run() turns into a rejection (stage evidence-retention)."""
    requested = bool(log and executed)
    outcome: dict = {"log": str(log) if log else None, "requested": requested, "errors": []}
    copied = False
    if requested:
        try:
            root_output = work / ROOT_OUTPUT
            log.write_bytes(root_output.read_bytes() if root_output.is_file() else b"")
            shutil.copytree(work, Path(f"{log}.children"), dirs_exist_ok=True)
            for item in (work / "traces").glob("ld.*"):
                shutil.copyfile(item, f"{log}.{item.name}")
            outcome["children"] = f"{log}.children"
            copied = True
        except OSError as error:
            outcome["errors"].append(f"{type(error).__name__}: {error}")
    outcome["complete"] = copied or not requested
    if copied or not executed or (passed and not requested):
        shutil.rmtree(work, ignore_errors=True)
        outcome["work_area"] = "removed"
    else:
        kind = "evidence whose requested copy failed" if requested else "the failure evidence"
        outcome["work_area"] = f"KEPT (only copy of {kind}): {work}"
        print(f"instrumented-dependency TSan lane: evidence kept in {work}", file=sys.stderr)
    return outcome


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
