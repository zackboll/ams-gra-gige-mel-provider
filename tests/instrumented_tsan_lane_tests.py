#!/usr/bin/env python3
"""SDK-free negative controls for the instrumented-dependency TSan lane runner."""

from pathlib import Path
import hashlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import instrumented_tsan_lane as lane

MARKER = "Controlled Pleora multi-stream passed (real PvBuffers; not eBUS GVSP)"
RACE = """==================
WARNING: ThreadSanitizer: data race (pid=1)
  Read of size 8 at 0x72b000000140 by main thread:
    #0 write sanitizer_common_interceptors.inc:1091 (libtsan.so.2+0x5a713)
SUMMARY: ThreadSanitizer: data race (/x/libglib-2.0.so.0+0xb8d09)
==================
"""


class Prefix:
    def __init__(self, root: Path):
        self.root = root
        (root / "lib").mkdir(parents=True)
        lines = ["EXPERIMENTAL"]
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


class InstrumentedLaneTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.prefix = Prefix(Path(self.temp.name) / "prefix")
        self.digests = lane.provenance(self.prefix.root)

    def tearDown(self):
        self.temp.cleanup()

    def test_clean_complete_run_with_verified_libraries_passes(self):
        lane.verify_output(0, MARKER + "\n", MARKER)
        lane.verify_loaded(self.prefix.root, self.prefix.trace(), self.digests, always)

    def test_any_sanitizer_report_fails_including_the_investigated_one(self):
        with self.assertRaisesRegex(lane.LaneError, "diagnostic"):
            lane.verify_output(66, RACE + MARKER + "\n", MARKER)
        with self.assertRaisesRegex(lane.LaneError, "diagnostic"):
            lane.verify_output(0, MARKER + "\nThreadSanitizer: CHECK failed: x\n", MARKER)
        with self.assertRaisesRegex(lane.LaneError, "diagnostic"):
            lane.verify_output(0, MARKER + "\nx.cpp:1: runtime error: overflow\n", MARKER)

    def test_incomplete_or_abnormal_test_fails(self):
        with self.assertRaisesRegex(lane.LaneError, "marker"):
            lane.verify_output(0, "partial\n", MARKER)
        with self.assertRaisesRegex(lane.LaneError, "marker"):
            lane.verify_output(0, MARKER + "\n" + MARKER + "\n", MARKER)
        with self.assertRaisesRegex(lane.LaneError, "exited"):
            lane.verify_output(1, MARKER + "\n", MARKER)
        with self.assertRaisesRegex(lane.LaneError, "exited"):
            lane.verify_output(-6, MARKER + "\n", MARKER)

    def test_mode_shared_marker_requires_investigated_path_line(self):
        path = "Shared profile topology and MEL identities match Aravis wire discovery"
        lane.verify_output(0, f"{path}\n{path}\n{MARKER}\n", MARKER, (path,))
        # Another mode of the same executable prints the same completion line.
        with self.assertRaisesRegex(lane.LaneError, "path marker missing"):
            lane.verify_output(0, MARKER + "\n", MARKER, (path,))
        with self.assertRaisesRegex(lane.LaneError, "path marker missing"):
            lane.verify_output(0, f"prefix {path}\n{MARKER}\n", MARKER, (path,))

    def test_stock_or_wrong_library_path_fails(self):
        stock = {"libglib-2.0.so.0": ["/usr/lib/x86_64-linux-gnu/libglib-2.0.so.0"]}
        with self.assertRaisesRegex(lane.LaneError, "not the instrumented prefix"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace(stock), self.digests, always)

    def test_missing_or_duplicate_loaded_library_fails(self):
        with self.assertRaisesRegex(lane.LaneError, "exactly one"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace({"libaravis-0.8.so.0": []}),
                               self.digests, always)
        both = {"libgio-2.0.so.0": [str(self.prefix.root / "lib/libgio-2.0.so.0"),
                                    "/usr/lib/x86_64-linux-gnu/libgio-2.0.so.0"]}
        with self.assertRaisesRegex(lane.LaneError, "exactly one"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace(both), self.digests, always)

    def test_changed_fingerprint_fails(self):
        (self.prefix.root / "lib/libgobject-2.0.so.0").write_bytes(b"rebuilt")
        with self.assertRaisesRegex(lane.LaneError, "SHA-256"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace(), self.digests, always)

    def test_uninstrumented_library_fails(self):
        with self.assertRaisesRegex(lane.LaneError, "not TSan-instrumented"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace(), self.digests, lambda _p: False)

    def test_narrowed_library_set_is_bounded_and_still_checks_loaded_extras(self):
        glib_only = lane.required_libraries(["libglib-2.0.so.0", "libgio-2.0.so.0", "libgobject-2.0.so.0"])
        no_aravis = self.prefix.trace({"libaravis-0.8.so.0": []})
        lane.verify_loaded(self.prefix.root, no_aravis, self.digests, always, glib_only)
        # A library outside the narrowed set that IS loaded from elsewhere still fails.
        stock_aravis = self.prefix.trace({"libaravis-0.8.so.0": ["/home/x/sdk/aravis-0.8.36/lib/libaravis-0.8.so.0"]})
        with self.assertRaisesRegex(lane.LaneError, "not the instrumented prefix"):
            lane.verify_loaded(self.prefix.root, stock_aravis, self.digests, always, glib_only)
        # A required library that is absent still fails.
        with self.assertRaisesRegex(lane.LaneError, "exactly one"):
            lane.verify_loaded(self.prefix.root, self.prefix.trace({"libgio-2.0.so.0": []}), self.digests,
                               always, glib_only)
        for bad in (["libaravis-0.8.so.0"], ["libglib-2.0.so.0", "libunknown.so"],
                    ["libglib-2.0.so.0", "libglib-2.0.so.0"]):
            with self.assertRaisesRegex(lane.LaneError, "--libraries"):
                lane.required_libraries(bad)
        self.assertEqual(lane.required_libraries(None), lane.LIBRARIES)

    def test_incomplete_provenance_and_inherited_environment_fail(self):
        (self.prefix.root / "PROVENANCE.txt").write_text("libglib-2.0.so.0 " + "0" * 64 + "\n", encoding="utf-8")
        with self.assertRaisesRegex(lane.LaneError, "every instrumented library"):
            lane.provenance(self.prefix.root)
        for key in lane.FORBIDDEN_ENVIRONMENT:
            with self.assertRaisesRegex(lane.LaneError, key):
                lane.verify_environment({key: "1"})

    def test_actual_timeout_and_actual_tsan_options_are_enforced(self):
        log = Path(self.temp.name) / "child.log"
        with self.assertRaisesRegex(lane.LaneError, "timed out"):
            lane.run([sys.executable, "-c", "import time; time.sleep(5)"], self.prefix.root, MARKER, 1, {},
                     log=log)
        self.assertTrue(log.exists())
        script = "import os; print(os.environ['TSAN_OPTIONS']); print(%r)" % MARKER
        with self.assertRaises(lane.LaneError) as caught:
            lane.run([sys.executable, "-c", script], self.prefix.root, MARKER, 30, {}, log=log)
        # Output was accepted; the loader-identity check then fails closed
        # because this interpreter does not load the instrumented prefix.
        self.assertIn("exactly one", str(caught.exception))
        # The complete child output is retained even when the run fails.
        self.assertEqual(log.read_text().splitlines(), [lane.TSAN_OPTIONS, MARKER])


if __name__ == "__main__":
    unittest.main()