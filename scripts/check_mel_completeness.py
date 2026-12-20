#!/usr/bin/env python3
"""Validate scoped MEL coverage and reproduce the checked-in dashboard."""

import argparse
from collections import Counter
from copy import deepcopy
import json
from pathlib import Path
import re

import check_mel_traceability as trace


INVENTORY = trace.INVENTORY / "completeness.json"
DASHBOARD = trace.ROOT / "docs/mel-completeness.md"
BACKLOG = trace.ROOT / "docs/mel-completion-backlog.md"
STATES = ("IMPLEMENTED_GENERIC", "IMPLEMENTED_DELEGATED", "PARTIAL", "STUBBED", "UNIMPLEMENTED",
          "NOT_APPLICABLE")
LEVELS = {"SDK-free": "SDK_FREE_TESTED", "native SDK fixture": "CONTROLLED_NATIVE_TESTED",
          "simulated transport": "CONTROLLED_NATIVE_TESTED", "physical-camera observation": "PHYSICAL_REFERENCE_TESTED"}
CONSUMER = {"ImageListener.destroy", "StackedImageListener.destroy", "StackedImageListener.onImage"}
DELIVERY = {"ImageListener.onImage", "StackedImageListener.onImageStack"}
BEGIN = "<!-- BEGIN GENERATED MEL COMPLETENESS -->"
END = "<!-- END GENERATED MEL COMPLETENESS -->"

# Narrow declaration candidate scan for these pinned interface trees. Exact
# signature/annotation matching is still done by trace.validate. Nonvirtual
# alternate-loader helpers and type aliases are manually reconciled in the lock.
DECLARATION = re.compile(r'^\s*(?:\[\[nodiscard\]\]\s*)?virtual\s|^\s*extern "C"|\)\s*(?:const\s+)?(?:noexcept\s+)?override\b')
SUPPORTING = {
    ("common-mel", "include/mel/library/CommonMEL.h"): ("what() const noexcept override",),
    ("ir-mel", "include/irmel/utils/EnumToString.hpp"): ("what() const noexcept override",),
    ("ir-mel", "include/irmel/utils/LibraryLoader.hpp"): ("what() const noexcept override",),
}


def check_declarations(lock, checkouts=None):
    expected = {(d["component"], d["path"], d["line"])
                for h in lock["interfaces"] for d in h["declarations"] if DECLARATION.search(d["signature"])}
    sources = {}
    if checkouts:
        for component, repo in checkouts.items():
            for path in trace.git(repo, "ls-tree", "-r", "--name-only", "HEAD", "include").decode().splitlines():
                if path.endswith((".h", ".hpp")):
                    sources[component, path] = trace.git(repo, "show", "HEAD:" + path).decode()
    else:
        manifest = trace.read_json(trace.ROOT / "third_party/manifest.json")
        for f in manifest["files"]:
            if f["component"] in lock["components"] and f["source_path"].endswith((".h", ".hpp")):
                sources[f["component"], f["source_path"]] = trace.local_file("third_party/" + f["path"]).read_text(encoding="utf-8")
    found = set()
    for (component, path), content in sources.items():
        for line, text in enumerate(content.splitlines(), 1):
            code = text.split("//", 1)[0]
            security_value_destructor = (component == "common-mel" and "/securityauditrecord/" in path
                                         and re.search(r"~\w+\s*\(", code))
            if (DECLARATION.search(code) and not security_value_destructor
                    and not any(s in code for s in SUPPORTING.get((component, path), ()))):
                found.add((component, path, line))
    expected = {row for row in expected if row[:2] in sources}
    trace.require(found == expected, f"declaration scan mismatch; extra={sorted(found - expected)}, missing={sorted(expected - found)}")


def excluded_role(operation):
    if operation["id"] in CONSUMER:
        return "consumer"
    if operation["family"] == "Alternate factory":
        return "type seam" if operation["kind"] == "type seam" else "alternate loader"
    return None


def unsupported_contract(operation, state):
    if state != "STUBBED":
        return None
    condition = operation["metadata"]
    if condition is not None:
        trace.require(condition["advertisement"] in ("not advertised", "missing enumerator")
                      and "NotSupported" in operation["behavior"], f"{operation['id']}: unsupported behavior not established")
        return ("The pinned callback declaration documents IR Return::NotSupported for unimplemented registration. "
                "No callable retained, callback emitted or capability advertised; no state mutation. "
                "The headers do not specify null, reentry or detached precedence for unsupported registration.")
    if operation["id"] in {"SchedulingChannel.IRSTScanTask", "SchedulingChannel.IRSTTrackTask"}:
        trace.require("Return::NotSupported" in operation["behavior"] and "InvalidState" in operation["behavior"],
                      f"{operation['id']}: unsupported behavior not established")
        return ("The pinned exec overload documents IR Return::NotSupported; the ready RequestFor<Return> "
                "carries that value on a live attachment without reading or acting on the request. "
                "Reentry, closing Control and detached handles return Common MEL InvalidState first (local policy).")
    trace.require(operation["id"].startswith("C2Channel.") and "typed Unsupported" in operation["behavior"],
                  f"{operation['id']}: unsupported behavior not established")
    return ("Pinned Common MEL CommonMEL.h RequestFor<T> and Error.h ErrorCode::Unsupported: a ready typed error, "
            "not a success payload. C2 rejects reentry/closing/detached requests with InvalidState first; "
            "otherwise emits one correlated Rejected/CapabilityUnavailable status without device action. "
            "Status correlation and the admission order are provider policy, not specified by the pinned overload.")


