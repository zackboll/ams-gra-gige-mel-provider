# GIGE-MEL-SURFACE-HEALTH — Validation

**Scope:** [Path B](GIGE-MEL-SURFACE-HEALTH-design.md). No physical camera,
hardware BIT execution, diagnostic source or public SPI change. Native gates
use SDK fixtures and loopback only; the Aravis Fake readiness correction from
PR #102 remains intact.

Path B corrects demonstrated provider-software behavior without inventing a
device observation contract. The pinned types do not settle device identity,
freshness, failure provenance or the separation of provider and device faults
for a future optional read-only source. Hardware BIT and genuine event sources
still need separate contracts; neither was exercised or implemented here.

## Deterministic before and after

Baseline production is PR #102 merge `3703419ce265b40018ec0b6b7850660498be12b1`,
tree `60253b87ae0ebd76f8329ee618b64e338e07185c`. The new assertions first ran
against those production bytes, then against the correction. Retained baseline
logs and first-attempt exit codes are in `build/surface-health/baseline/`.

| Contract | Baseline result | Corrected assertion |
| --- | --- | --- |
| Unsupported registration | `lifecycle-final.log`, exit 1: callback reentry observes `NotSupported` where `Fail` is required | Empty/nonempty registration on live enabled/disabled, same/cross-Control reentry, retired/replacement handles; no retention, call or backend operations. Existing discovery test checks exact capability set. |
| Expired Control before Health detach | `retiring-final.log`, exit 1: returned `NotSupported` after Control expiry but before Health detached | Block Image destruction after stop under the operation lock. Before Health detach, both callable forms for all four types return `Fail`; teardown can then resume. |
| Timing apply or readback | `timing-final.log`, exit 1: old Status still `Standby` paired with `applying` Detailed | Single-worker batches at two barriers: old in-flight batch stays old, a fresh `applying` batch is Status `Unknown` with transaction description and CSCI `Unknown`/`Available`. No current or historical timing fields until readback settles. |

First test-development attempts are retained: one compile failure (observer
map API conversion), one callback assertion first surfaced at its enclosing
completion check because callback exceptions are contained, and one teardown fixture timeout (scripted
receiver needed explicit wake after cancellation). The corrected fixtures
reproduce both production defects with no timeout. The first corrected focused
run also detected obsolete precedence expectations in the existing required
metadata tests (reentry, then the post-Control replacement handle); see
`focused/run.log` and `focused/recheck.log` (both CTest exit 8). Those expectations
now distinguish usable and lifecycle-invalid contexts, without removing the prior
non-retention and no-publication assertions. The final corrected focused run
(`focused/final.log`, exit 0) passed all four CTests: `provider_contract`,
`provider_prepared_acquisition`, `provider_multi_image_timing`, and
`provider_timing_health_observation`. The qualification integrity and final
verification gates checked the retained failure hashes; none of those failures
count as a passing gate.

Existing direct evidence covers valid idle and owned Image, Stack and virtual
tasking, timing invalidation/readback/recovery, terminal fault and explicit
retirement, unresolved cleanup, held buffers and non-frame rejection, and the
software BIT catalogue, malformed requests, replay, fault lifetime, host UTC,
revision and subsystem sequence. `provider_contract` includes Health disable,
detach, reentry, throwing callbacks, and teardown tests. BIT preparation failure
is exercised by the existing test-executable clock interposer. Subsystem
allocation failure and operation-free rejection/no worker creation remain
source-reviewed; there is no new production fault or worker seam.

## Qualification ledger

**24/24 required gates passed**, with `TERMINAL_QUALIFICATION_EXIT=0`. The
serial supervisor (PID `515008`) ran on clean candidate
`4791cb4de64d1ae566367e8c66d266fcb187274a`, tree
`144aa0d391bb390a30fe1934163f197085a73d85`. Every gate's before/after record
matches that identity. Host: Debian 13 x86-64; GCC 14.2.0, Clang 19.1.7,
CMake/CTest 3.31.6, Doxygen 1.14.0. Exact toolchain and dependency identities,
CMake caches, expected and actual CTest inventories, JUnit results, per-gate
logs/exit statuses, `integrated-ledger.tsv`, and `terminal.txt` are retained in
`build/surface-health/candidate/`. All listed gate logs have exit 0.

