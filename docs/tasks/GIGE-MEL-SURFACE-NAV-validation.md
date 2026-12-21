# GIGE-MEL-SURFACE-NAV — Validation

## Source and fixture scope

Starting main: commit `eb6824f1e19d9e54c2b248450488da1338941f05`, tree
`dd27094b55e3203402e90894f44468e01457428f` (includes QA-LIFETIME PR #100).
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
not associated with fixed Image products`. The original compiler diagnostics
from the initial fixture attempts (non-const `ErrorOr::get()` and an attempt
to access a private recording member) are retained separately and do not count
as regression detection. Local logs are under `build/surface-nav/`.

## Qualification status

Full acceptance results and tested/delivered identities are recorded only after
the corresponding gates run. SDK and sanitizer fixture qualification is not
physical-source qualification. Cognex remains `TIMESTAMP_PROVENANCE_BLOCKED`;
no Instrumentation blocker has changed.