def reconcile(data, operations, tracked, tasks):
    trace.keys(data, "schema excluded operations", INVENTORY)
    trace.require(data["schema"] == 1 and isinstance(data["excluded"], list) and isinstance(data["operations"], dict),
                  "invalid completeness schema")
    expected = {o["id"]: o for o in operations}
    result = {}
    for group in data["excluded"]:
        trace.keys(group, "role justification ids", "excluded group")
        role = group["role"]
        trace.require(role in ("alternate loader", "type seam", "consumer") and trace.text(group["justification"])
                      and isinstance(group["ids"], list) and group["ids"], "missing exclusion role or justification")
        for i in group["ids"]:
            trace.require(i in expected and i not in result, f"unknown or duplicate exclusion: {i}")
            o = expected[i]
            trace.require(role == excluded_role(o), f"provider surface or mismatched role cannot be excluded: {i}")
            result[i] = dict(o, state="NOT_APPLICABLE", role=role, boundary=None, task=None,
                             assessment=group["justification"], qualification=["NONE"], unsupported=None)
    for i, entry in data["operations"].items():
        trace.require(i in expected and i not in result, f"unknown or duplicate operation: {i}")
        trace.require(isinstance(entry, list) and len(entry) == 4, f"{i}: expected state, boundary, task and assessment")
        state, boundary, task, assessment = entry
        o = expected[i]
        trace.require(excluded_role(o) is None, f"{i}: nonprovider declaration must be excluded")
        trace.require(state in STATES[:-1] and trace.text(assessment), f"{i}: invalid state or assessment")
        codes = boundary.split("/") if isinstance(boundary, str) else []
        trace.require(codes and codes == sorted(set(codes)) and all(c in {"A", "B", "C", "D"} for c in codes),
                      f"{i}: invalid integration boundary")
        trace.require(task in tasks if task is not None else state.startswith("IMPLEMENTED_"), f"{i}: missing or unknown follow-up task")
        trace.require(bool(o["implementation"]) == (state != "UNIMPLEMENTED"), f"{i}: inconsistent implementation references")
        trace.require(state != "IMPLEMENTED_DELEGATED" or "C" in boundary, f"{i}: delegation requires C boundary")
        trace.require(state != "STUBBED" or "D" in boundary, f"{i}: stub requires D boundary")
        levels = {LEVELS[e["level"]] for e in o["evidence"] if e["result"] != "indirect"}
        result[i] = dict(o, state=state, role="invocation" if i in DELIVERY else "provider",
                         boundary=boundary, task=task, assessment=assessment,
                         qualification=["SOURCE_INSPECTED", *sorted(levels)], unsupported=unsupported_contract(o, state))
    trace.require(result.keys() == expected.keys(), f"missing coverage dispositions: {sorted(expected.keys() - result.keys())}")
    for row in result.values():
        for r in row["implementation"] + row["evidence"]:
            trace.require(r["path"] in tracked, f"{row['id']}: reference not tracked: {r['path']}")
    return result


def report(lock, rows):
    lines = ["| Pinned component | Revision | Tree |", "| --- | --- | --- |"]
    for name, pin in lock["components"].items():
        lines.append(f"| {name} | [`{pin['revision']}`](https://github.com/{pin['repo']}/tree/{pin['revision']}) | `{pin['tree']}` |")
    lines += ["", "| Family | Applicable | Generic | Delegated | Partial | Stubbed | Missing | N/A operations | Type seams (excluded) | Direct test evidence (number of applicable rows) |",
              "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | --- |"]

    def counts(name, group):
        states = Counter(row["state"] for row in group)
        tests = Counter(level for row in group for level in row["qualification"] if level in LEVELS.values())
        applicable = len(group) - states["NOT_APPLICABLE"]
        seams = sum(row["role"] == "type seam" for row in group)
        evidence = ", ".join(f"{name} {tests[level]}" for level, name in (
            ("SDK_FREE_TESTED", "SDK-free"), ("CONTROLLED_NATIVE_TESTED", "controlled"),
            ("PHYSICAL_REFERENCE_TESTED", "physical")) if tests[level]) or "—"
        cols = [name, applicable, *(states[s] for s in STATES[:-1]), states["NOT_APPLICABLE"] - seams, seams, evidence]
        lines.append("| " + " | ".join(map(str, cols)) + " |")
        return applicable, states

    for family in sorted({row["family"] for row in rows.values()}):
        counts(family, [row for row in rows.values() if row["family"] == family])
    applicable, states = counts("**Total**", list(rows.values()))
    functional = states["IMPLEMENTED_GENERIC"] + states["IMPLEMENTED_DELEGATED"]
    surface = functional + states["STUBBED"]
    lines += ["", f"- **Functional:** {functional}/{applicable} = **{functional / applicable:.1%}**.",
              f"- **Surface:** {surface}/{applicable} = **{surface / applicable:.1%}**.", ""]
    for title, predicate in (
        ("no cited contract test", lambda r: not r["evidence"]),
        ("only indirect evidence", lambda r: bool(r["evidence"]) and r["qualification"] == ["SOURCE_INSPECTED"]),
    ):
        ids = sorted(i for i, row in rows.items() if row["state"] != "NOT_APPLICABLE" and predicate(row))
        lines += [f"Applicable rows with {title} ({len(ids)}):", "", *(f"- `{i}`" for i in ids), ""]
    return "\n".join(lines).rstrip()


