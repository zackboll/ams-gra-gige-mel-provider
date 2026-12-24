# GIGE-MEL-SURFACE-MISSION-R3 validation

## Candidate and preserved history

R3 qualifies `229f9546d9a3ec148344137acf2f05f5b1478344`, tree
`0d16640e671321b4f1b07f459a06e5e52f3e00b7`. The path-normalization correction
is in the ignored local campaign driver only. No test, public header,
production source, build setting, dependency or suppression changed in R3.

| Campaign | Preserved outcome | Evidence root |
| --- | --- | --- |
| Original, `d005aef6b16f0b0aa43c7c9a5f1adbf62feedbfe` | Documentation table rendered only 79/114 linked evidence entries. | `build/surface-mission/` |
| R1, `cb81280eba4c27a596bef82b472319fe044acf68` | R1 fixed the table and verified 114 links. Stock TSan stopped at an odd-frame assertion, 98/99 tests, exit 8. It was not a sanitizer finding. | `build/surface-mission-r1/` |
| R2, `229f9546d9a3ec148344137acf2f05f5b1478344` | Test-only Aravis Fake correction. Documentation built and validated, but the warning comparison failed, exit 1. R2 introduced **no new Doxygen warning**. The native qualification gates never started. | `build/surface-mission-r2/` |

`build/surface-mission-r3/retained-failures.sha256` records prior terminal and
identity records, R2's gate and supervisor logs, and unmodified warning logs.
The original and R1 manifests and the SURFACE-002 stock TSan log were also
checked. Failed terminal statuses are not changed or counted as passing gates.

## R3 normalization regression and evidence

The old `sed` normalized a build subdirectory in the path but left the
revision-specific parent directory. `old-mismatch.diff` and `old-mismatch.exit`
reproduce that mismatch from the unchanged logs without rerunning Doxygen.
The replacement normalizes only the verified `inputs/` root for each warning
log and compares every other record byte, including continuation lines,
source-relative filename, line and optional column, warning category, text,
order and multiplicity. Paths outside the paired staging root are not rewritten.

`comparator-controls.log` and `comparator-controls/` retain three positives
(real R1/R2 equivalence, original expectation, independently named staging
root), seven changed-warning negatives (add, remove, text, filename, line,
column, multiplicity), and three fail-closed cases (foreign staging root,
malformed warning, absent log). Exactly three pre-existing warnings match.

## R2 Aravis test applicability

[The R2 record](GIGE-MEL-SURFACE-MISSION-R2-validation.md) establishes a
fixture-readiness defect: start can succeed before any real output reaches
decode. Pre-mission main reproduced the assertion under bounded load. The
corrected test independently observes genuine SDK output, then uses the same
150 ms and 500 ms receive budgets. Both selected profile variants pass with
a controlled initial delay and separately fail for withheld delivery or
incorrect odd acceptance. The exact causes of the two historical assertions
are not established; no race was demonstrated. R3 inherits these diagnostics
from R2 on the same test bytes, not as a substitute for native qualification.

## Integrated qualification

The serial campaign finished with `TERMINAL_QUALIFICATION_EXIT=0` and
`SUPERVISOR_EXIT=0`. The read-only integrated verifier reproduced the saved
ledger; original, R1, and R2 failure hashes still match. Its detailed ledger
is `build/surface-mission-r3/candidate/integrated-ledger.tsv`. Each named gate
has a `.log` and `.exit` in the indicated campaign's `candidate/` directory;
executed gates also have before/after identity records. R1 gates below refer to
`cb81280eba4c27a596bef82b472319fe044acf68` (tree
`bd005c7fbcf739f040ba0568c7b02fc6355d4d55`); R3 gates refer to the candidate
listed above.

| Gate evidence | Revision | Result and applicability |
| --- | --- | --- |
| `integrity`, `documentation` | R3 | Pass; all existing validators, 114/114 exact evidence links (`rendered-evidence-audit.txt`), and three unchanged Doxygen warnings. |
| `stock-dev`, `stock-release`, `stock-clang`, `stock-asan` | R3 for affected CTest; R1 for the other 102 CTests in each inventory | All 19 Aravis contract scenarios passed in every R3 build. The 103-test inventories match, and no other target consumes the changed translation unit. |
| `stock-tsan` | R3 | Complete hosted-equivalent stock inventory, 99/99 passed. This replaces the failed R1 suite; the earlier failure remains on record. |
| `instrumented`, `matrix-independent` | R3 | Full unsuppressed Aravis/GLib TSan matrix: 15/15, zero sanitizer reports. The independent verifier checked all 149 manifest files and required a passing verdict. |
| `relocated-native` | R3 | Pass; relocated native factory, installed profile and independent consumer, native admission and timestamp publication blocker. |
| `verify` | R3 | Pass; gate identities, inventory and JUnit coverage, input audit, manifest verification and preserved failure checks. |
| `dev`, `release`, `clang`, `asan`, `tsan` | R1 retained | 88/88 each. The changed Aravis test is not configured or registered in SDK-free lanes. |
| `mutation` | R1 retained | The two mission negative controls build and run `provider_mission_tests` only; mutation inputs unchanged. |
| `installed-dev`, `installed-release`, `installed-clang`, `installed-profile-sdk` | R1 retained | Package/profile and independent consumer and example inputs and assertions unchanged. The Aravis contract executable is not installed. |
| `isolation-dev`, `isolation-stock-dev`, `isolation-stock-release`, `isolation-stock-clang` | R1 retained | Unchanged provider/package and `aravis_adapter_tests` inputs; the changed executable is not part of these checks. |

Refreshed `origin/main` was PR #101 merge
`f647d1839d81e1bcddbc4a0b17ea3b35cc4c3dde` and was already an ancestor of
the qualified candidate. The prospective merge tree matched that candidate.
The delivery commit adds only this validation record. Documentation and
integrity are checked on that revision; prior runtime results apply because
no executable, build, dependency, test or CI input changes.

## Scope

Track remains Path C: unadvertised and unattached, with no source SPI.
StackedImage stays source-gated; the LOS3D precedence and acquisition and
buffer ownership contracts are unchanged. Cognex timestamp and Instrumentation
blockers remain. No physical camera qualification is claimed. Completeness:
94 applicable, 40/94 functional (42.6%), 66/94 surface (70.2%).
