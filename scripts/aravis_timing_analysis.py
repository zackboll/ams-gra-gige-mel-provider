#!/usr/bin/env python3
"""Describe observed SDK timestamps; never align clocks or qualify timing."""

import argparse
import json
from pathlib import Path


MAX_REPORT = 2 * 1024 * 1024
MAX_LINE = 4096
MAX_RECORDS = 2 + 8 * (4 + 32 * (1 + 4))  # session/summary and v1 adapter limits
SCHEMA = "gige-mel.aravis-selected-timing"
STAMP_FIELDS = ("sdk_buffer_timestamp_ns", "sdk_system_timestamp_ns")


def u64(value):
    if type(value) is not int or not 0 <= value < 2**64:
        raise ValueError("expected an exact unsigned 64-bit integer")
    return value


def key(record):
    return tuple(u64(record[k]) for k in ("transport_id", "receiver_generation", "payload_occurrence"))


def analyze(records):
    if len(records) < 2:
        raise ValueError("missing session or summary")
    session, summary = records[0], records[-1]
    if (session["record"] != "session" or session["schema"] != SCHEMA or session["schema_version"] != 1
            or summary["record"] != "summary" or summary["cleanup_outcome"] != "succeeded"
            or summary["deadline_outcome"] != "completed"):
        raise ValueError("not a completed selected timing report v1")
    if any(r.get("timestamp_qualified") is not False for r in records if r["record"] != "product"):
        raise ValueError("unexpected qualification status")

    # Arrival order and identity are local to this report. Never join sessions
    # on process-local generation counters (which can repeat in other runs).
    parents = {}
    previous = {}
    events = []
    for r in records[1:-1]:
        kind = r["record"]
        if kind == "product":
            continue
        parent = key(r)
        if kind == "component":
            siblings = parents[parent]["components"]
            product = u64(r["product_id"])
            if product in siblings or r["descriptor_timestamp_valid"] is not False:
                raise ValueError("duplicate component or unexpected valid timestamp")
            siblings.append(product)
            continue
        if kind != "payload" or parent in parents:
            raise ValueError("unexpected record or repeated payload observation key")
        products = {u64(product) for product in r["product_ids"]}
        if not products or len(products) != len(r["product_ids"]):
            raise ValueError("invalid payload product set")
        parents[parent] = {"components": [], "products": products}
        block = u64(r["native_block_id"])
        stamps = {k: None if r[k] is None else u64(r[k]) for k in STAMP_FIELDS}
        event = {"payload_key": parent, "native_block_id": block, **stamps,
                 "actual_stream_timestamp_path": r["actual_stream_timestamp_path"],
                 "component_product_ids": parents[parent]["components"]}
        last = previous.get(parent[0])
        same_generation = last is not None and last[0][1] == parent[1]
        if last is not None and not same_generation:
            event["clock_boundary"] = "receiver generation changed; clock continuity unverified"
        if same_generation:
            old_key, old_block, old_stamps = last
            if parent[2] <= old_key[2]:
                raise ValueError("payload occurrences out of order")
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
    if not events or any(set(p["components"]) != p["products"] for p in parents.values()):
        raise ValueError("missing observed payloads or components")
    return {"device_id": session["device_id"], "profile_id": session["profile_id"],
            "diagnostic_tick_frequency_hz": session["diagnostic_tick_frequency_hz"],
            "diagnostic_tick_frequency_status": session["diagnostic_tick_frequency_status"],
            "timestamp_qualified": False, "payloads": events}


def read_report(path):
    records = []
    total = 0
    with path.open("rb") as report:
        while line := report.readline(MAX_LINE + 1):
            total += len(line)
            if len(line) > MAX_LINE or total > MAX_REPORT or len(records) >= MAX_RECORDS or not line.endswith(b"\n"):
                raise ValueError("report exceeds limits or ends in an incomplete line")
            records.append(json.loads(line.decode("utf-8", errors="strict")))
    return records


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("reports", nargs="+", type=Path, help="completed JSONL reports in recorded order (max 8)")
    args = parser.parse_args()
    if len(args.reports) > 8:
        parser.error("select at most eight reports")
    try:
        sessions = [analyze(read_report(path)) for path in args.reports]
        print(json.dumps({"timestamp_qualified": False,
                          "limits": "No cross-transport association, counter unwrapping, exposure or UTC mapping. "
                                    "Separate reports are restart candidates only; no clock is bridged across sessions. "
                                    "SDK intervals do not validate the timestamp path.",
                          "sessions": sessions}, indent=2, ensure_ascii=True))
    except (OSError, ValueError, KeyError, TypeError, RecursionError) as error:
        parser.exit(1, f"Invalid timing report: {error}\n")


if __name__ == "__main__":
    main()