# GIGE-MEL-SURFACE-MISSION — Validation

## Source and scope

Baseline is PR #101 merge `f647d1839d81e1bcddbc4a0b17ea3b35cc4c3dde`, tree
`6e44b507786aae8000b0becd163fa1c5378f4e5b`. The dedicated feature worktree
preserves prior experiments and evidence. See the [pinned audit](GIGE-MEL-SURFACE-MISSION-design.md)
for the independently verified Common/IR revisions and the Path C decision.
No physical camera is contacted. The only production-code delta is the
Stack LOS3D registration guard; no public header, pin, adapter, profile
identity input, acquisition logic or workflow changes.

## Focused regressions

* `provider_mission_admission`: legacy absence with and without a disabled
  Stack companion, and fixed three-product/two-receiver Image topology with
  a disabled Stack descriptor. Neither mission type nor metadata leaks into
  discovery or the attached channels. Missing, fabricated, cross-family and
  foreign candidates return a null channel and retain no listener. Recorded
  source calls, starts and writes stay unchanged. A second Image frame reaches
  a second buffer on the original receiver; the first retained delivery still
  requires exactly one release. Image, C2, Health and Scheduling can still
  answer a communications request.
* `provider_stack_metadata_boundary`: positive Stack attachment, foreign
  identity rejection (same family UUID, different Control label), no LOS3D
  advertisement, no retained callable, and same- and cross-Control reentry
  rejection. Verify stale handle, replacement and unavailable Control results.
* `provider_stacked_image` and `provider_stack_admission`: retain the existing
  descriptor, payload and buffer tests. The terminal failure fence now uses a
  correctly registered Image destination. A retired Stack source and old
  handle are exercised against a live replacement before explicit release.
  Existing QA-LIFETIME, non-frame buffer and Scheduling tests are unchanged.

## Before-and-after and controls

In a disposable copy of the baseline with only the new mission test and its
CTest registration, GCC Debug compiled the tests. Mission admission passed;
Stack LOS3D failed on `(reentry == std::array{Return::Fail, Return::Fail})`
(CTest exit 8). The unguarded override returned `NotSupported` on both reentry
calls. With the guard, both focused regressions passed (CTest exit 0).
`baseline.log`, `baseline.xml`, `baseline.exit`, `focused-dev.log`,
`focused-dev.xml` and `focused-dev.exit` retain those observations under
`build/surface-mission/`.

## Definitive qualification

The production change requires the full local campaign, not an affected-input
waiver. Run against a clean committed candidate, with post-gate source identity
checks, fresh directories, explicit inventories before tests and SDK lanes
restricted to loopback. The terminal record and per-gate configuration,
inventory, logs and exit codes live under `build/surface-mission/`. Local
qualification results are separate from exact-delivered-HEAD hosted checks.

## Completeness and limitations

No measured completion delta: 94 applicable, 32 generic, 8 delegated, 18
partial, 26 stubbed, 10 unimplemented. Functional 40/94 (42.6%); surface
66/94 (70.2%). Track remains unavailable; the Stack LOS3D endpoint remains an
unadvertised unsupported stub. Positive Stack data is fixture evidence, not
physical TSI qualification. No Track source SPI or synthetic Track report is
introduced. Cognex `TIMESTAMP_PROVENANCE_BLOCKED` and Instrumentation
`BLOCKED_PENDING_UPSTREAM_SEMANTICS` remain unchanged.
