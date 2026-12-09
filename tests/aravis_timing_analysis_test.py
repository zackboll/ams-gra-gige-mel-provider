#!/usr/bin/env python3
"""Exercise the offline CLI with complete reports and targeted corruptions."""

from copy import deepcopy
import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest

from support.aravis_timing_report import UINT64_MAX, complete_report, encode, without_final_transport_zero_payload


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "aravis_timing_analysis.py"


def record(records, kind, **fields):
    return next(r for r in records if r["record"] == kind and all(r.get(k) == v for k, v in fields.items()))


class TimingAnalysis(unittest.TestCase):
    def run_reports(self, *reports):
        with tempfile.TemporaryDirectory() as directory:
            paths = []
            for i, content in enumerate(reports):
                path = Path(directory) / f"{i}.jsonl"
                path.write_bytes(content)
                paths.append(path)
            return subprocess.run([sys.executable, "-B", str(SCRIPT), *paths], capture_output=True, check=False)

    def accepted(self, *records):
        result = self.run_reports(*(encode(r) for r in records))
        self.assertEqual(result.returncode, 0, result.stderr.decode())
        self.assertEqual(result.stderr, b"")
        output = json.loads(result.stdout)
        self.assertIs(output["timestamp_qualified"], False)
        for session in output["sessions"]:
            self.assertIs(session["timestamp_qualified"], False)
        return output["sessions"]

    def rejected(self, diagnostic, *data):
        result = self.run_reports(*data)
        self.assertEqual(result.returncode, 1, result.stderr.decode())
        self.assertEqual(result.stdout, b"")
        self.assertIn(diagnostic, result.stderr.decode())
        self.assertLess(len(result.stderr), 1024)

    def test_singleton(self):
        (session,) = self.accepted(complete_report(singleton=True))
        self.assertEqual(len(session["payloads"]), 3)
        self.assertEqual(session["payloads"][0]["component_product_ids"], [0])
        self.assertEqual(session["payloads"][0]["actual_stream_timestamp_path"], "pinned_fake_fill_host_wall_clock")
        self.assertEqual(session["diagnostic_tick_frequency_status"], "not_available")
        self.assertIsNone(session["diagnostic_tick_frequency_hz"])

    def test_associations_and_exact_receiver_local_intervals(self):
        for reverse in (False, True):
            with self.subTest(reverse=reverse):
                data = complete_report(reverse=reverse)
                first, second = self.accepted(data, data)
                self.assertEqual(first, second)  # even identical generation tokens never bridge reports
                self.assertEqual(first["diagnostic_tick_frequency_hz"], 0)
                self.assertEqual(first["diagnostic_tick_frequency_status"], "observed")
                payloads = first["payloads"]
                self.assertEqual([p["payload_key"][0] for p in payloads], ([1, 0] if reverse else [0, 1]) * 3)
                a, b = ([p for p in payloads if p["payload_key"][0] == t] for t in range(2))
                self.assertEqual(a[0]["component_product_ids"], [100, 300])
                self.assertEqual(b[0]["component_product_ids"], [200])
                self.assertEqual(a[0]["native_block_id"], b[0]["native_block_id"])
                self.assertNotIn("native_block_observation", b[0])
                self.assertNotIn("sdk_system_timestamp_ns_interval", b[0])
                self.assertEqual(a[0]["sdk_system_timestamp_ns"], 0)
                self.assertEqual(a[0]["sdk_buffer_timestamp_ns"], UINT64_MAX)
                self.assertIsNone(b[0]["sdk_buffer_timestamp_ns"])
                self.assertEqual(b[0]["sdk_buffer_timestamp_ns_interval"], "missing observation")
                self.assertEqual(b[1]["sdk_buffer_timestamp_ns_interval"], "missing observation")
                self.assertEqual(b[1]["sdk_system_timestamp_ns_interval"], "missing observation")
                self.assertEqual(a[1]["sdk_buffer_timestamp_ns_interval"], {"delta_ns": 0, "observation": "repeated"})
                self.assertEqual(a[1]["native_block_observation"], "repeated")
                self.assertEqual(a[2]["sdk_buffer_timestamp_ns_interval"],
                                 {"delta_ns": -UINT64_MAX, "observation": "decreased"})
                self.assertIn("discontinuity", b[1]["native_block_observation"])

    def test_statistics_and_failed_frequency_are_not_used_to_infer_observations(self):
        records = complete_report()
        records[0].update(diagnostic_tick_frequency_hz=None, diagnostic_tick_frequency_status="read_failed")
        records[0]["identity"]["DeviceVersion"] = ""
        records[-1]["transports"][0]["timeout_count"] += 99
        (session,) = self.accepted(records)
        self.assertEqual(session["diagnostic_tick_frequency_status"], "read_failed")
        self.assertIsNone(session["diagnostic_tick_frequency_hz"])
        self.assertTrue(all(p["actual_stream_timestamp_path"] == "unverified" for p in session["payloads"]))

    def test_whole_payload_loss_regression(self):
        good = complete_report()
        bad = encode(without_final_transport_zero_payload(good))
        self.rejected("transport 0 payload count: expected 3, got 2", bad)
        self.rejected("Invalid timing report 2", encode(good), bad)

    def test_record_removals(self):
        cases = (
            ("transport observations", lambda r: r.get("transport_id") == 1 and "payload_occurrence" in r,
             "transport 1 payload count: expected 3, got 0"),
            ("product observations", lambda r: r["record"] == "component" and r["product_id"] == 300,
             "missing sibling products [300]"),
            ("product declaration", lambda r: r["record"] == "product" and r["product_id"] == 300,
             "product_ids: expected [100], got [100, 300]"),
            ("all declarations for transport", lambda r: r["record"] == "product" and r["transport_id"] == 1,
             "selected transport 1 has no declared product"),
            ("sibling", lambda r: r["record"] == "component" and r["product_id"] == 300 and r["payload_occurrence"] == 3,
             "missing sibling products [300]"),
            ("summary", lambda r: r["record"] == "summary", "missing final summary record"),
        )
        for name, remove, diagnostic in cases:
            with self.subTest(name=name):
                self.rejected(diagnostic, encode(r for r in complete_report() if not remove(r)))

    def test_session_and_observation_fields(self):
        cases = (
            ("session", "selected_transports", [0], "product refers to an unselected transport"),
            ("session", "selected_transports", [0, 0, 1], "selected_transports: duplicate ID 0"),
            ("session", "selected_transports", [], "selected_transports: expected 1 to 8 entries"),
            ("session", "selected_transports", list(range(9)), "selected_transports: expected 1 to 8 entries"),
            ("session", "selected_transports", [False, 1], "selected_transports: expected an exact integer"),
            ("session", "schema_version", 2, "schema_version: expected 1, got 2"),
            ("session", "schema_version", True, "schema_version: expected 1, got bool"),
            ("session", "requested_payloads_per_transport", 4, "payload count: expected 4, got 3"),
            ("session", "max_components", 2048, "max_components: expected 1024"),
            ("session", "receive_deadline_ms", 10001, "receive_deadline_ms: expected an exact integer"),
            ("session", "diagnostic_tick_frequency_status", "read_failed", "expected 'observed'"),
            ("session", "native_device_type", "ArvFakeDevice", "interface for native_device_type"),
            ("session", "timestamp_qualified", True, "timestamp_qualified: expected False"),
            ("session", "device_id", "\ud800", "surrogates not allowed"),
            ("product", "declared_source_stride", 1, "source stride: expected at least"),
            ("product", "declared_source_span", 1, "declared_source_span: expected at least"),
            ("payload", "transport_id", 99, "unselected transport 99"),
            ("payload", "payload_occurrence", 2, "payload_occurrence (contiguous from one)"),
            ("payload", "payload_category", "bogus", "payload_category: unsupported"),
            ("payload", "native_channel", None, "null native_channel requires the legacy singleton"),
            ("payload", "product_ids", [100, 100], "product_ids: duplicate ID 100"),
            ("payload", "product_ids", [100], "product_ids: expected [100, 300], got [100]"),
            ("payload", "product_ids", [100, 300, 999], "product_ids: expected [100, 300], got [100, 300, 999]"),
            ("payload", "actual_stream_timestamp_path", "device_ticks", "expected 'unverified'"),
            ("payload", "raw_device_ticks", 0, "raw_device_ticks: expected None"),
            ("component", "product_id", 999, "product 999: unknown component product"),
            ("component", "product_id", 200, "product 200: product belongs to transport 1"),
            ("component", "product_id", True, "product_id: expected an exact integer"),
            ("component", "receiver_generation", 999, "parent payload must exist before component"),
            ("component", "configuration_generation", 99, "configuration_generation: expected 47, got 99"),
            ("component", "descriptor_timestamp_valid", True, "descriptor_timestamp_valid: expected False"),
            ("component", "native_component_namespace", "plain_image_field", "expected 'gvsp_data_purpose_id'"),
            ("component", "source_row_stride", 59, "source_row_stride vs declared product: expected 56"),
        )
        for kind, field, value, diagnostic in cases:
            with self.subTest(kind=kind, field=field, value=ascii(value)):
                records = complete_report()
                record(records, kind)[field] = value
                self.rejected(diagnostic, encode(records))

    def test_timestamp_types(self):
        for value in (True, 3.0, -1, UINT64_MAX + 1):
            with self.subTest(value=value):
                records = complete_report()
                record(records, "payload")["sdk_buffer_timestamp_ns"] = value
                self.rejected("sdk_buffer_timestamp_ns: expected an exact integer", encode(records))

    def test_geometry_representation_and_native_mapping(self):
        records = complete_report()
        component = record(records, "component", product_id=100)
        component["configuration"]["width"] -= 1
        self.rejected("configuration.width vs declared product: expected 13, got 12", encode(records))
        records = complete_report()
        record(records, "component", product_id=100)["representation"] = record(records, "product", product_id=300)["representation"]
        self.rejected("representation.pfnc vs declared product", encode(records))
        records = complete_report()
        record(records, "component", product_id=100, payload_occurrence=2)["native_component_id"] += 1
        self.rejected("native_component_id vs earlier observation of product", encode(records))
        records = complete_report()
        record(records, "component", product_id=300)["native_component_id"] = 17
        self.rejected("native_component_id 17 already used in payload", encode(records))

    def test_counts_order_and_generation(self):
        for kind in ("session", "payload", "component", "summary"):
            with self.subTest(kind=kind):
                records = complete_report()
                original = record(records, kind)
                records.insert(records.index(original) + 1, deepcopy(original))
                self.rejected({"session": "duplicate session", "payload": "duplicate payload key",
                               "component": "duplicate component", "summary": "summary must appear exactly once and last"}[kind],
                              encode(records))
        records = complete_report()
        last = [deepcopy(r) for r in records if r.get("transport_id") == 0 and r.get("payload_occurrence") == 3]
        for r in last:
            r["payload_occurrence"] = 4
        records[-1:-1] = last
        self.rejected("transport 0: expected 3 payloads, got at least 4", encode(records))
        records = complete_report()
        for r in records:
            if r.get("transport_id") == 0 and r.get("payload_occurrence") == 3:
                r["receiver_generation"] = 123
        self.rejected("no restart within one selected session", encode(records))
        records = complete_report()
        declaration = records.pop(1)
        # Move a declaration on a transport that still has another declared
        # product, and past an observation on the unaffected transport.
        records[3], records[4] = records[4], records[3]
        records.insert(4, declaration)
        self.rejected("product declarations must precede observations", encode(records))
        records = complete_report()
        component = records.pop(records.index(record(records, "component")))
        records.insert(4, component)
        self.rejected("parent payload must exist before component", encode(records))

    def test_summary_reconciliation(self):
        for group, field, value, diagnostic in (
            ("transports", "payloads", 2, "payloads vs observations: expected 3, got 2"),
            ("transports", "delivered_frames", 3, "delivered_frames vs observations: expected 6, got 3"),
            ("transports", "missing_sdk_buffer_timestamp", 1, "missing_sdk_buffer_timestamp vs observations: expected 0, got 1"),
            ("transports", "missing_sdk_system_timestamp", 1, "missing_sdk_system_timestamp vs observations: expected 0, got 1"),
            ("products", "images", 2, "images vs observations: expected 3, got 2"),
            ("transports", "transport_id", 42, "transport_id=42: unexpected ID"),
            ("products", "product_id", 42, "product_id=42: unexpected ID"),
            (None, "missing_payloads", 1, "summary.missing_payloads: expected 0, got 1"),
            (None, "missing_logical_images", 1, "summary.missing_logical_images: expected 0, got 1"),
            (None, "cleanup_outcome", "failed", "cleanup_outcome: expected 'succeeded'"),
            (None, "deadline_outcome", "expired", "deadline_outcome: expected 'completed'"),
        ):
            with self.subTest(field=field):
                records = complete_report()
                target = records[-1][group][0] if group else records[-1]
                target[field] = value
                self.rejected(diagnostic, encode(records))
        for group in ("transports", "products"):
            for duplicate in (False, True):
                with self.subTest(group=group, duplicate=duplicate):
                    records = complete_report()
                    entries = records[-1][group]
                    if duplicate:
                        entries.append(entries[0])
                    else:
                        entries.pop()
                    self.rejected("duplicate ID" if duplicate else f"summary.{group}: missing", encode(records))

    def test_strict_bounded_jsonl(self):
        good = encode(complete_report())
        first, _, rest = good.partition(b"\n")
        line = b'{"record":"product"}'
        padded = line + b" " * (4095 - len(line)) + b"\n"
        for data, diagnostic in (
            (good[:-1], "missing final newline"),
            (good[:-5] + b"\n", "record 20: invalid JSON"),
            (good.replace(b"FixtureProfile", b"\xc0\x80"), "invalid UTF-8"),
            (good.replace(b"FixtureProfile", b"x" * 4096), "line exceeds 4096 bytes"),
            (first + b"\n" + padded * 512 + rest, "report exceeds 2097152 bytes"),
            (b"[]\n" + rest, "expected a JSON object record"),
            (good.replace(b'"record":"payload"', b'"record":"buffer"', 1), "unsupported record type"),
            (good.replace(b'"width":13', b'"width":13,"width":13', 1), "duplicate JSON object key 'width'"),
            (good.replace(b'"schema_version":1', b'"schema_version":1,"schema_version":1', 1),
             "duplicate JSON object key 'schema_version'"),
        ):
            with self.subTest(diagnostic=diagnostic):
                self.rejected(diagnostic, data)
        for constant in (b"NaN", b"Infinity", b"-Infinity"):
            with self.subTest(constant=constant):
                self.rejected("nonstandard JSON constant", good.replace(b'"diagnostic_tick_frequency_hz":0',
                                                                        b'"diagnostic_tick_frequency_hz":' + constant))


if __name__ == "__main__":
    unittest.main()