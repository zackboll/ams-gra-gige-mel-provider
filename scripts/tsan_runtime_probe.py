#!/usr/bin/env python3
"""TSan runtime compatibility probe for the hosted qualification (GIGE-MEL-QA-004-R1).

Decides whether ThreadSanitizer actually works on this host and kernel by
compiling and running a small instrumented program with the qualification
compiler. Nothing is inferred from kernel settings. Two runs:

  synchronized   two threads increment a mutex-protected counter. The runtime
                 must initialize, the program must complete (exit 0), the
                 mapped TSan runtime must be the compiler's own, and there
                 must be no sanitizer or runtime diagnostic at all.
  race-control   the same program without the mutex. The runtime must report
                 the data race and exit with its report status (66). This
                 shows that the runtime that initialized also detects races.

A runtime initialization failure (e.g. "FATAL: ThreadSanitizer: unexpected
memory mapping") is a probe failure and is retained in the report.

Kernel settings are recorded as OBSERVATIONS only. Each is either verified
(with how it was read) or explicitly unavailable (with the reason). An
unreadable setting never fails the probe. For example, vm.mmap_rnd_bits is
mode 0600 and root-only. With --try-sudo, a setting the runner user cannot
read is also read (never written) through a non-interactive `sudo -n cat`.

The probe never changes a kernel setting. It never passes TSAN_OPTIONS,
loader variables or a suppression file to the probe executables.
Exit status 0 only for verdict COMPATIBLE.
"""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile
import time

SOURCE = r"""
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>

static long shared = 0;
static std::mutex guard;

int main(int argc, char** argv) {
    const bool race = argc > 1 && std::strcmp(argv[1], "race") == 0;
    auto work = [race] {
        for (int i = 0; i < 100000; ++i) {
            if (race) {
                ++shared;
            } else {
                std::lock_guard<std::mutex> lock(guard);
                ++shared;
            }
        }
    };
    std::thread first(work), second(work);
    first.join();
    second.join();
    std::ifstream maps("/proc/self/maps");
    for (std::string line; std::getline(maps, line);) {
        const auto at = line.find('/');
        if (at != std::string::npos && line.find("libtsan", at) != std::string::npos) {
            std::printf("TSAN_PROBE_RUNTIME %s\n", line.substr(at).c_str());
            break;
        }
    }
    std::ifstream personality("/proc/self/personality");
    std::string value;
    personality >> value;
    std::printf("TSAN_PROBE_PERSONALITY %s\n", value.c_str());
    std::printf("TSAN_PROBE_DONE %s %ld\n", race ? "race" : "synchronized", race ? 0L : shared);
    return 0;
}
"""

# Settings relevant to the TSan shadow layout and address-space randomization.
OBSERVED = (("kernel.randomize_va_space", "/proc/sys/kernel/randomize_va_space"),
            ("vm.mmap_rnd_bits", "/proc/sys/vm/mmap_rnd_bits"),
            ("vm.mmap_rnd_compat_bits", "/proc/sys/vm/mmap_rnd_compat_bits"),
            ("vm.overcommit_memory", "/proc/sys/vm/overcommit_memory"))
# Only these inherited variables reach the probe executables.
ENVIRONMENT_ALLOWLIST = ("PATH", "HOME", "LANG", "LC_ALL")
DIAGNOSTIC = re.compile(r"ThreadSanitizer|Sanitizer:|runtime error:|^==\d+==", re.M)
RACE_REPORT = "WARNING: ThreadSanitizer: data race"
REPORT_EXIT = 66  # the runtime's default exitcode after a report
RUN_TIMEOUT = 60
COMPILE_TIMEOUT = 120
ADDR_NO_RANDOMIZE = 0x0040000


def first_line(command: list[str]) -> str:
    try:
        result = subprocess.run(command, capture_output=True, text=True, timeout=30, check=False)
    except (OSError, subprocess.TimeoutExpired) as error:
        return f"unavailable ({type(error).__name__})"
    text = (result.stdout or result.stderr).strip()
    return text.splitlines()[0] if text else ""


def sha256(path: str) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def observe(name: str, path: str, try_sudo: bool) -> list[str]:
    """One kernel setting: verified with its value, or unavailable with the reason."""
    lines = []
    try:
        value = Path(path).read_text(encoding="utf-8").strip()
        return [f"observation {name}: verified {value} (unprivileged read)"]
    except OSError as error:
        try:
            info = os.stat(path)
            mode = f"; mode {info.st_mode & 0o777:04o} owner uid {info.st_uid}"
        except OSError:
            mode = ""
        lines.append(f"observation {name}: unavailable to the runner user "
                     f"({type(error).__name__}: {error.strerror}{mode})")
    if try_sudo:
        try:
            result = subprocess.run(["sudo", "-n", "cat", path], capture_output=True, text=True,
                                    timeout=10, check=False)
            if result.returncode == 0 and result.stdout.strip():
                lines.append(f"observation {name}: verified {result.stdout.strip()} (read as root through sudo -n)")
            else:
                reason = (result.stderr.strip().splitlines() or [f"exit {result.returncode}"])[0]
                lines.append(f"observation {name}: unavailable through sudo -n ({reason[:120]})")
        except (OSError, subprocess.TimeoutExpired) as error:
            lines.append(f"observation {name}: unavailable through sudo -n ({type(error).__name__})")
    return lines


