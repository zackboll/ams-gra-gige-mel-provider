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