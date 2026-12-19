#!/usr/bin/env python3
"""SDK-free controls for installed traceability evidence classification."""

import importlib.util
import json
import re
import shutil
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("qualify", ROOT / "scripts/qualify_native_install.py")
qualify = importlib.util.module_from_spec(spec)
spec.loader.exec_module(qualify)

INSTALLED = Path("share/doc/ams-gra-gige-mel-provider/docs/traceability")
RECORDS = {"buffer.json", "channel.json", "control.json", "factories.json", "image.json"}
EVIDENCE = "tests/native_qualification_consumer/main.cpp"


class TraceabilityIsolationTests(unittest.TestCase):
    def setUp(self):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        self.work = Path(temporary.name)
        self.prefix = self.work / "install"
        (self.prefix / INSTALLED).mkdir(parents=True)
        self.record = (ROOT / "docs/traceability/buffer.json").read_bytes()

    def assert_leak(self, relative):
        with self.assertRaisesRegex(RuntimeError, rf"^qualification leakage: {re.escape(str(relative))}$"):
            qualify.reject_qualification_leaks(self.prefix)

    def test_installed_inventory(self):
        sources = ROOT / "docs/traceability"
        cited = {path.name for path in sources.glob("*.json") if EVIDENCE.encode() in path.read_bytes()}
        self.assertEqual(cited, RECORDS)
        for path in sources.glob("*.json"):
            shutil.copyfile(path, self.prefix / INSTALLED / path.name)
        qualify.reject_qualification_leaks(self.prefix)

    def test_runtime_settings_and_misplaced_records(self):
        for relative, data in (
            (Path("etc/gige-mel/deployment.json"), b'{"qualification_time": true}'),
            (Path("etc/gige-mel/buffer.json"), self.record),
            (INSTALLED / "deployment.json", b'{"qualification_time": true}'),
            (INSTALLED / "other.json", self.record),
            (INSTALLED / "buffer.json", b'{"qualification_time": true}'),
            (INSTALLED / "buffer.json", self.record + b" "),
        ):
            with self.subTest(relative=relative, size=len(data)):
                path = self.prefix / relative
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
                self.assert_leak(relative)
                path.unlink()

    def test_citation_outside_evidence_and_other_markers(self):
        # Even an exact installed copy must not conceal a citation elsewhere
        # in the document or any other qualification marker.
        for behavior in (EVIDENCE, "qualification_time"):
            with self.subTest(behavior=behavior):
                doc = json.loads(self.record)
                doc["operations"][0]["behavior"] = behavior
                source = self.work / "source"
                source_record = source / "docs/traceability/buffer.json"
                source_record.parent.mkdir(parents=True, exist_ok=True)
                source_record.write_text(json.dumps(doc), encoding="utf-8")
                relative = INSTALLED / "buffer.json"
                shutil.copyfile(source_record, self.prefix / relative)
                with patch.object(qualify, "SOURCE", source):
                    self.assert_leak(relative)

    def test_binary_executable_and_symlink_at_expected_path(self):
        relative = INSTALLED / "buffer.json"
        path = self.prefix / relative
        path.write_bytes(b"\x7fELF" + EVIDENCE.encode())
        self.assert_leak(relative)
        path.write_bytes(self.record)
        path.chmod(0o755)
        self.assert_leak(relative)
        path.unlink()
        referent = self.work / "referent.json"
        referent.write_bytes(self.record)
        path.symlink_to(referent)
        self.assert_leak(relative)


if __name__ == "__main__":
    unittest.main()