def run_probe(executable: Path, mode: str, runtime: str, environment: dict) -> tuple[bool, str, list[str]]:
    """(passed, one-line summary, complete output lines) of one probe run."""
    argv = [str(executable)] + (["race"] if mode == "race" else [])
    started = time.monotonic()
    try:
        result = subprocess.run(argv, capture_output=True, text=True, errors="replace", env=environment,
                                timeout=RUN_TIMEOUT, check=False)
    except subprocess.TimeoutExpired:
        return False, f"FAIL (no exit within {RUN_TIMEOUT} s)", []
    except OSError as error:
        return False, f"FAIL (not executable: {error})", []
    seconds = time.monotonic() - started
    output = result.stdout + result.stderr
    lines = output.splitlines()
    diagnostics = [line for line in lines if DIAGNOSTIC.search(line)]
    mapped = next((line.split(" ", 1)[1] for line in lines if line.startswith("TSAN_PROBE_RUNTIME ")), "")
    personality = next((line.split(" ", 1)[1] for line in lines if line.startswith("TSAN_PROBE_PERSONALITY ")), "")
    problems = []
    if not mapped:
        problems.append("no TSan runtime mapped")
    elif os.path.realpath(mapped) != runtime:
        problems.append(f"mapped runtime {mapped} is not {runtime}")
    if mode == "synchronized":
        if result.returncode != 0:
            problems.append(f"exit {result.returncode}")
        if "TSAN_PROBE_DONE synchronized 200000" not in lines:
            problems.append("program did not complete")
        if diagnostics:
            problems.append(f"{len(diagnostics)} diagnostic line(s): {diagnostics[0][:160]}")
    else:
        if result.returncode != REPORT_EXIT:
            problems.append(f"exit {result.returncode}, not the report status {REPORT_EXIT}")
        if RACE_REPORT not in output:
            problems.append("data race NOT reported")
        if "TSAN_PROBE_DONE race 0" not in lines:
            problems.append("program did not complete")
    note = ""
    try:
        if int(personality, 16) & ADDR_NO_RANDOMIZE:
            note = " (ADDR_NO_RANDOMIZE: the runtime re-executed itself without address randomization)"
    except ValueError:
        pass
    detail = (f"exit {result.returncode}; runtime {mapped or 'none'}; personality {personality or '?'}{note}; "
              f"{len(diagnostics)} diagnostic line(s); {seconds:.2f} s")
    if problems:
        return False, f"FAIL ({'; '.join(problems)}; {detail})", lines
    return True, f"PASS ({'data race reported; ' if mode == 'race' else ''}{detail})", lines


def probe(cxx: str, try_sudo: bool, environment: dict[str, str]) -> tuple[bool, list[str]]:
    report = ["GIGE-MEL-QA-004-R1 TSan runtime compatibility probe",
              f"compiler: {cxx}: {first_line([cxx, '--version'])}"]
    uname = platform.uname()
    report.append(f"kernel: {uname.system} {uname.release} {uname.version} {uname.machine}")
    for name, path in OBSERVED:
        report += observe(name, path, try_sudo)
    runtime_name = first_line([cxx, "-print-file-name=libtsan.so.2"])
    runtime = os.path.realpath(runtime_name) if runtime_name.startswith("/") else ""
    if not runtime or not os.path.isfile(runtime):
        report += [f"expected runtime: NOT FOUND ({runtime_name!r})", "verdict: INCOMPATIBLE"]
        return False, report
    report.append(f"expected runtime: {runtime} sha256 {sha256(runtime)}")
    clean = {k: v for k, v in environment.items() if k in ENVIRONMENT_ALLOWLIST}
    withheld = sorted(k for k in environment if k.startswith(("TSAN", "LD_")) or k.endswith("SAN_OPTIONS"))
    report.append(f"probe environment: {', '.join(sorted(clean)) or 'empty'}; withheld: {', '.join(withheld) or 'none'}")
    passed = True
    with tempfile.TemporaryDirectory(prefix="tsan-runtime-probe-") as temp:
        source, executable = Path(temp) / "probe.cpp", Path(temp) / "probe"
        source.write_text(SOURCE, encoding="utf-8")
        command = [cxx, "-std=c++20", "-g", "-O0", "-fsanitize=thread", "-pthread", str(source), "-o", str(executable)]
        report.append("compile: " + " ".join(command[:-3] + ["probe.cpp", "-o", "probe"]))
        try:
            built = subprocess.run(command, capture_output=True, text=True, timeout=COMPILE_TIMEOUT, check=False)
            compile_failure = None if built.returncode == 0 else f"exit {built.returncode}: {built.stderr.strip()[:400]}"
        except (OSError, subprocess.TimeoutExpired) as error:
            compile_failure = f"{type(error).__name__}: {error}"
        if compile_failure:
            report += [f"compile: FAIL ({compile_failure})", "verdict: INCOMPATIBLE"]
            return False, report
        for mode in ("synchronized", "race"):
            ok, summary, lines = run_probe(executable, mode, runtime, clean)
            passed = passed and ok
            label = "race-control" if mode == "race" else mode
            report.append(f"probe {label}: {summary}")
            if not ok:
                report += [f"  output: {line}" for line in lines[:60]]
    report.append(f"verdict: {'COMPATIBLE' if passed else 'INCOMPATIBLE'}")
    return passed, report


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--cxx", default=os.environ.get("CXX", "g++"), help="the qualification C++ compiler")
    parser.add_argument("--output", type=Path, help="write the report here as well")
    parser.add_argument("--try-sudo", action="store_true",
                        help="read (never write) settings the runner user cannot read through `sudo -n cat`")
    args = parser.parse_args()
    passed, report = probe(args.cxx, args.try_sudo, dict(os.environ))
    text = "\n".join(report) + "\n"
    sys.stdout.write(text)
    if args.output:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_text(text, encoding="utf-8")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
