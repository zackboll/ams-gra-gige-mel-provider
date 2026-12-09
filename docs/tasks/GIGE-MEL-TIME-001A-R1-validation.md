# GIGE-MEL-TIME-001A-R1 — validation

See the [producer audit and validation design](GIGE-MEL-TIME-001A-R1-design.md).
No physical camera, detector or Cognex operation was performed.

## Baseline reproduction

Extract the previous analyzer at `0b1cf5d0428630ef40effd03f9df8b7567c415ac`
(tree `8fdefcbf3bc4dc8dd1d40bb98f74a442bdd0e1bc`). The regression fixture generator
in `tests/support/aravis_timing_report.py` constructs the complete selected v1
schema. Request three payloads each from transports 0 and 1 and declare
products 100 and 300 on 0 and 200 on 1. Remove payload `(0, 14, 3)` and its
two siblings without changing the session, any product declaration or summary.

| Input | Records | Transport 0 payloads / images | Transport 1 payloads / images | Baseline result | Corrected result |
| --- | ---: | ---: | ---: | --- | --- |
| Complete | 20 | 3 / 6 | 3 / 3 | Exit 0, six payload events and nine component associations; empty stderr | Exit 0, byte-identical analysis output |
| One payload group removed | 17 | 2 / 4 | 3 / 3 | **Exit 0**, five payload events and seven component associations; empty stderr | **Exit 1**, empty stdout |

The original outputs both stated `timestamp_qualified=false`. The omitted
payload disappears silently from the second output; it still lists all three
observations on transport 1 and the first two on transport 0. The unedited
summary still claims six payloads and nine images. The corrected diagnostic is:

```text
Invalid timing report 1: record 17 ('summary'): transport 0 payload count: expected 3, got 2
```

Reproduce both baseline CLI runs from the repository root; the same omitted
payload case is retained in `test_whole_payload_loss_regression`:

```sh
work=$(mktemp -d)
git show 0b1cf5d0428630ef40effd03f9df8b7567c415ac:scripts/aravis_timing_analysis.py > "$work/baseline.py"
PYTHONPATH=tests python3 -B - "$work" <<'PY'
import sys
from pathlib import Path
from support.aravis_timing_report import complete_report, encode, without_final_transport_zero_payload

directory = Path(sys.argv[1])
records = complete_report()
(directory / 'complete.jsonl').write_bytes(encode(records))
(directory / 'removed.jsonl').write_bytes(encode(without_final_transport_zero_payload(records)))
PY
for name in complete removed; do
    python3 "$work/baseline.py" "$work/$name.jsonl"; printf 'exit=%s\n' "$?"
done
```

## SDK-free regression coverage

Run `ctest --test-dir BUILD_DIR -R '^aravis_timing_analysis$' --output-on-failure`
or `python3 -B tests/aravis_timing_analysis_test.py -v`. Complete singleton,
multipart, reversed and interleaved two-transport inputs preserve identical
cross-transport block IDs, repeat and wrap observations, absent versus zero
values, `UINT64_MAX` and the exact signed interval `-UINT64_MAX`. The same
complete report supplied twice yields separate histories. A valid input
followed by an invalid report emits no partial analysis.

Deterministic mutations cover whole payload/transport/product observation loss,
missing topology, wrong or duplicate IDs/keys, orphan and crossed components,
missing/duplicate siblings, excess payloads, bad ordering/generation, summary
loss/duplication and counter mismatches, malformed configuration/representation/
stride or native identity, and false timing claims. JSONL controls cover
duplicate keys at two nesting levels, non-objects, nonstandard constants,
truncated or unterminated records, unsupported schema/type, exact unsigned
type/range errors, invalid UTF-8, and independent byte bounds. The tests require
status 1, empty stdout and a diagnostic for the intended failure.

## Actual producer compatibility

