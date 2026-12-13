#!/usr/bin/env python3
"""Run the existing loopback timing contract once and analyze its actual JSONL."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import time


ANALYZER = Path(__file__).resolve().parents[1] / "scripts" / "aravis_timing_analysis.py"
# GIGE-MEL-QA-003-R1: deadline (seconds) for the analyzer invocation. The
# analyzer reads three small JSONL files and took about 0.04 s on the
# qualification host. 15 s leaves a wide margin, and with the native timing
# mode (about 17-18 s) it stays inside the 45 s CTest TIMEOUT of
# aravis_selected_timing. On expiry the analyzer is killed and validation fails.
ANALYZER_TIMEOUT = 15.0


def check(condition, description):
    if not condition:
        raise SystemExit(f"Selected observer/analyzer compatibility: {description}")


REPORTS = ("selected", "zero", "missing")


def validate(directory, python=sys.executable, timeout=ANALYZER_TIMEOUT, observed=None):
    """Analyze the three native JSONL reports in DIRECTORY and check them.

    Shared by this CTest wrapper and the GIGE-MEL-QA-003 instrumented runner
    (target aravis-selected-timing), which runs the native timing mode itself.
    The analyzer runs under PYTHON with a TIMEOUT-second deadline. If OBSERVED
    is a dict, the invocation (argv, deadline, status, duration, outcome) is
    recorded in it, including on failure. Returns the summary line; raises
    SystemExit on a timeout or any failed check.
    """
    observed = {} if observed is None else observed
    reports = [Path(directory) / f"{name}.jsonl" for name in REPORTS]
    check(sorted(p.name for p in Path(directory).iterdir()) == sorted(p.name for p in reports),
          "the evidence directory must hold exactly the three reports")
    argv = [python, "-B", str(ANALYZER), *(str(p) for p in reports)]
    observed.update(argv=argv, analyzer=str(ANALYZER), interpreter=python, deadline_seconds=timeout,
                    outcome="running")
    started = time.monotonic()
    try:
        # subprocess.run() kills the analyzer when the deadline expires and
        # then reaps it; the analyzer starts no processes of its own.
        result = subprocess.run(argv, stdout=subprocess.PIPE, check=False, timeout=timeout)
    except subprocess.TimeoutExpired:
        observed.update(outcome="timeout", returncode=None, seconds=round(time.monotonic() - started, 3))
        check(False, f"analyzer exceeded its {timeout} s deadline and was killed")
    # "rejected" until every check below has passed.
    observed.update(returncode=result.returncode, seconds=round(time.monotonic() - started, 3), outcome="rejected")
    check(result.returncode == 0, f"analyzer failed with status {result.returncode}")
    try:
        analysis = json.loads(result.stdout)
    except json.JSONDecodeError as error:
        check(False, f"analyzer output is not JSON: {error}")
    native = [[json.loads(line) for line in path.read_bytes().splitlines()] for path in reports]
    check(analysis["timestamp_qualified"] is False, "analysis must remain unqualified")
    sessions = analysis["sessions"]
    check(len(sessions) == 3 and all(s["timestamp_qualified"] is False for s in sessions), "three unqualified sessions")
    selected, observed_zero, read_failed = sessions
    events = selected["payloads"]
    multipart = [p for p in events if p["payload_key"][0] == 0]
    plain = [p for p in events if p["payload_key"][0] == 1]
    check(len(events) == 6 and len(multipart) == len(plain) == 3, "expected three payloads per transport")
    check(all(p["component_product_ids"] == [100, 300] for p in multipart) and
          all(p["component_product_ids"] == [200] for p in plain), "expected nine associated components")
    high = 2**64 - 10
    check([p["sdk_buffer_timestamp_ns"] for p in multipart] == [high, high, 0], "exact unsigned observations")
    check(multipart[2]["sdk_buffer_timestamp_ns_interval"]["delta_ns"] == -high, "exact signed interval")
    check("discontinuity" in plain[1]["native_block_observation"], "native block wrap is only a discontinuity")
    for session, records, status, frequency in zip(sessions, native, ("observed", "observed", "read_failed"), (10**9, 0, None)):
        check((session["diagnostic_tick_frequency_status"], session["diagnostic_tick_frequency_hz"]) ==
              (status, frequency), "diagnostic frequency result changed")
        for counts in records[-1]["transports"]:
            check(counts["missing_sdk_buffer_timestamp"] == counts["missing_sdk_system_timestamp"] == 0,
                  "controlled native SDK supplies both values")
        parents = [r for r in records if r["record"] == "payload"]
        check(len(session["payloads"]) == len(parents), "observation count changed")
        for event, parent in zip(session["payloads"], parents):
            check(event["actual_stream_timestamp_path"] == "unverified", "GVSP path must remain unverified")
            check(event["payload_key"] == [parent[k] for k in ("transport_id", "receiver_generation", "payload_occurrence")],
                  "payload identity or observation order changed")
            for field in ("sdk_buffer_timestamp_ns", "sdk_system_timestamp_ns"):
                check(type(event[field]) is int and event[field] == parent[field], f"exact {field} changed")
    check(len(observed_zero["payloads"]) == len(read_failed["payloads"]) == 2, "fallback payload counts")
    summary = ("Selected observer/analyzer: 3 reports validated; 6 multipart/plain payloads and 9 components in main "
               f"case; exact unsigned timestamp {high} and signed interval {-high}; GVSP path unverified")
    observed.update(outcome="validated", summary=summary)
    return summary


def main():
    with tempfile.TemporaryDirectory(prefix="gige-timing-compat-") as directory:
        subprocess.run([sys.argv[1], "timing", directory], check=True)
        print(validate(directory))


if __name__ == "__main__":
    main()