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
import shutil
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import instrumented_tsan_lane as lane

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
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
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
int main(int argc, char** argv) {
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
        cls.temp.cleanup()

    def exe(self, name: str) -> Path:
        return self.builds / name / "lane_probe"

    def run_lane(self, name: str, contract=PROBE_CONTRACT, **options):
        record = self.builds / f"{name}-{contract.arguments}.json"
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

    def test_complete_child_output_is_retained_on_failure(self):
        log = self.builds / "race.log"
        with self.assertRaises(lane.LaneError):
            self.run_lane("good", contract=replace(PROBE_CONTRACT, arguments=("race",)), log=log)
        self.assertIn("WARNING: ThreadSanitizer: data race", log.read_text(encoding="utf-8"))
        self.assertTrue(list(self.builds.glob("race.log.ld.*")))


if __name__ == "__main__":
    unittest.main()
