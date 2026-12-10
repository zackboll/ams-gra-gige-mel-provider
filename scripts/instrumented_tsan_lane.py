#!/usr/bin/env python3
"""Fail-closed runner for the opt-in instrumented-dependency native TSan lane.

GIGE-MEL-QA-001. Runs one UNCHANGED test command with NO TSan suppression and
halt_on_error=1, then verifies from the glibc loader trace that every Aravis and
GLib/GIO/GObject library actually initialized comes from the instrumented
prefix, that each is TSan-instrumented and matches the prefix's PROVENANCE
SHA-256, that the expected completion marker appears exactly once, that there
is no sanitizer or runtime diagnostic, and that the process exited 0 in time.

This is not an exception mechanism: it never accepts any sanitizer report.
It is never registered in ordinary CTest or CI.
"""

from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

LIBRARIES = ("libaravis-0.8.so.0", "libglib-2.0.so.0", "libgio-2.0.so.0", "libgobject-2.0.so.0")
TSAN_OPTIONS = "halt_on_error=1:second_deadlock_stack=1"
FORBIDDEN_ENVIRONMENT = ("LD_PRELOAD", "LD_AUDIT", "LD_DEBUG", "LD_DEBUG_OUTPUT", "TSAN_OPTIONS")
DIAGNOSTIC = re.compile(r"WARNING: ThreadSanitizer|ERROR: ThreadSanitizer|ThreadSanitizer: CHECK|"
                        r"SUMMARY: ThreadSanitizer|ThreadSanitizer: reported|runtime error:")


class LaneError(RuntimeError):
    """The run cannot be counted as an instrumented unsuppressed pass."""


def provenance(prefix: Path) -> dict[str, str]:
    path = prefix / "PROVENANCE.txt"
    if not path.is_file():
        raise LaneError("instrumented prefix has no PROVENANCE.txt")
    digests = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        parts = line.split()
        if len(parts) == 2 and parts[0] in LIBRARIES and re.fullmatch(r"[0-9a-f]{64}", parts[1]):
            digests[parts[0]] = parts[1]
    if set(digests) != set(LIBRARIES):
        raise LaneError("PROVENANCE.txt does not fingerprint every instrumented library")
    return digests


def verify_environment(environment: dict[str, str]) -> None:
    inherited = [key for key in FORBIDDEN_ENVIRONMENT if environment.get(key)]
    if inherited:
        raise LaneError("refusing inherited " + ", ".join(inherited))


def loaded_libraries(trace: str) -> dict[str, list[str]]:
    loaded: dict[str, list[str]] = {name: [] for name in LIBRARIES}
    for path in re.findall(r"^\s*\d+:\s+calling init: (.+?)\s*$", trace, re.MULTILINE):
        name = Path(path).name
        if name in loaded:
            loaded[name].append(os.path.realpath(path))
    return loaded


def required_libraries(names: list[str] | None) -> tuple[str, ...]:
    """Default is every library. A narrower explicit set (e.g. a GLib-only
    reproducer that never loads Aravis) may only name known libraries and must
    always include GLib itself."""
    if not names:
        return LIBRARIES
    unknown = sorted(set(names) - set(LIBRARIES))
    if unknown or "libglib-2.0.so.0" not in names or len(set(names)) != len(names):
        raise LaneError("--libraries must name distinct known libraries including libglib-2.0.so.0")
    return tuple(names)


