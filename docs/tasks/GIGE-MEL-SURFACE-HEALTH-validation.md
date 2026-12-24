# GIGE-MEL-SURFACE-HEALTH — Validation

**Scope:** [Path B](GIGE-MEL-SURFACE-HEALTH-design.md). No physical camera,
hardware BIT execution, diagnostic source or public SPI change. Native gates
use SDK fixtures and loopback only; the Aravis Fake readiness correction from
PR #102 remains intact.

## Deterministic before and after

Baseline production is PR #102 merge `3703419ce265b40018ec0b6b7850660498be12b1`,
tree `60253b87ae0ebd76f8329ee618b64e338e07185c`. The new assertions first ran
against those production bytes, then against the correction. Retained baseline
logs and first-attempt exit codes are in `build/surface-health/baseline/`.

| Contract | Baseline result | Corrected assertion |
| --- | --- | --- |
| Unsupported registration | `lifecycle-final.log`, exit 1: callback reentry observes `NotSupported` where `Fail` is required | Empty/nonempty registration on live enabled/disabled, same/cross-Control reentry, retired/replacement handles; no retention, call or backend operations. Existing discovery test checks exact capability set. |
| Expired Control before Health detach | `retiring-final.log`, exit 1: accepted lifecycle context for capability rejection after Control expiry | Block Image destruction after stop under the operation lock. Before Health detach, both callable forms for all four types return `Fail`; teardown can then resume. |
| Timing apply or readback | `timing-final.log`, exit 1: old Status still `Standby` paired with `applying` Detailed | Single-worker batches at two barriers: old in-flight batch stays old, a fresh `applying` batch is Status `Unknown` with transaction description and CSCI `Unknown`/`Available`. No current or historical timing fields until readback settles. |

First test-development attempts are retained: one compile failure (observer
map API conversion), one overwritten-in-logic callback assertion reported at
its enclosing completion check, and one teardown fixture timeout (scripted
receiver needed explicit wake after cancellation). The corrected fixtures
reproduce both production defects with no timeout. The first corrected focused
run also detected obsolete precedence expectations in the existing required
metadata tests (reentry, then the post-Control replacement handle); see
`focused/run.log` and `focused/recheck.log` (both CTest exit 8). Those expectations now
distinguish usable and lifecycle-invalid contexts, without removing the prior
non-retention and no-publication assertions.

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

Candidate identity, exact CTest inventories and effective configuration, tool and
dependency identities, per-gate logs/exit statuses, JUnit results and integrated
ledger are retained in `build/surface-health/candidate/`. Use `supervisor.pid`
and `terminal.txt` in that directory to resume supervision without relaunching.
The terminal `TERMINAL_QUALIFICATION_EXIT` and required-gate ledger determine
delivery readiness; an absent result or unexplained failure is not a pass.

Completeness remains 40/94 functional and 66/94 surface, with 9 Health rows
(1 generic, 4 partial, 4 stubbed). No upgrades, pins, or qualification scope
changes are inferred from these fixtures.