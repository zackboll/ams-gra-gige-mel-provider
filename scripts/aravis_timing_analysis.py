#!/usr/bin/env python3
"""Describe observed SDK timestamps; never align clocks or qualify timing."""

import argparse
import json
from pathlib import Path

from aravis_selected_timing_validation import STAMP_FIELDS, read_report, validate_report


def analyze(report):
    # Arrival order and identity are local to this report. Never join sessions
    # on process-local generation counters (which can repeat in other runs).
    previous = {}
    events = []
    for parent, payload in report.payloads.items():
        r = payload.record
        block = r["native_block_id"]
        stamps = {k: r[k] for k in STAMP_FIELDS}
        event = {"payload_key": parent, "native_block_id": block, **stamps,
                 "actual_stream_timestamp_path": r["actual_stream_timestamp_path"],
                 "component_product_ids": payload.components}
        last = previous.get(parent[0])
        same_generation = last is not None and last[0][1] == parent[1]
        # Defensive boundary for observation analysis; a validated selected v1
        # report cannot contain a restart within one receiver's history.
        if last is not None and not same_generation:
            event["clock_boundary"] = "receiver generation changed; clock continuity unverified"
        if same_generation:
            _, old_block, _ = last
            if block == old_block:
                event["native_block_observation"] = "repeated"
            elif block != old_block + 1:
                event["native_block_observation"] = "discontinuity (cause unverified)"
        for field, value in stamps.items():
            prior = last[2][field] if same_generation else None
            if value is None or (same_generation and prior is None):
                event[field + "_interval"] = "missing observation"
            elif prior is not None:
                delta = value - prior
                event[field + "_interval"] = {"delta_ns": delta, "observation":
                                               "decreased" if delta < 0 else "repeated" if delta == 0 else "increased"}
        events.append(event)
        previous[parent[0]] = (parent, block, stamps)
    session = report.session
    return {"device_id": session["device_id"], "profile_id": session["profile_id"],
            "diagnostic_tick_frequency_hz": session["diagnostic_tick_frequency_hz"],
            "diagnostic_tick_frequency_status": session["diagnostic_tick_frequency_status"],
            "timestamp_qualified": False, "payloads": events}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reports", nargs="+", type=Path, help="completed JSONL reports in recorded order (max 8)")
    args = parser.parse_args()
    if len(args.reports) > 8:
        parser.error("select at most eight reports")
    validated = []
    for number, path in enumerate(args.reports, 1):
        try:
            validated.append(validate_report(read_report(path)))
        except (OSError, ValueError) as error:
            parser.exit(1, f"Invalid timing report {number}: {error}\n")
    sessions = [analyze(report) for report in validated]
    print(json.dumps({"timestamp_qualified": False,
                      "limits": "No cross-transport association, counter unwrapping, exposure or UTC mapping. "
                                "Separate reports are restart candidates only; no clock is bridged across sessions. "
                                "SDK intervals do not validate the timestamp path.",
                      "sessions": sessions}, indent=2, ensure_ascii=True))


if __name__ == "__main__":
    main()