def verify_loaded(prefix: Path, trace: str, digests: dict[str, str], instrumented=None,
                  required: tuple[str, ...] = LIBRARIES) -> None:
    instrumented = instrumented or is_instrumented
    expected_dir = os.path.realpath(prefix / "lib")
    loaded = loaded_libraries(trace)
    for name, paths in loaded.items():
        # A library outside a narrowed required set may be absent; if it IS
        # loaded it must still be exactly the instrumented, fingerprinted one.
        if not paths and name not in required:
            continue
        if len(set(paths)) != 1:
            raise LaneError(f"{name}: expected exactly one initialized library, found {sorted(set(paths))}")
        path = paths[0]
        if os.path.dirname(path) != expected_dir:
            raise LaneError(f"{name}: loaded from {path}, not the instrumented prefix")
        if hashlib.sha256(Path(path).read_bytes()).hexdigest() != digests[name]:
            raise LaneError(f"{name}: SHA-256 differs from PROVENANCE.txt")
        if not instrumented(path):
            raise LaneError(f"{name}: not TSan-instrumented")


def is_instrumented(path: str) -> bool:
    result = subprocess.run(["nm", "-D", "--undefined-only", path], capture_output=True, text=True, check=False)
    return result.returncode == 0 and "__tsan_func_entry" in result.stdout


def verify_output(returncode, output: str, marker: str, also: tuple[str, ...] = ()) -> None:
    diagnostics = [line for line in output.splitlines() if DIAGNOSTIC.search(line)]
    if diagnostics:
        raise LaneError(f"sanitizer/runtime diagnostic: {diagnostics[0].strip()}")
    if returncode != 0:
        raise LaneError(f"test exited with {returncode}")
    if output.count(marker) != 1:
        raise LaneError("functional completion marker missing or repeated")
    # A completion line shared by several test modes does not prove that the
    # investigated path ran; callers name a path-specific line here.
    lines = output.splitlines()
    for required in also:
        if required not in lines:
            raise LaneError(f"required path marker missing: {required}")


def run(command: list[str], prefix: Path, marker: str, timeout: int, environment: dict[str, str],
        required: tuple[str, ...] = LIBRARIES, also: tuple[str, ...] = (), log: Path | None = None) -> str:
    verify_environment(environment)
    digests = provenance(prefix)
    with tempfile.TemporaryDirectory() as directory:
        env = dict(environment, TSAN_OPTIONS=TSAN_OPTIONS, LD_DEBUG="libs",
                   LD_DEBUG_OUTPUT=str(Path(directory) / "ld"))
        try:
            result = subprocess.run(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                    text=True, errors="replace", timeout=timeout, check=False)
        except subprocess.TimeoutExpired as error:
            if log:
                partial = error.output or ""
                log.write_text(partial.decode(errors="replace") if isinstance(partial, bytes) else partial)
            raise LaneError(f"timed out after {timeout} s") from error
        trace = "".join(p.read_text(errors="replace") for p in Path(directory).glob("ld.*"))
    if log:
        log.write_text(result.stdout)
    verify_output(result.returncode, result.stdout, marker, also)
    verify_loaded(prefix, trace, digests, required=required)
    return result.stdout


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--prefix", required=True, type=Path, help="instrumented dependency prefix")
    parser.add_argument("--marker", required=True, help="exact functional completion line")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--libraries", nargs="+", help="narrower required set (default: all four)")
    parser.add_argument("--require-line", action="append", default=[],
                        help="exact output line that must appear (repeatable), e.g. the investigated path")
    parser.add_argument("--log", type=Path, help="write the complete child output here (always, pass or fail)")
    parser.add_argument("command", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    command = args.command[1:] if args.command[:1] == ["--"] else args.command
    if not command:
        parser.error("missing test command")
    try:
        required = required_libraries(args.libraries)
        output = run(command, args.prefix.resolve(strict=True), args.marker, args.timeout, dict(os.environ),
                     required, tuple(args.require_line), args.log)
    except (LaneError, OSError) as error:
        print(f"FAIL: instrumented-dependency TSan lane: {error}", file=sys.stderr)
        return 1
    for line in args.require_line:
        print(f"PASS: required path line observed {output.splitlines().count(line)} time(s): {line}")
    print("PASS: unsuppressed TSan, complete test, instrumented Aravis/GLib verified as loaded")
    return 0


if __name__ == "__main__":
    sys.exit(main())