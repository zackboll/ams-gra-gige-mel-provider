# GIGE-MEL-SURFACE-NAV — Validation

## Source and fixture scope

Starting main: commit `eb6824f1e19d9e54c2b248450488da1338941f05`, tree
`dd27094b55e3203402e90894f44468e01457428f` (includes QA-LIFETIME PR #100).
Qualified implementation: commit `e793f54a272b36625359d766b2cbe710ff3bf33e`,
tree `0dbea9eb4069a66bc2c8d3effcdba914e3946936`.
See the [design](GIGE-MEL-SURFACE-NAV-design.md) for the route matrix and
the separate completeness decisions. No physical camera was contacted.

## Focused SDK-free regressions

`provider_fixed_navigation` exercises products 100 and 300 on receiver 0 and
product 200 on receiver 1 with Mono8, Mono16 and unpacked Mono12 synthetic
frames. It checks exact future/callback fields and the original recipient;
no replay, sibling notification or source work; independent time ordering;
shared validation; duplicate/empty registration, reentry and callback throws;
and no advertisement, registration or submission on ambiguous sink routes.
An enabled run checks retained bytes, full-pool drops, explicit release and
reuse, byte-exact product routing, per-source frame timestamps, and unchanged
configuration, transport lifecycle and optional metadata. An invalid frame
timestamp remains rejected even after successful navigation receipt.

A gated send pauses after reservation and before entering the registered
callback. Detach reaches the shared metadata drain and cannot return until the
callback is delivered; a lower timestamp is accepted on the new attachment,
never via the old handle. A second gate holds an accepted response while the
last external Control owner is released; the operation pins Control until
dispatch finishes. The pinned public loader and installed consumer exercise
the singleton API. The existing provider and profile navigation suites retain
the exhaustive validation, exact legacy forwarding, typed sink failures,
uncertainty, exception containment, and retry assertions.

Executed on Debian 13 x86-64 with GCC 14.2: 13/13 selected CTests passed
(`provider_fixed_navigation`, `provider_multistream`, `native_loader`, and
10 profile navigation scenarios), plus 9/9 `provider_tests Navigation`
scenarios. The local output is retained in `build/surface-nav/focused-final.log`.

## Negative controls

The new regression compiled and linked with the unchanged baseline provider
in a disposable worktree. The executable returned 1 at the first valid send,
before advertisement checks: `expected navigation acceptance: navigation is
not associated with fixed Image products` (`baseline.log`, `baseline.exit`).

A separate disposable build of the qualified implementation moved the ordering
threshold to shared runtime state without changing receipt eligibility. The first
valid send succeeded, but product 300's independent submission of the same report
failed with `systemTime must strictly increase within this Image attachment`.
The executable returned 1 at the sibling acceptance assertion. The mutation and
outcome are retained as `shared-timestamp.patch`, `shared-timestamp.log` and
`shared-timestamp.exit`. Neither control relies on a compilation failure or a
timeout. The initial fixture compiler diagnostics (non-const `ErrorOr::get()`
and private recording member access) are kept separately and do not count as
regression detection. Local evidence is under `build/surface-nav/`.

## Completed qualification

Executed December 20–21, 2026 (local time), on Debian 13 x86-64 with GCC 14.2
and Clang 19.1.7. Network fixtures ran serially in loopback-only namespaces.
The five SDK-free lanes used the control-authority tests; the stock Aravis TSan
lane matched the hosted stock-SDK configuration (no native factory). The other
stock Aravis lanes enabled the native factory and its test-only qualification
artifact. The stock and instrumented lanes used Aravis 0.8.36; the instrumented
matrix used GLib 2.84.4. No sanitizer suppressions were added or changed.

| Qualification lane | Executed result |
| --- | --- |
| SDK-free GCC Debug, GCC Release, Clang Debug, ASan/UBSan, TSan | 86/86 CTests in each lane |
| Stock Aravis/native GCC Debug, GCC Release, Clang Debug, ASan/UBSan | 101/101 CTests in each lane |
| Hosted-equivalent stock Aravis TSan | 97/97 CTests; existing stock-SDK suppression policy |
| Unsuppressed instrumented Aravis/GLib TSan | 101 configured CTests; 15/15 existing matrix targets run and passed, zero sanitizer reports. E3 native children 11/11 and Python orchestration 3/3; selected-timing analyzer passed; matrix evidence manifest verified. |
| Installed consumers and profile SDK | GCC Debug/Release and Clang Debug MEL-only Image/Stack/task consumers and standalone captures passed. Sandboxed standalone profile build against the relocated SDK-free install passed. |
| Package isolation and relocated native installation | Four common-package isolation checks passed. Relocated native Release install passed independent module build/admission, deployment agreement checks and controlled timestamp rejection. |
| Documentation and integrity | Doxygen 1.14.0 verified 1,202 HTML pages and 125 source browsers, with the existing GenTL warning only. Verified 120 pinned upstream files, two pinned JSON files and the proprietary-content and whitespace checks. Traceability checked all 125 declarations against independent upstream checkouts (13 negative controls); completeness rejected 11 controls, and the evidence index verified 112 entries (five controls). |

The retained inventories match the JUnit results for all ten CTest lanes:
every registered test ran and passed. The instrumented lane uses the existing
matrix runner, not CTest. All 22 final gate exits are zero, and every gate's
before/after source identity matches the qualified clean commit and tree.
Retained evidence includes the per-gate logs and exit codes, CMake caches,
inventories, JUnit XML and matrix manifest in `build/surface-nav/candidate/`.

### Original preflight failure and resume

The first campaign stopped with `AssertionError: aravis_adapter` before matrix
execution. The local inventory preflight incorrectly expected matrix targets to
be marked `DISABLED` in CTest. They are registered and the existing matrix runner
is the supported qualification entry point. The original failure is preserved
in `campaign.log`, `supervisor.exit` and `candidate/inventory-preflight-first/`.
The existing bounded resume reused all 20 completed gates at the same source
identity, corrected only the local inventory check, then passed the matrix and
relocated install. `campaign-preflight-resume.log`, `supervisor-resumed.exit`
and `candidate/terminal.txt` record the successful terminal result. No product
source, test, suppression or timeout was changed in the resume, and no gates
were restarted during delivery review.

## Delivery audit and remaining limits

Refreshed `origin/main` was still the exact starting commit; no merge or rebase
was needed. Delivery adds only this Markdown execution record to the qualified
tree. It changes installed documentation text, not binaries, exported headers,
package rules, test inputs, workflows or dependency pins. The qualified and
delivered Git identities and exact-head hosted snapshot are recorded separately
on the PR. The QA-LIFETIME tests and evidence remain unchanged.

Functional completeness is **40/94 (42.6%)**, up from 39/94 (41.5%); surface
completeness is **66/94 (70.2%)**, up from 65/94 (69.1%). Only
`ImageChannel.cb-NavigationReportResp` moves from `PARTIAL` to
`IMPLEMENTED_GENERIC`; `ImageChannel.NavigationReport` remains `PARTIAL`.
Neither local receipt nor legacy sink acceptance establishes physical detector
processing or frame-associated navigation. Cognex remains
`TIMESTAMP_PROVENANCE_BLOCKED`; the Instrumentation blocker is unchanged.