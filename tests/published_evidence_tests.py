#!/usr/bin/env python3
"""GIGE-MEL-QA-004-R1 tests for publishing the hosted qualification evidence
(scripts/published_evidence.py) and for the TSan runtime probe
(scripts/tsan_runtime_probe.py).

SDK-free and network-free. Artifact retrieval is tested against an
in-process fake of the documented REST endpoints, which can be briefly
absent (HTTP 404 then present), fail permanently, or return the wrong
artifact or bytes. The probe test compiles a real TSan program when g++
and libtsan are available, and is skipped otherwise.
"""

from __future__ import annotations

import contextlib
import hashlib
import io
import json
import re
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import unittest
import urllib.error
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "scripts"))
import published_evidence as pe  # noqa: E402
import tsan_runtime_probe as probe  # noqa: E402

REPOSITORY, RUN, NAME, ARTIFACT = "owner/repo", "4242", "aravis-instrumented-tsan-4242-1", 99


class Response(io.BytesIO):
    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()


class FakeArtifactService:
    """GET .../actions/artifacts/{id} and .../zip. ABSENT_FOR: the first N
    requests answer 404, as a freshly finalized artifact can."""

    def __init__(self, archive: bytes, absent_for: int = 0, meta: dict | None = None, status: int = 404):
        self.archive, self.absent_for, self.status, self.calls = archive, absent_for, status, []
        self.meta = {"id": ARTIFACT, "name": NAME, "expired": False, "workflow_run": {"id": int(RUN)},
                     "digest": "sha256:" + hashlib.sha256(archive).hexdigest()}
        self.meta.update(meta or {})

    def __call__(self, req, timeout):
        self.calls.append(req.full_url)
        assert req.unredirected_hdrs.get("Authorization") == "Bearer token"
        assert "Authorization" not in req.headers
        if len(self.calls) <= self.absent_for:
            raise urllib.error.HTTPError(req.full_url, self.status, "Not Found", {}, None)
        if req.full_url.endswith("/zip"):
            return Response(self.archive)
        return Response(json.dumps(self.meta).encode())


def zipped(root: Path) -> bytes:
    """The artifact as upload-artifact builds it: files only, relative names."""
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", zipfile.ZIP_DEFLATED) as bundle:
        for path in sorted(p for p in root.rglob("*") if p.is_file()):
            bundle.write(path, path.relative_to(root).as_posix())
    return buffer.getvalue()


