# GIGE-MEL-DEPLOY-005-R1 validation

[Design](GIGE-MEL-DEPLOY-005-R1-design.md) · [Original failed campaign](GIGE-MEL-DEPLOY-005-validation.md)

**Disposition: READY_FOR_INDEPENDENT_REVIEW.** All required local R1 gates
passed. The original DEPLOY-005 campaign remains `QUALIFICATION_FAILED`.

## Source and evidence boundaries

Diagnosis started at PR #91 HEAD `120d6f7270a9307af1055716d528ac35d6141101`,
tree `8defb0e43a2705b48400604819e55d6a1eb680f2`. The original qualification
implementation candidate was `fafa0171957e0f90c9da19e5fb2c3facf5f35133`,
tree `39a9fd7e6d9d54f63d6a8e920d36431fa431630d`. Refreshed main was
`7fb71608f171dbaf250df2318bb0a1d5c964c74b`, tree
`432865bd54af03c5c89d224c748f6fb5a7013053`. All original evidence remains under
`build/deploy-005/acceptance/`. New diagnostics and corrected-source runs are
kept separately under `build/deploy-005-r1/`.

The initial exact-HEAD hosted snapshot is in `hosted-original/pr.json`.
The documentation build had passed; provider and instrumented TSan checks
were still in progress. No failed hosted job was present in that snapshot.
The delivery snapshot for the corrective commit is separate (`hosted-final/`);
hosted checks are not counted as executed local gates.

## Prepared acquisition diagnosis

The original run failed `CHECK(ch)` at line 142 while processing the second,
whole-group prepared-fault case. `provider_multistream_tests` links the
SDK-free test-seams provider; it does not link or load the native provider,
Aravis or the qualification DSO for this case. The test, fixture and relevant
provider source are unchanged from main.

Eighteen unmodified main executions passed; that observation alone does not
explain the failure. The `prepared-pinned-diagnostic-v2.patch` probe changes
only the test in a main worktree. It gates the existing Health subscriber
after it has published the requested unresolved-retirement status. While
that callback pins the old Control, `getControl` returns the same owner.
The probe reports one device open, two starts, two stops, zero receivers and
a null duplicate attachment for product 100, then reproduces `142: ch`.
This demonstrates the failing interleaving without the qualification artifact
or any production/provider changes. The original failure did not contain
that object identity instrumentation. The paired gated diagnostic drains
Health before reacquiring Control and exits 0: the old Control expired, a
fresh product 100 attachment succeeded, and Image enable still failed closed.
The corrected test also requires prior Control expiration before allowing
the original attachment and enable checks.

## Native admission leak diagnosis

The original captured-output failure contained the three expected malformed
configuration diagnostics but no completion line. Under a pseudo-terminal
with leak detection kept enabled and slow malloc unwinding, both the reviewed
binary and an unchanged-main native ASan build emitted the normal admission
completion line and then exited 1 with 1,485 bytes leaked in 33 allocations.
No primary assertion was reported. The full stacks include GObject allocation
from the loopback-interface setter and GLib hash-table/allocation paths from
admitted and rejected camera discovery. Pinned Aravis 0.8.36 creates a GigE
interface singleton in the setter; its finalizer frees the discovery name and
device table. `arv_shutdown` destroys the interface singletons and cleans up
the DOM implementation. The old admission consumer omitted this process-owned
shutdown. The loader then unmapped the SDK before the leak check, obscuring
native stack frames. The patched consumer uses scoped shutdown before unloading.

## Corrected-source qualification

The qualification campaign uses the two existing provider-contract binaries,
the original 95-test native inventory for both Debug and ASan/UBSan, the
15-target instrumented matrix, and relocated production/coexistence isolation.
The build input was the reviewed HEAD plus the two-file test patch, not the
historical implementation tree or a clean checkout of the later delivery
commit. `qualification/test-source.patch` (SHA-256
`e0c43d43ac84123221c4667e51d41084a310bb9b99746784540c8b4d39839750`)
matches the delivered test diff; both test files matched the recorded hashes
before and after the campaign. The remaining delivery changes are documentation.
New first attempts do not replace the original failed attempts. The original
30-attempt delivery stress campaign was not repeated for these test-only changes.

| First corrected attempt | Result | Exit | Retained log |
| --- | --- | --- | --- |
| Focused GCC Debug, stock Aravis 0.8.36 | 3/3, including both original failures and positive/negative qualification delivery | 0 | `debug-focused.log` |
| Focused GCC ASan/UBSan, stock Aravis 0.8.36 | 3/3, leak detection enabled, no reports | 0 | `asan-focused.log` |
| Expanded native GCC Debug | 95/95, including prepared acquisition, admission, and native delivery | 0 | `debug-full.log` |
| Expanded native GCC ASan/UBSan | 95/95, leak detection enabled, no reports | 0 | `asan-full.log` |
| Unsuppressed instrumented Aravis TSan | 15/15, zero sanitizer reports, 11 E3 native children, timing analyzer validated | 0 | `instrumented.log` |
| Relocated native installation and coexistence isolation | Admission passed; all four production cases rejected publication; ELF, build graph, installation, renamed qualification DSO and injected configuration controls passed | 0 | `isolation.log` |
| Exceptional admission teardown diagnostic | Expected consumer exit 1, no completion marker, no sanitizer reports | 0 (diagnostic gate) | `error-path.log` |
| Repository integrity | Scope, MEL traceability, evidence-index controls, pinned MEL/JSON and proprietary content guards passed | 0 | `integrity.log` |

Logs and individual exit files are under `qualification/logs/`. Terminal
verification exited 0 and wrote `qualification/completion`. Reverification
of the TSan evidence accepted all 149 files (142,027,179 bytes) and the PASS
verdict. The matrix `MANIFEST.sha256` digest is
`5adf15bdb7b8936b5d2c21fcb7fd0480b3035fb6ffbf2e37619ede2caa1d8cdf`.

## Teardown and invariants

The prepared test retains the original Image attachment, rejected enable and
retirement-fence assertions. Admission retains its original assertions, profile
unload checks, completion literal, CTest regex and TSan marker checks. In the
normal admission path the cameras and MEL objects leave scope first, then the
guard calls `arv_shutdown()` while both ELF handles are live. Only after they
close does the consumer emit `DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE`.
An exception after the first successful native admission unwinds the same
owners before reaching the handler, as checked by the private ASan/UBSan
diagnostic. It is not a successful admission run.

The original production/qualification isolation remains valid. The relocated
ordinary factory issued zero callbacks in all four timestamp blocker cases,
left caller destination memory untouched and restored fixture state. No
production selector, installable qualification library, or schema change was
introduced. No physical camera was contacted. Test-generated device-domain
integration start is not authoritative detector time; production still lacks
the qualifying integration-start evidence and rejects these Images. There is
no new claim of hardware timing, cadence, strict stopped-only retirement, or
relocated qualification delivery.