CTest `aravis_selected_timing` wraps the existing native executable with a
Python test driver. The same controlled fixture and acquisition calls generate
three reports, then the offline CLI validates their original bytes after native
cleanup. The multipart case requests three payloads per transport and yields
six native parents and nine logical components. Its independently scripted SDK
buffer values on transport 0 are `18446744073709551606`, the same value again,
then zero. The output preserves the signed decrease `-18446744073709551606`.
The harness checks exact observed unsigned values from both SDK timestamp
fields, associations, both frequencies (observed 1 GHz and observed zero), the
failed frequency read, and the unverified GVSP path on all transports. These
native SDK paths expose both timestamp observations even on fallback; the
summary missing counts are zero. Nonzero missing counts are exercised offline.

The first compatibility run exposed an overstrict draft identity check:
`DeviceVersion` can be present with an empty SDK string. The final check
distinguishes empty observed metadata from an unavailable field without
changing the report producer.

## Local qualification

Executable qualification source: `536d90762f0b6d5fa7410477ba64a7810094e1d3`,
tree `2bc614033720a8ee9ba45e2580140164693d26c8`. Starting and final base:
`0b1cf5d0428630ef40effd03f9df8b7567c415ac`. Debian 13 x86-64, Linux 6.12.121,
GCC 14.2.0, Clang 19.1.7, Aravis 0.8.36, eBUS Pv 6.5.3.7155 and GenTL 1.6.
Hardware test gates were OFF; native SDK libraries were not sanitizer-built.
Native campaigns that share the controlled GVCP port ran serially. GCC sanitizer
lanes used halt-on-error and ASan leak detection, with no new TSan suppression.

| Campaign | Result |
| --- | --- |
| SDK-free GCC Debug, GCC Release, Clang Debug, GCC ASan/UBSan and GCC TSan | **70/70 each**. The offline CLI suite includes all malformed-report controls. |
| Combined GCC Debug — Aravis / Pleora / GenTL | **153/153** (198.84 s), including 60 GenTL tests, both timestamp contracts, Aravis and Pleora multipart regressions and native payload bounds and ownership. |
| Focused native GCC ASan/UBSan and GCC TSan | **7/7 each** (29.32 s and 31.50 s). Selected observer-to-analyzer, singleton time, Aravis/Pleora multipart, Pleora retirement, payload bounds and GVCP ownership. |
| Installed consumers and isolation | SDK-free Release and combined Debug: freshly installed single, multi and mixed Image consumers and standalone MEL, Stack and Task consumers passed. Common provider dependencies remain SDK-free; Aravis isolation verifier passed. |
| Dependency integrity | Verified 120 pinned MEL files, 2 JSON files, pinned Aravis and GenApi archives, the GenTL header, and all 1,464 external eBUS file digests. |
| Documentation | Doxygen 1.14.0/Graphviz site validation passed with the [existing GenTL parser warning](../documentation-warnings.md). |
| Traceability and evidence index | 125 declaration dispositions, 13 traceability negative controls, 73 evidence records and 5 evidence-index negative controls. Proprietary-content guard and Git whitespace checks passed. |

The only C++ edit is a test-only output-directory argument; no production,
installed interfaces, profile headers or acquisition lifecycle changed. The
[inherited expanded native TSan finding](GIGE-MEL-FOV-002-validation.md#local-qualification)
from PR #77 remains open and outside this correction. No suppression, skip or
lifecycle workaround is introduced here.

## Remaining qualification

This is structural consistency, not authentication, tamper resistance or
chain-of-custody qualification. Formal evidence storage may require separate
source identities and digests. `timestamp_qualified=false` remains mandatory.
Production timestamps, physical timing qualification, cross-transport
synchronization and PROFILE-001 `BLOCKED_SENSOR_INTERFACE_EVIDENCE` are unchanged.
Fresh independent technical review and hosted CI are mandatory merge gates.

**Local disposition: `READY_FOR_INDEPENDENT_REVIEW — TIMING_EVIDENCE_INTEGRITY_SCOPE`.**