| Gate log stem | Result |
| --- | --- |
| `integrity` | Verified pins, JSON, provenance/traceability and completeness against the pinned declaration checkouts, evidence index and retained failure hashes. The PR #102 Aravis Fake correction is byte-identical. |
| `documentation` | 115/115 evidence rows rendered in source order with the exact required record links. Three established Doxygen warnings, unchanged after normalization of verified roots and movement of unchanged generated lines. The normalizer rejected a changed message in a disposable control. |
| `dev` | SDK-free GCC Debug: 88/88. |
| `release` | SDK-free GCC Release: 88/88. |
| `clang` | SDK-free Clang Debug: 88/88. |
| `asan` | SDK-free ASan/UBSan with leak detection: 88/88. |
| `tsan` | SDK-free TSan: 88/88. |
| `installed-dev` | Installed GCC Debug consumers and standalone examples passed. |
| `installed-release` | Installed GCC Release consumers and standalone examples passed. |
| `installed-clang` | Installed Clang Debug consumers and standalone examples passed. |
| `installed-profile-sdk` | Independently built SDK-free installed profile SDK and identity checks passed. |
| `stock-dev` | Stock Aravis 0.8.36/native GCC Debug: 103/103. |
| `isolation-dev` | SDK-free common package isolation passed. |
| `isolation-stock-dev` | Stock Aravis/native GCC Debug package isolation passed. |
| `stock-release` | Stock Aravis/native GCC Release: 103/103. |
| `isolation-stock-release` | Stock Aravis/native GCC Release package isolation passed. |
| `stock-clang` | Stock Aravis/native Clang Debug: 103/103. |
| `isolation-stock-clang` | Stock Aravis/native Clang Debug package isolation passed. |
| `stock-asan` | Stock Aravis/native ASan/UBSan with leak detection: 103/103. |
| `stock-tsan` | Hosted-equivalent stock Aravis TSan: 99/99. Aravis enabled, native factory/qualification and unsuppressed instrumented mode disabled. |
| `instrumented` | Full unsuppressed GCC 14 / Aravis 0.8.36 / GLib 2.84.4 TSan matrix: 15/15, zero sanitizer reports, clean retirement. |
| `matrix-independent` | Verified the passing matrix verdict and all 149 files in the evidence manifest independently of execution. |
| `relocated-native` | Relocated native factory, agreement admission and timestamp-publication rejection, installed profile authoring, independent native consumers and common-package isolation passed. |
| `verify` | Integrated ledger verified every required gate's log, result, identity and retained failure checksums. |

The named CTest inventories were compared with the expected inventories and
with each lane's JUnit results: no missing tests, skips or failures. No
previous revision's passing gate was substituted for this candidate's runs.

## Delivery applicability and remaining work

Refreshed `origin/main` at PR #102 produced the qualified candidate tree in a
prospective merge. The follow-up delivery commit changes only this validation
record, not provider, adapter, test, installed profile, CMake, workflow or
dependency inputs. The executable and package results remain applicable to
that tree; documentation and integrity are checked again on the delivery HEAD.

Completeness remains **94 applicable**, **40/94 functional (42.6%)** and
**66/94 surface (70.2%)**, with **9 Health rows (1 generic, 4 partial, 4
stubbed)**. Device reachability, device health and hardware BIT remain unknown.
The [design](GIGE-MEL-SURFACE-HEALTH-design.md) records the missing capability
enumerators and unresolved required DiscreteStatus/security-audit reporting,
the proposed read-only source contract and the separate hardware BIT gate.
Track remains Path C, Instrumentation remains `BLOCKED_PENDING_UPSTREAM_SEMANTICS`,
and Cognex remains `TIMESTAMP_PROVENANCE_BLOCKED`. No physical camera was
contacted and no physical-device result is claimed.