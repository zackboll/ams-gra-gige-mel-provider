#!/usr/bin/env python3
"""Publication of the hosted qualification evidence (GIGE-MEL-QA-004-R1).

  seal    write EVIDENCE.sha256 over every regular file of the DEDICATED
          evidence directory (source identity, provisioning, build and the
          complete qualification directory, including its own
          MANIFEST.sha256). Print the manifest's SHA-256, the identity that
          is kept OUTSIDE the artifact (job output and job log).
  fetch   download the EXACT uploaded artifact by its ID through the GitHub
          REST API. The artifact's metadata must match the expected name,
          run and upload digest, and so must the SHA-256 of the downloaded
          zip. Members are extracted only as regular files below the
          destination.
  verify  the downloaded directory against the original identity:
          - the SHA-256 of its EVIDENCE.sha256 equals the sealed one;
          - every listed file is present with the listed bytes, and no
            file is unlisted;
          - it is identical to the retained original directory;
          - the qualification MANIFEST.sha256 also holds.
          With --require-pass, the matrix summary must also record PASS.

The evidence is the set of regular files. upload-artifact v6 publishes
files and drops directories, so empty directories are not published. A
symbolic link, a special file or a case-only path collision in the
evidence directory makes sealing fail.

Retrieval is by artifact ID. The REST endpoints are the documented ones
(GET /repos/{owner}/{repo}/actions/artifacts/{id} and .../zip). A freshly
finalized artifact can briefly be absent from the service's listing (see
actions/download-artifact#505). Only that absence (HTTP 404) and transient
service errors (HTTP 5xx, connection errors) are retried, at most
FETCH_ATTEMPTS times with bounded delays. Every other failure is final at
once, as is a digest mismatch.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import stat
import sys
import time
import urllib.error
import urllib.request
import zipfile

SEAL = "EVIDENCE.sha256"
QUALIFICATION = "qualification"
QUALIFICATION_MANIFEST = "MANIFEST.sha256"
# The records every complete hosted qualification publishes besides the
# qualification directory (checked with --require-pass).
REQUIRED_RECORDS = ("source-identity.txt", "provisioning/packages.txt", "provisioning/runner-environment.txt",
                    "provisioning/tsan-runtime-probe.txt", "provisioning/PROVENANCE.txt",
                    "provisioning/archives.sha256", "provisioning/duration.txt", "provisioning/provision.log",
                    "build/configure.log", "build/build.log", "build/cache-options.txt", "build/duration.txt")
API = "https://api.github.com"
FETCH_ATTEMPTS = 6
FETCH_DELAYS = (5, 10, 15, 20, 30)  # seconds between attempts (80 s in total at most)
REQUEST_TIMEOUT = 120
RETRIED_STATUS = {404, 500, 502, 503, 504}


class EvidenceError(RuntimeError):
    """The published evidence cannot be established as the original evidence."""


def sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with open(path, "rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def regular_files(root: Path) -> dict[str, Path]:
    """relative POSIX path -> path of every regular file below ROOT. A
    symbolic link or special file is an error: the directory is dedicated
    evidence, and nothing outside it may be published through a link."""
    found: dict[str, Path] = {}
    for directory, subdirectories, files in os.walk(root, followlinks=False):
        for name in subdirectories + files:
            path = Path(directory) / name
            mode = path.lstat().st_mode
            relative = path.relative_to(root).as_posix()
            if stat.S_ISLNK(mode):
                raise EvidenceError(f"symbolic link in the evidence directory: {relative}")
            if name in files:
                if not stat.S_ISREG(mode):
                    raise EvidenceError(f"special file in the evidence directory: {relative}")
                found[relative] = path
    return found


def read_manifest(path: Path) -> dict[str, str]:
    listed: dict[str, str] = {}
    for line in path.read_text(encoding="utf-8").splitlines():
        digest, _, name = line.partition("  ")
        if not re.fullmatch(r"[0-9a-f]{64}", digest) or not name or name in listed:
            raise EvidenceError(f"malformed manifest line in {path.name}: {line[:120]}")
        listed[name] = digest
    return listed


def check_tree(root: Path, listed: dict[str, str], label: str) -> int:
    """ROOT holds exactly the LISTED files (besides the seal) with the listed bytes."""
    present = {k: v for k, v in regular_files(root).items() if k != SEAL}
    missing, unlisted = sorted(set(listed) - set(present)), sorted(set(present) - set(listed))
    if missing or unlisted:
        raise EvidenceError(f"{label} differs from {SEAL}: missing {missing[:5]}, unlisted {unlisted[:5]}")
    changed = [name for name, path in present.items() if sha256_file(path) != listed[name]]
    if changed:
        raise EvidenceError(f"{label} bytes differ from {SEAL}: {changed[:5]}")
    return sum(path.stat().st_size for path in present.values())


def seal(root: Path) -> tuple[str, int, int]:
    """Write ROOT/EVIDENCE.sha256; return (its SHA-256, files, bytes)."""
    if (root / SEAL).exists():
        raise EvidenceError(f"{root / SEAL} already exists; the evidence is sealed once")
    files = regular_files(root)
    if not files:
        raise EvidenceError(f"no evidence in {root}")
    # Artifact paths are case-insensitive: a case-only collision would be
    # overwritten in the upload, so it cannot be published unambiguously.
    folded: dict[str, str] = {}
    for name in files:
        if name.lower() in folded:
            raise EvidenceError(f"evidence paths differ only in case: {folded[name.lower()]} / {name}")
        folded[name.lower()] = name
    lines = [f"{sha256_file(path)}  {name}\n" for name, path in sorted(files.items())]
    (root / SEAL).write_text("".join(lines), encoding="utf-8")
    return sha256_file(root / SEAL), len(files), sum(p.stat().st_size for p in files.values())


# --------------------------------------------------------------------------
# Retrieval of the exact uploaded artifact
# --------------------------------------------------------------------------

def request(url: str, token: str, accept: str) -> urllib.request.Request:
    req = urllib.request.Request(url, headers={"Accept": accept, "X-GitHub-Api-Version": "2022-11-28",
                                               "User-Agent": "gige-mel-qualification"})
    # Never forwarded on the redirect to the signed blob-storage URL.
    req.add_unredirected_header("Authorization", f"Bearer {token}")
    return req


def with_retries(action, what: str, log=print, sleep=time.sleep):
    """ACTION() with bounded retries of artifact absence (404) and transient
    service failures only. Returns its result or raises EvidenceError."""
    for attempt in range(1, FETCH_ATTEMPTS + 1):
        try:
            return action()
        except urllib.error.HTTPError as error:
            transient, reason = error.code in RETRIED_STATUS, f"HTTP {error.code} {error.reason}"
        except (urllib.error.URLError, TimeoutError, ConnectionError) as error:
            transient, reason = True, f"{type(error).__name__}: {getattr(error, 'reason', error)}"
        if not transient:
            raise EvidenceError(f"{what}: {reason} (not retried)")
        if attempt == FETCH_ATTEMPTS:
            raise EvidenceError(f"{what}: {reason} after {FETCH_ATTEMPTS} attempts")
        delay = FETCH_DELAYS[min(attempt - 1, len(FETCH_DELAYS) - 1)]
        log(f"published-evidence: {what}: {reason} (attempt {attempt}/{FETCH_ATTEMPTS}); retrying in {delay} s")
        sleep(delay)
    raise AssertionError("unreachable")


def safe_extract(archive: Path, destination: Path) -> int:
    """Extract regular files and directories only, each strictly below
    DESTINATION. Any other member is an error. Returns the number of files."""
    files = 0
    root = destination.resolve()
    with zipfile.ZipFile(archive) as bundle:
        names = [m.filename for m in bundle.infolist()]
        if len(names) != len(set(names)):
            raise EvidenceError("artifact zip contains duplicate members")
        for member in bundle.infolist():
            name = member.filename
            path = PurePosixPath(name)
            kind = (member.external_attr >> 16) & 0o170000
            if (not name or "\\" in name or path.is_absolute() or ".." in path.parts
                    or kind not in (0, stat.S_IFREG, stat.S_IFDIR)):
                raise EvidenceError(f"unsafe artifact member: {name!r}")
            target = (root / path).resolve()
            if root not in target.parents and target != root:
                raise EvidenceError(f"artifact member outside the destination: {name!r}")
            if member.is_dir():
                target.mkdir(parents=True, exist_ok=True)
                continue
            target.parent.mkdir(parents=True, exist_ok=True)
            with bundle.open(member) as source, open(target, "xb") as sink:
                for block in iter(lambda: source.read(1 << 20), b""):
                    sink.write(block)
            files += 1
    return files


def fetch(repository: str, artifact_id: int, name: str, run_id: str, digest: str, token: str,
          destination: Path, opener=urllib.request.urlopen, sleep=time.sleep) -> dict:
    """Download artifact ARTIFACT_ID and extract it into DESTINATION (which
    must not exist). The metadata (name, run, not expired, digest) and the
    downloaded zip's SHA-256 must match the upload."""
    if destination.exists():
        raise EvidenceError(f"{destination} already exists; a fresh directory is required")
    if not re.fullmatch(r"[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+", repository) or artifact_id <= 0:
        raise EvidenceError(f"invalid artifact identity {repository} {artifact_id}")
    expected = digest.removeprefix("sha256:").lower()
    if not re.fullmatch(r"[0-9a-f]{64}", expected):
        raise EvidenceError(f"invalid upload digest {digest!r}")
    base = f"{API}/repos/{repository}/actions/artifacts/{artifact_id}"

    def metadata() -> dict:
        with opener(request(base, token, "application/vnd.github+json"), timeout=REQUEST_TIMEOUT) as response:
            return json.load(response)
    started = time.monotonic()
    meta = with_retries(metadata, f"artifact {artifact_id} metadata", sleep=sleep)
    problems = []
    if meta.get("id") != artifact_id or meta.get("name") != name:
        problems.append(f"artifact is {meta.get('id')} {meta.get('name')!r}, not {artifact_id} {name!r}")
    if str((meta.get("workflow_run") or {}).get("id")) != str(run_id):
        problems.append(f"artifact belongs to run {(meta.get('workflow_run') or {}).get('id')}, not {run_id}")
    if meta.get("expired"):
        problems.append("artifact expired")
    if str(meta.get("digest") or "").removeprefix("sha256:").lower() != expected:
        problems.append(f"artifact digest {meta.get('digest')} differs from the upload digest {expected}")
    if problems:
        raise EvidenceError("; ".join(problems))
    destination.mkdir(parents=True)
    archive = destination.parent / f"{destination.name}.zip"

    def download() -> None:
        with opener(request(f"{base}/zip", token, "application/vnd.github+json"),
                    timeout=REQUEST_TIMEOUT) as response, open(archive, "wb") as sink:
            for block in iter(lambda: response.read(1 << 20), b""):
                sink.write(block)
    with_retries(download, f"artifact {artifact_id} download", sleep=sleep)
    downloaded = sha256_file(archive)
    if downloaded != expected:
        raise EvidenceError(f"downloaded zip SHA-256 {downloaded} differs from the upload digest {expected}")
    files = safe_extract(archive, destination)
    size = archive.stat().st_size
    archive.unlink()
    return {"artifact_id": artifact_id, "name": name, "run": str(run_id), "zip_sha256": downloaded,
            "zip_bytes": size, "files": files, "seconds": round(time.monotonic() - started, 1)}


