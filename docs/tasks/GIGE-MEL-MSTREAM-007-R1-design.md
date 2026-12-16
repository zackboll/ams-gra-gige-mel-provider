# GIGE-MEL-MSTREAM-007-R1 — Timing recovery and native authority

PR #87, branch `feature/gige-mel-mstream-007-configuration`, was reviewed at
`10d7201878e8c958e7362c9a07c03f1ad7222a5f`, tree
`c8ed147d936b6c4b6a222d9d9918d02dfadfef82`. Local HEAD, remote branch and PR
head matched. Fetched `origin/main` and merge base both remained
`a813a1e8a4ca5432a483d3fa646b03e31d295b40`, tree
`5a550ec39a3916dd5a38ca0cd2746005d27cc030` (PR #86); no dependency reconciliation
was needed. Existing worktrees and qualification evidence were left in place.

## Before implementation: independent reproduction

The new test-only probes ran with production sources unchanged from the
reviewed tree. Raw logs and the test-only patch are retained locally under
`build/mstream-007-r1/`. All three focused invocations exited 1 as expected.

| Finding | Reviewed behavior observed | Required behavior |
| --- | --- | --- |
| P2-1: rejected recovery restores permission | Missing readback rejected and initially blocked acquisition. First/later setter failure, valid quantization and an apply exception each rejected the next command but reported `valid=true`, `current` and allowed Image enable. | Valid observations may be retained, but only successful exact recovery authorizes acquisition again. |
| P2-2: invalid writable values block native repair | 25 Hz / 5,000 ns quantized to native zero exposure; post-apply readback was invalid. The 50 Hz / 1 ms repair was rejected with 0 setter attempts and 0 wire writes, leaving exposure at zero. | Trust fresh feature metadata/access, not the invalid current snapshot. If the policy can order a repair, execute it while stopped and read back. |
| P2-3: invalid observations accepted | Typed service: 50 Hz / 30 ms, 201 Hz (max 200), exposure below minimum, incompatible rate/exposure units, inverted/nonfinite limits, invalid increment and off-grid readings were all accepted. A successful write storing 30 ms was accepted too. NaN, fractional Hz/ns and overflow were already rejected; a valid quantized 995 µs observation was accepted. The typed path could repair zero before R1, isolating the native adapter's unconditional baseline as P2-2's extra blocker. | Validate units, native constraints and relationship for every authoritative observation. Keep valid quantized values without reporting them as the request. |
| P3-1: late authority check | For a fixed-rate prepared device after invalidation, the unresolved status rejected ConfigSet, but only after 1 baseline read and 2 modeled select/restore operations; no apply, write or start. | Query the I/O-free retirement status before any baseline I/O. Unresolved or throwing status means zero native work and no generation change. |

## Provider state and ordering

Keep the manager's `configuration_valid` as the acquisition authorization
latch, not as a synonym for “a valid snapshot exists.” That bit already gates
Image/Stack/task admission and persists across Control replacement. The last
complete valid observation is separate and can be historical. With no other
fence or owner, the transitions for a dispatched apply are:

| Before | Apply and readback | After |
| --- | --- | --- |
| Authorized | Complete valid actual; apply may fail or disagree | Authorized with observed actual; only apply success plus exact match is Accepted |
| Either | No valid complete readback | Recovery required; previous complete observation is historical |
| Recovery required | Complete valid actual, but apply failed/threw or disagreed | Recovery still required; newest complete observation is historical |
| Recovery required | Apply succeeded and exact complete valid readback | Authorized with observed actual |

Every dispatched attempt advances configuration generation exactly once;
schema/authority/fixed-baseline refusals do not. Preserve the primary failure
and append readback failure. Serialize through `operations`; keep I/O outside
state/routing/callback locks. Publish authorization, snapshot, generation and
completion together. Health suppresses all values during apply and reports a
timing recovery-required flag; disallowed current values use historical keys.
Run tokens and native retirement/command/control-loss fences remain independent.

Check adapter retirement status after no-I/O admission and before any fixed
baseline access. When recovering with a fixed field, require fresh valid
baseline data rather than borrowing historical or requested values. A policy
without trustworthy facts for its fixed fields must refuse; the current
interface exposes a complete baseline, not a partial fixed-field probe.

## Native recovery and verification boundary

Aravis requires a complete valid pre-write baseline only when protecting fixed
fields. For writable controls, validate request identities and sharing, then
delegate repair sequencing to the selected policy. Control loss/closure,
uncertain commands and setup/selector fences prevent unsafe access. Readback
after a dispatched apply still runs when safe. Do not add acquisition
operations, automatic rollback, destination changes or unrelated setters.

The device-wide fixture knows Hz and microseconds, checks finite ordered
limits and usable positive increments, and checks membership of both request
and actual values in the native range/grid. Reuse checked integral Hz/ns
conversions. Its exposure may not exceed one rate period. For a repair, pick
an order that leaves a valid intermediate pair with the untouched field;
if neither order is justified, refuse. Recheck connection and fresh native
access/metadata before each setter, including the untouched field needed for
the intermediate relationship. No universal rate/exposure relationship or
write order is introduced for other profiles.

Timing readback validates **timing**, not all immutable layout properties.
Aravis verifies layout at discovery and again before receiver setup and
publication; each frame still must match its frozen descriptor. Native tests
will change fixture geometry between configuration and start and prove the
changed layout never reaches a new run or callback. Device-wide timing apply
and readback still make no selector writes. The fixture's packet pacing stays
fixed at 20 ms; configured rate and frozen timing are not measured cadence.