def sync_dashboard(text, generated, write=False):
    trace.require(text.count(BEGIN) == text.count(END) == 1 and text.index(BEGIN) < text.index(END),
                  "dashboard generation markers missing or misplaced")
    existing = text.split(BEGIN, 1)[1].split(END, 1)[0]
    replacement = f"\n\n{generated}\n\n"
    if write:
        DASHBOARD.write_text(text.replace(BEGIN + existing + END, BEGIN + replacement + END), encoding="utf-8")
    else:
        trace.require(existing == replacement, "dashboard is stale; run scripts/check_mel_completeness.py --write-dashboard")


def negative_checks(lock, data, operations, tracked, tasks, generated):
    def change(i, field, value):
        def edit(d):
            d["operations"][i][field] = value
        return edit

    controls = (
        (lambda d: d["operations"].pop("TrackChannel.destroy"), "missing coverage"),
        (lambda d: d["excluded"][0]["ids"].append("IRFactory.loadRegistry"), "duplicate exclusion"),
        (lambda d: d["excluded"][0]["ids"].append("Control.init"), "cannot be excluded"),
        (lambda d: d["excluded"][0].update(justification=""), "justification"),
        (change("Buffer.init", 0, "DONE"), "invalid state"),
        (change("Buffer.init", 1, "X"), "invalid integration"),
        (change("Channel.registerBuffer", 2, None), "follow-up"),
        (change("C2Channel.BIT_Command", 0, "STUBBED"), "unsupported behavior"),
    )
    for edit, expected in controls:
        invalid = deepcopy(data)
        edit(invalid)
        rejects(lambda: reconcile(invalid, operations, tracked, tasks), expected)
    rejects(lambda: reconcile(data, operations, tracked - {"src/factories.cpp"}, tasks), "not tracked")
    rejects(lambda: sync_dashboard(f"{BEGIN}\nwrong counts\n{END}", generated), "stale")
    omitted = deepcopy(lock)
    manager = next(h for h in omitted["interfaces"] if h["interface"] == "API_Manager")
    manager["declarations"] = [d for d in manager["declarations"] if d["id"] != "API_Manager.getAPI_Manager"]
    rejects(lambda: check_declarations(omitted), "declaration scan mismatch")
    print(f"Completeness validator rejected {len(controls) + 3} negative controls")


def rejects(action, expected):
    try:
        action()
    except ValueError as error:
        if expected in str(error):
            return
        raise
    raise ValueError(f"negative control did not fail: {expected}")


def check(lock, operations, tracked, self_test=False, write=False, checkouts=None):
    trace.require(INVENTORY.relative_to(trace.ROOT).as_posix() in tracked and
                  BACKLOG.relative_to(trace.ROOT).as_posix() in tracked, "inventory or backlog is not tracked")
    tasks = re.findall(r"^### (GIGE-MEL-[A-Z0-9-]+)\b", BACKLOG.read_text(encoding="utf-8"), re.M)
    trace.require(tasks and len(set(tasks)) == len(tasks), "missing or duplicate follow-up task heading")
    check_declarations(lock, checkouts)
    data = trace.read_json(INVENTORY)
    result = reconcile(data, operations, tracked, set(tasks))
    generated = report(lock, result)
    sync_dashboard(DASHBOARD.read_text(encoding="utf-8"), generated, write)
    if self_test:
        negative_checks(lock, data, operations, tracked, set(tasks), generated)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--self-test", action="store_true")
    parser.add_argument("--write-dashboard", action="store_true")
    parser.add_argument("--json", action="store_true", help="emit the joined inventory with upstream revisions")
    parser.add_argument("--upstream-checkouts", nargs=2, metavar=("IR", "COMMON"), type=Path)
    args = parser.parse_args()
    lock, operations = trace.load()
    checkouts = dict(zip(("ir-mel", "common-mel"), args.upstream_checkouts)) if args.upstream_checkouts else None
    trace.validate(lock, operations, checkouts)
    tracked = set(trace.git(trace.ROOT, "ls-files", "-z").decode().split("\0"))
    if args.json and args.self_test:
        parser.error("--json and --self-test must be run separately")
    rows = check(lock, operations, tracked, args.self_test, args.write_dashboard, checkouts)
    if args.json:
        print(json.dumps({"components": lock["components"], "operations": rows}, indent=2))
    else:
        print(report(lock, rows))


if __name__ == "__main__":
    main()