class Fixture(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.original = self.root / "artifact"
        for name, text in {"source-identity.txt": "tested commit: x\n", "provisioning/packages.txt": "gcc-14\n",
                           "provisioning/PROVENANCE.txt": "tsan runtime: /x\n", "build/build.log": "ok\n",
                           "qualification/targets/a.json": "{}\n", "qualification/.hidden": "h\n"}.items():
            (self.original / name).parent.mkdir(parents=True, exist_ok=True)
            (self.original / name).write_text(text)
        (self.original / "qualification" / "targets" / "a.log.children" / "tmp").mkdir(parents=True)
        inner = sorted(p for p in (self.original / "qualification").rglob("*") if p.is_file())
        (self.original / "qualification" / "MANIFEST.sha256").write_text("".join(
            f"{pe.sha256_file(p)}  {p.relative_to(self.original / 'qualification').as_posix()}\n" for p in inner))
        self.seal, self.files, _ = pe.seal(self.original)
        self.archive = zipped(self.original)

    def tearDown(self):
        self.temp.cleanup()

    def fetch(self, service, digest: str | None = None):
        upload_digest = digest or "sha256:" + hashlib.sha256(self.archive).hexdigest()
        with contextlib.redirect_stdout(io.StringIO()):
            return pe.fetch(REPOSITORY, ARTIFACT, NAME, RUN, upload_digest, "token", self.root / "published",
                            opener=service, sleep=lambda _: None)


class RetrievalTests(Fixture):
    def test_exact_artifact_is_retrieved_by_id_after_brief_absence(self):
        service = FakeArtifactService(self.archive, absent_for=2)
        outcome = self.fetch(service)
        self.assertEqual(service.calls[:3], [f"{pe.API}/repos/{REPOSITORY}/actions/artifacts/{ARTIFACT}"] * 3)
        self.assertEqual(service.calls[-1], f"{pe.API}/repos/{REPOSITORY}/actions/artifacts/{ARTIFACT}/zip")
        # The listed evidence files plus EVIDENCE.sha256 itself.
        self.assertEqual((outcome["artifact_id"], outcome["files"]), (ARTIFACT, self.files + 1))
        verified = pe.verify(self.root / "published", self.original, self.seal, require_pass=False)
        self.assertEqual(verified["files"], self.files)
        # targets/a.json and the hidden file, both published.
        self.assertEqual(verified["qualification"]["files"], 2)

    def test_persistent_absence_fails_after_bounded_attempts(self):
        service = FakeArtifactService(self.archive, absent_for=10 ** 6)
        with self.assertRaisesRegex(pe.EvidenceError, f"HTTP 404 Not Found after {pe.FETCH_ATTEMPTS} attempts"):
            self.fetch(service)
        self.assertEqual(len(service.calls), pe.FETCH_ATTEMPTS)
        self.assertLessEqual(sum(pe.FETCH_DELAYS[:pe.FETCH_ATTEMPTS - 1]), 120)

    def test_authorization_failure_is_not_retried(self):
        service = FakeArtifactService(self.archive, absent_for=10 ** 6, status=403)
        with self.assertRaisesRegex(pe.EvidenceError, "HTTP 403 .*not retried"):
            self.fetch(service)
        self.assertEqual(len(service.calls), 1)

    def test_wrong_artifact_identity_or_bytes_are_refused(self):
        for meta, pattern in (({"name": "other"}, "not 99 'aravis"), ({"workflow_run": {"id": 1}}, "run 1, not"),
                              ({"expired": True}, "expired"), ({"digest": "sha256:" + "0" * 64}, "differs from the")):
            shutil.rmtree(self.root / "published", ignore_errors=True)
            with self.subTest(meta=meta), self.assertRaisesRegex(pe.EvidenceError, pattern):
                self.fetch(FakeArtifactService(self.archive, meta=meta))
        # Metadata matches the upload, but the downloaded bytes do not.
        shutil.rmtree(self.root / "published", ignore_errors=True)
        service = FakeArtifactService(self.archive)
        service.archive = zipped(self.original / "build")
        with self.assertRaisesRegex(pe.EvidenceError, "downloaded zip SHA-256"):
            self.fetch(service)

    def test_unsafe_members_are_never_extracted(self):
        for name in ("../escape.txt", "/abs.txt", "a/../../b"):
            buffer = io.BytesIO()
            with zipfile.ZipFile(buffer, "w") as bundle:
                bundle.writestr(name, "x")
            shutil.rmtree(self.root / "published", ignore_errors=True)
            with self.subTest(name=name), self.assertRaisesRegex(pe.EvidenceError, "unsafe artifact member"):
                self.fetch(FakeArtifactService(buffer.getvalue()), digest="sha256:" + hashlib.sha256(
                    buffer.getvalue()).hexdigest())
        self.assertFalse((self.root / "escape.txt").exists())


class VerificationTests(Fixture):
    def published(self) -> Path:
        target = self.root / "published"
        with zipfile.ZipFile(io.BytesIO(self.archive)) as bundle:
            bundle.extractall(target)
        return target

    def test_changed_missing_or_unlisted_published_file_fails(self):
        for change, pattern in ((lambda p: (p / "build" / "build.log").write_text("tampered\n"), "bytes differ"),
                                (lambda p: (p / "source-identity.txt").unlink(), "missing \\['source-identity"),
                                (lambda p: (p / "extra.txt").write_text("x"), "unlisted \\['extra.txt'\\]")):
            shutil.rmtree(self.root / "published", ignore_errors=True)
            published = self.published()
            change(published)
            with self.subTest(pattern=pattern), self.assertRaisesRegex(pe.EvidenceError, pattern):
                pe.verify(published, self.original, self.seal, require_pass=False)

    def test_manifest_identity_must_be_the_sealed_one(self):
        published = self.published()
        # A consistently rewritten manifest (file and listing both changed)
        # is detected by the sealed manifest identity.
        (published / "build" / "build.log").write_text("rewritten\n")
        listing = (published / pe.SEAL).read_text().splitlines()
        listing = [f"{pe.sha256_file(published / 'build' / 'build.log')}  build/build.log"
                   if line.endswith("  build/build.log") else line for line in listing]
        (published / pe.SEAL).write_text("\n".join(listing) + "\n")
        with self.assertRaisesRegex(pe.EvidenceError, "published EVIDENCE.sha256 SHA-256 .* is not the sealed"):
            pe.verify(published, self.original, self.seal, require_pass=False)

    def test_original_must_still_equal_the_sealed_evidence(self):
        published = self.published()
        (self.original / "provisioning" / "PROVENANCE.txt").write_text("changed after sealing\n")
        with self.assertRaisesRegex(pe.EvidenceError, "retained original evidence bytes differ"):
            pe.verify(published, self.original, self.seal, require_pass=False)

    def test_qualification_manifest_and_pass_are_required_after_a_qualified_run(self):
        published = self.published()
        with self.assertRaisesRegex(pe.EvidenceError, "required evidence absent"):
            pe.verify(published, self.original, self.seal, require_pass=True)

    def test_seal_refuses_links_and_resealing(self):
        with self.assertRaisesRegex(pe.EvidenceError, "already exists"):
            pe.seal(self.original)
        other = self.root / "other"
        other.mkdir()
        (other / "a.txt").write_text("a")
        (other / "host").symlink_to("/etc/hostname")
        with self.assertRaisesRegex(pe.EvidenceError, "symbolic link in the evidence directory: host"):
            pe.seal(other)
        (other / "host").unlink()
        (other / "A.txt").write_text("A")
        with self.assertRaisesRegex(pe.EvidenceError, "differ only in case"):
            pe.seal(other)


WORKFLOW = Path(__file__).resolve().parents[1] / ".github" / "workflows" / "aravis-instrumented-tsan.yml"
WRITER = r'(?:\btee(?: -a)?|>>?|\bcp "[^"]+"|--output)\s+"\$(?:QA_ROOT|root)/artifact/{}"'


def unwritten_required_records(workflow: str) -> list[str]:
    """Required records (published_evidence.REQUIRED_RECORDS) that no command
    in the workflow text BEFORE the seal step writes, by their exact path,
    into the evidence directory. Plain text, so no YAML dependency."""
    seal = re.search(r"^\s+id: seal$", workflow, re.M)
    if seal is None:
        raise AssertionError("workflow has no seal step")
    before = workflow[:seal.start()]
    return [record for record in pe.REQUIRED_RECORDS if not re.search(WRITER.format(re.escape(record)), before)]


class WorkflowContractTests(unittest.TestCase):
    """GIGE-MEL-QA-004-R2. Every record that `verify --require-pass` demands
    must be written, by its exact path, by a workflow step that runs before
    the seal. Hosted run 49181510612 passed the matrix but failed
    verification with "required evidence absent: ['provisioning/provision.log']".
    The workflow never wrote that file; the R1 container rehearsal had written
    it itself, outside the workflow."""

    def test_every_required_record_is_written_before_the_seal(self):
        workflow = WORKFLOW.read_text(encoding="utf-8")
        self.assertEqual(unwritten_required_records(workflow), [])
        self.assertIn("scripts/published_evidence.py seal", workflow)

    def test_a_required_record_that_is_not_written_is_detected(self):
        # Negative control: the provisioning step without its log, as in the
        # hosted run, and a record written only after the seal.
        workflow = WORKFLOW.read_text(encoding="utf-8")
        kept = ' 2>&1 \\\n            | tee "$QA_ROOT/artifact/provisioning/provision.log" || status=$?'
        self.assertIn(kept, workflow)
        self.assertEqual(unwritten_required_records(workflow.replace(kept, " || status=$?")),
                         ["provisioning/provision.log"])
        late = workflow.replace('> "$QA_ROOT/artifact/build/cache-options.txt"', "> /dev/null")
        late = late.replace("        id: seal\n", '        id: seal\n        # cp "x" "$QA_ROOT/artifact/build/cache-options.txt"\n')
        self.assertEqual(unwritten_required_records(late), ["build/cache-options.txt"])


@unittest.skipUnless(shutil.which("g++") and probe.first_line(["g++", "-print-file-name=libtsan.so.2"]).startswith("/"),
                     "needs g++ and libtsan")
class RuntimeProbeTests(unittest.TestCase):
    def test_probe_runs_instrumented_code_and_detects_a_race(self):
        passed, report = probe.probe("g++", False, {"PATH": "/usr/bin:/bin", "TSAN_OPTIONS": "report_bugs=0"})
        text = "\n".join(report)
        self.assertTrue(passed, text)
        self.assertIn("probe synchronized: PASS", text)
        self.assertIn("probe race-control: PASS (data race reported; exit 66", text)
        # An inherited option that would hide the race is withheld.
        self.assertIn("withheld: TSAN_OPTIONS", text)
        self.assertRegex(text, r"observation vm.mmap_rnd_bits: (verified \d+|unavailable)")
        self.assertTrue(text.endswith("verdict: COMPATIBLE"))

    def test_runtime_initialization_failure_fails_the_probe(self):
        with tempfile.TemporaryDirectory() as temp:
            source, executable = Path(temp) / "p.cpp", Path(temp) / "p"
            source.write_text(probe.SOURCE)
            subprocess.run(["g++", "-fsanitize=thread", "-pthread", str(source), "-o", str(executable)], check=True)
            failing = Path(temp) / "failing"
            # A stand-in for a runtime that cannot initialize on this kernel.
            failing.write_text("#!/bin/sh\necho 'FATAL: ThreadSanitizer: unexpected memory mapping 0x1-0x2' >&2\n"
                               "exit 1\n")
            failing.chmod(0o755)
            runtime = probe.os.path.realpath(probe.first_line(["g++", "-print-file-name=libtsan.so.2"]))
            ok, summary, lines = probe.run_probe(failing, "synchronized", runtime, {"PATH": "/usr/bin:/bin"})
            self.assertFalse(ok)
            self.assertIn("no TSan runtime mapped", summary)
            self.assertIn("FATAL: ThreadSanitizer: unexpected memory mapping 0x1-0x2", lines)
            ok, summary, _ = probe.run_probe(executable, "synchronized", runtime, {"PATH": "/usr/bin:/bin"})
            self.assertTrue(ok, summary)

    def test_unreadable_setting_is_recorded_as_unavailable_not_as_a_failure(self):
        with tempfile.TemporaryDirectory() as temp:
            lines = probe.observe("vm.example", str(Path(temp) / "absent"), try_sudo=False)
        self.assertEqual(len(lines), 1)
        self.assertRegex(lines[0], r"^observation vm.example: unavailable to the runner user \(FileNotFoundError")


if __name__ == "__main__":
    unittest.main()
