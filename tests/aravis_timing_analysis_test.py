#!/usr/bin/env python3
"""SDK-free checks for selected observation analysis (not a timing oracle)."""

import json
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest


SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "aravis_timing_analysis.py"


def record(kind, **fields):
    return {"record": kind, "timestamp_qualified": False, **fields}


def payload(transport, generation, occurrence, block, buffer, system, products):
    parent = dict(transport_id=transport, receiver_generation=generation, payload_occurrence=occurrence)
    return [record("payload", **parent, native_block_id=block, sdk_buffer_timestamp_ns=buffer,
                   sdk_system_timestamp_ns=system, actual_stream_timestamp_path="unverified", product_ids=products),
            *(record("component", **parent, product_id=p, descriptor_timestamp_valid=False) for p in products)]


class TimingAnalysis(unittest.TestCase):
    def run_reports(self, *reports):
        with tempfile.TemporaryDirectory() as directory:
            paths = []
            for i, content in enumerate(reports):
                path = Path(directory) / f"{i}.jsonl"
                path.write_bytes(content)
                paths.append(str(path))
            return subprocess.run([sys.executable, str(SCRIPT), *paths], capture_output=True, check=False)

    def fixture(self, *observations):
        records = [record("session", schema="gige-mel.aravis-selected-timing", schema_version=1,
                          device_id="Fixture", profile_id="FixtureProfile", diagnostic_tick_frequency_hz=None,
                          diagnostic_tick_frequency_status="read_failed"),
                   *(r for group in observations for r in group),
                   record("summary", cleanup_outcome="succeeded", deadline_outcome="completed")]
        return "".join(json.dumps(r) + "\n" for r in records).encode("utf-8")

    def test_association_and_intervals(self):
        high = 2**64 - 1
        data = self.fixture(payload(0, 14, 1, 65535, high, 0, [100, 300]),
                            payload(1, 15, 1, 65535, high, None, [200]),
                            payload(0, 14, 2, 65535, high, 4, [100, 300]),
                            payload(0, 14, 3, 1, 0, 8, [100, 300]),
                            payload(0, 16, 1, 9, 7, 2, [100, 300]))
        result = self.run_reports(data, data)
        self.assertEqual(result.returncode, 0, result.stderr)
        parsed = json.loads(result.stdout)
        observations = parsed["sessions"][0]["payloads"]
        self.assertEqual(observations[0]["component_product_ids"], [100, 300])
        self.assertEqual(observations[1]["component_product_ids"], [200])
        self.assertEqual(observations[1]["sdk_system_timestamp_ns_interval"], "missing observation")
        self.assertNotIn("sdk_buffer_timestamp_ns_interval", observations[1])
        self.assertEqual(observations[2]["sdk_buffer_timestamp_ns_interval"]["observation"], "repeated")
        self.assertEqual(observations[2]["native_block_observation"], "repeated")
        self.assertEqual(observations[3]["sdk_buffer_timestamp_ns_interval"]["delta_ns"], -high)
        self.assertIn("discontinuity", observations[3]["native_block_observation"])
        self.assertIn("unverified", observations[4]["clock_boundary"])
        self.assertNotIn("sdk_buffer_timestamp_ns_interval", observations[4])
        self.assertEqual(parsed["sessions"][0], parsed["sessions"][1])
        self.assertIs(parsed["timestamp_qualified"], False)

    def test_rejects_incomplete_or_invalid_recording(self):
        good = self.fixture(payload(0, 1, 1, 7, 0, 0, [100]))
        for bad in (good[:-1], good.replace(b"FixtureProfile", b"\xc0\x80"),
                    good.replace(b"FixtureProfile", b"x" * 4096),
                    good.replace(b'"product_id": 100', b'"product_id": 999'),
                    good.replace(b'"sdk_buffer_timestamp_ns": 0', b'"sdk_buffer_timestamp_ns": 0.0')):
            with self.subTest(size=len(bad)):
                self.assertNotEqual(self.run_reports(bad).returncode, 0)


if __name__ == "__main__":
    unittest.main()