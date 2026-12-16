# GIGE-MEL-MSTREAM-007-R1 — Validation

See the [R1 design and reviewed-tree identities](GIGE-MEL-MSTREAM-007-R1-design.md).
Only test sources and test registrations differed for the reviewed-source
reproduction. Raw logs and the test-only patch are retained in the ignored
`build/mstream-007-r1/` directory; no SDK artifacts or captures are published.

## Before and after

| Finding | Reviewed implementation | Corrected focused probe |
| --- | --- | --- |
| P2-1 | After invalidation, first/later setter failure, valid quantization and apply exception all returned Rejected but reported `current` and enabled Image. | All keep `configuration_valid=false`, historical values and blocked acquisition. A repeated invalid readback keeps the fence; exact recovery restores permission without manager replacement. The test includes Control replacement, Stack/task exclusion, generation and 3 ms integration after restart. |
| P2-2 | A 25 Hz / 5,000 ns request stored 0 ns; the 50 Hz / 1 ms correction attempted 0 setters and made 0 wire writes. | Two setters and two writes, exposure first then rate, both while idle. Actual readback is 50 Hz / 1 ms. No additional receiver, destination, selector or acquisition command. Typed service exercises zero repair in the same order. |
| P2-3 | Typed policy accepted out-of-range observations, contradictory units/limits/increments and exposure beyond the period, including after a successful write. | Those observations are rejected; nonfinite, fractional and unrepresentable observations remain rejected. Valid 995 µs quantization remains observable. Native admission refuses 201 Hz above the 200 Hz limit, and native preflight refuses 30 ms at 50 Hz before receiver creation. |
| P3-1 | Unresolved fixed-rate prepared device returned `InvalidState` after 1 baseline read and 2 modeled selection operations. | Both unresolved and throwing status return `InvalidState` with 0 reads, selections, applies, writes and acquisition attempts; generation unchanged. Unavailable fixed baseline with intact authority also refuses without setters. |

The native test also changes Width while stopped, verifies preflight rejects
before receiver creation, Start or publication, restores Width, and checks
the next frame header. Actual native IDs, representations, layout and payload
remain governed by the fixed plan. The fixture's 20 ms pacing is unchanged and
is neither measured nor inferred from register-rate readback.

## Committed-source qualification

Corrected and tested commit `ddaf3e2a312283da93eb9418ee02b9fa1b5f9291`, tree
`6a2e5ee0e889c72ad6895bdc494b9652afe62872`, clean tracked checkout. This
qualification-record update changes documentation only; the PR records the
final pushed identity. Debian 13 x86-64, GCC 14.2.0, Clang 19.1.7, CMake 3.31.6.

| Lane | Executed result |
| --- | --- |
| SDK-free GCC Debug | 76/76 |
| SDK-free GCC Release | 76/76 |
| SDK-free Clang Debug | 76/76 |
| SDK-free GCC ASan/UBSan | 76/76, zero sanitizer reports |
| SDK-free GCC TSan | 76/76, zero sanitizer reports |
| Stock Aravis 0.8.36 Debug | 89/89 |
| Focused controlled Aravis `native-timing` | Passed, including zero-exposure repair and rejected layout drift |
| Unsuppressed Aravis/GLib instrumented TSan matrix | 13/13, zero sanitizer reports; all four auxiliary markers observed |
| Instrumented runner, cleanup and supervision guards | 153 unittest tests passed |
| Release relocated native install and external consumers | Passed, including common package isolation, matched profile selection and intentional missing-runtime rejection |
| Profile module identity and closure | Host and independently built headers match in all CTest lanes and the relocation lane; closure and loader tests passed |
| Documentation | Doxygen 1.14.0 passed, with only the existing GenTL `with_registers` warning |
| Integrity and source boundaries | Traceability (125 upstream declarations), qualification evidence (90 entries, five negative controls), upstream (120 pinned files), JSON (two pinned files), proprietary content/history and whitespace checks passed |

CTest inventory comparison against the reviewed source: 75 → 76 SDK-free,
88 → 89 stock Aravis, exactly one registration added (`profile_image_timing_authority`),
none removed. `provider_multi_image_timing` now executes 13 instead of seven
scenarios, and existing Aravis auxiliary coverage has a new required marker.
The 13-target matrix is unchanged in size, with no new suppressions, settings
relaxations or retries. The SDK-free lanes used the `dev`, `release`, `asan`
and `tsan` presets (Clang uses `dev` with the Clang compiler), plus `ctest
--test-dir … --output-on-failure`. Fixed-port network tests used the existing
CTest resource lock; stock and instrumented suites and focused native runs did
not overlap. The Aravis hardware option was off. No physical camera was contacted.

Matched interface closure:
`c6a1959505536439ba6657e15b42bf088e7df63486d5a70a21f9461fe206ccc7`.
The matrix used the verified GCC 14.2 prefix (Aravis 0.8.36, GLib 2.84.4),
retained 11 E3 native child records, validated selected timing analysis and
completed cleanup. The originally required prepared, strict finalizer and timing
markers were preserved; the additional recovery marker was required and observed.
The independent manifest verifier confirmed 137 files (134,327,408 bytes);
`MANIFEST.sha256` digest:
`c24f28b186c5619537bce50a2d5d89bd029b9c34d6eb5f05efa3ee379b8eb1de`.

### Development failures and disposition

- The first test-only probe build used a const MEL `ErrorOr` with its mutable
  accessor; the fixture variable was corrected before the reviewed-source runs.
- All three reviewed-source probes exited 1 as intended. The repeated-invalid
  branch also lacked the new Health key on the reviewed source. The corrected
  provider and native probes passed; the first corrected typed probe injected
  invalid timing at the first setter, and the fresh intermediate check properly
  refused the second setter. The final probe instead injects at the last setter
  to test successful apply followed by invalid authoritative readback.
- No committed-source qualification lane failed. The stock loopback advisory
  about a limited host GVSP receive buffer did not fail fixture delivery.

Only the controlled fixture's device-wide semantics are native-qualified.
Fixed-field repair still requires a complete trustworthy native baseline;
repairs without a safe order are refused. No live configuration, layout change,
physical-detector/Pleora timing, production timestamps, measured frame cadence,
or strict stopped-only Aravis retirement is qualified. Matched modules must be
rebuilt. Hosted checks and independent re-review are tracked separately on PR #87.