# --------------------------------------------------------------------------
# Verification against the original identity
# --------------------------------------------------------------------------

def verify(published: Path, original: Path, seal_sha256: str, require_pass: bool) -> dict:
    """The published directory is the sealed original evidence."""
    expected = seal_sha256.removeprefix("sha256:").lower()
    if not re.fullmatch(r"[0-9a-f]{64}", expected):
        raise EvidenceError(f"invalid sealed manifest identity {seal_sha256!r}")
    for label, root in (("published", published), ("original", original)):
        if not (root / SEAL).is_file():
            raise EvidenceError(f"{SEAL} missing in the {label} evidence ({root})")
        actual = sha256_file(root / SEAL)
        if actual != expected:
            raise EvidenceError(f"{label} {SEAL} SHA-256 {actual} is not the sealed identity {expected}")
    listed = read_manifest(published / SEAL)
    size = check_tree(published, listed, "published evidence")
    check_tree(original, listed, "retained original evidence")
    # Only regular files are evidence: upload-artifact v6 publishes files and
    # drops directories, so an empty directory is not part of the artifact.
    outcome = {"files": len(listed), "bytes": size, "seal_sha256": expected, "qualification": None}
    qualification = published / QUALIFICATION
    if (qualification / QUALIFICATION_MANIFEST).is_file():
        inner = read_manifest(qualification / QUALIFICATION_MANIFEST)
        present = {k: v for k, v in regular_files(qualification).items() if k != QUALIFICATION_MANIFEST}
        if set(inner) != set(present) or any(sha256_file(present[n]) != d for n, d in inner.items()):
            raise EvidenceError(f"qualification directory differs from its {QUALIFICATION_MANIFEST}")
        outcome["qualification"] = {"manifest_sha256": sha256_file(qualification / QUALIFICATION_MANIFEST),
                                    "files": len(inner)}
    if require_pass:
        missing = [name for name in REQUIRED_RECORDS if name not in listed]
        if missing:
            raise EvidenceError(f"required evidence absent: {missing}")
        if outcome["qualification"] is None:
            raise EvidenceError(f"qualification {QUALIFICATION_MANIFEST} absent")
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import instrumented_tsan_matrix as matrix
        try:
            matrix.verify_manifest(qualification)
            summary = json.loads((qualification / matrix.SUMMARY).read_text(encoding="utf-8"))
            verdict = summary["matrix"]["verdict"]
            recomputed = matrix.aggregate(summary["targets"])["verdict"]
        except (matrix.MatrixError, OSError, ValueError, KeyError) as error:
            raise EvidenceError(f"qualification evidence invalid: {error}") from None
        if (verdict, recomputed) != ("PASS", "PASS"):
            raise EvidenceError(f"recorded qualification verdict is {verdict} (recomputed {recomputed})")
        outcome["verdict"] = verdict
    return outcome


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    seal_parser = sub.add_parser("seal", help="write EVIDENCE.sha256 and print its SHA-256")
    seal_parser.add_argument("--evidence", required=True, type=Path)
    fetch_parser = sub.add_parser("fetch", help="download the exact uploaded artifact by ID")
    fetch_parser.add_argument("--repository", required=True)
    fetch_parser.add_argument("--artifact-id", required=True, type=int)
    fetch_parser.add_argument("--name", required=True)
    fetch_parser.add_argument("--run-id", required=True)
    fetch_parser.add_argument("--digest", required=True, help="the upload's artifact-digest output")
    fetch_parser.add_argument("--destination", required=True, type=Path)
    verify_parser = sub.add_parser("verify", help="verify published evidence against the original identity")
    verify_parser.add_argument("--published", required=True, type=Path)
    verify_parser.add_argument("--original", required=True, type=Path)
    verify_parser.add_argument("--seal-sha256", required=True)
    verify_parser.add_argument("--require-pass", action="store_true")
    args = parser.parse_args()
    try:
        if args.command == "seal":
            digest, files, size = seal(args.evidence)
            print(f"sealed {files} evidence files, {size} bytes; {SEAL} sha256 {digest}")
            if os.environ.get("GITHUB_OUTPUT"):
                with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as output:
                    output.write(f"seal-sha256={digest}\n")
            return 0
        if args.command == "fetch":
            token = os.environ.get("GITHUB_TOKEN", "")
            if not token:
                raise EvidenceError("GITHUB_TOKEN is required to fetch the artifact")
            outcome = fetch(args.repository, args.artifact_id, args.name, args.run_id, args.digest, token,
                            args.destination)
            print(f"fetched artifact {outcome['artifact_id']} ({outcome['name']}, run {outcome['run']}): "
                  f"zip {outcome['zip_bytes']} bytes, sha256 {outcome['zip_sha256']} equals the upload digest; "
                  f"{outcome['files']} files extracted in {outcome['seconds']} s")
            return 0
        outcome = verify(args.published, args.original, args.seal_sha256, args.require_pass)
        qualification = outcome["qualification"]
        print(f"published evidence verified: {SEAL} sha256 {outcome['seal_sha256']} (sealed identity); "
              f"{outcome['files']} files, {outcome['bytes']} bytes identical to the retained original; "
              + (f"qualification {QUALIFICATION_MANIFEST} sha256 {qualification['manifest_sha256']} "
                 f"({qualification['files']} files) holds" if qualification else "no qualification manifest")
              + (f"; recorded verdict {outcome['verdict']}" if "verdict" in outcome else ""))
        return 0
    except (EvidenceError, OSError, ValueError, zipfile.BadZipFile) as error:
        print(f"FAIL: published evidence: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
