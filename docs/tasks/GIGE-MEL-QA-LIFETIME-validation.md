# GIGE-MEL-QA-LIFETIME — Validation

**Local qualification: `QUALIFICATION_PASSED`.** No production defect was
established. Only tests and evidence records changed. The [design](GIGE-MEL-QA-LIFETIME-design.md)
describes the owner boundaries and previously covered cases.

## Source identities

| Stage | Commit | Tree |
| --- | --- | --- |
| Refreshed `origin/main` (includes PR #99) | `6a4d402d2a27bdb2c0d042b655f7627d4a2ee337` | `5491236ae9bf68d4c4addadf8b00e6646b9f339b` |
| Executable qualification candidate | `b031298aa6d0b31070af6e237c9e5e1b48fc7fcd` | `9c61edb4263a56abf1fa86fe9fecf7d88653ca2a` |

Delivery adds only the evidence, backlog and validation record update to the
qualified candidate. The exact delivered commit and tree are in the PR body
and the retained `delivery.source` ledger; embedding a commit's own hash in
its contents would change that hash. The docs and affected-input checks run
again on the delivered commit. Hosted status is separate from local results.

## Ownership, capacity and flags

- Manager-first preserves the active Stack source, Control and original Buffer
  registration. Control-first retires an active source and makes old channel
  calls fail even with a replacement Control. The fixture observes one effective
  source destruction, then one explicit device close, device destruction and
  backend destruction at final runtime release. No late frame/echo callback,
  new source open or device apply follows retired-handle attempts.
- The wrapper is retained by registration and delivery. The caller allocation
  is retained by the caller alone, remains valid after wrapper destruction and
  is deleted once by the consumer deleter. Detach and failed unregister do not
  release a delivery; explicit release succeeds once. The provider does not
  support a service-owned destination allocation; null init rejects that form.
- A 23-byte destination cannot register for the 24-byte Stack. Both 24-byte
  exact fit and 28-byte capacity deliver exactly 24 bytes and preserve guard
  bytes. Exact address, signed context and capacity survive delivery and release.
  Invalid init leaves prior state intact. Image/Stack isolation also checks the
  existing 3072-byte destinations without narrowing their other assertions.
- `Host` followed by distinct `RDMA` is preserved as a two-element collection
  with no order assumption. Duplicate append is locally idempotent. Mixed flags
  remain unsupported for registration and bound or held mutation is ignored.

## Focused qualification

Executed 2026-12-20 local time on Debian 13 x86-64. Four lanes each configured
83 CTests and selected exactly seven: `provider_contract`,
`provider_non_frame_buffers`, `provider_frame_buffer_isolation`,
`provider_stacked_image`, `provider_configuration_response`,
`provider_stack_admission`, `provider_backend_portability`. Verified the SDK
options were off. The ASan/UBSan and TSan presets and CI sanitizer options were
used unchanged, including leak detection; no suppressions were applied.

| Gate | Observed result |
| --- | --- |
| SDK-free GCC 14.2 Debug | 7/7 passed |
| SDK-free Clang 19.1.7 Debug | 7/7 passed |
| SDK-free GCC ASan/UBSan | 7/7 passed; no reports |
| SDK-free GCC TSan | 7/7 passed; no reports |
| Traceability and completeness | 125 pinned declarations checked against independent IR/Common checkouts; 13 traceability and 11 completeness validator controls rejected |
| Evidence and integrity | Candidate: 109 evidence entries and 5 validator controls; 120 upstream files and two JSON files verified; affected-input, proprietary-content and whitespace gates passed |
| Documentation | Doxygen 1.14.0 validated the SDK-free site (56 authored guides, 1,202 HTML pages, 125 source browsers); existing GenTL warning only |

Neither the full historical native Aravis acceptance/relocation campaigns nor
physical operation was rerun. The qualified code has no production or build
input changes; this does not establish native hardware or production-time MEL
delivery.

### Negative controls

The same candidate tests were compiled in a disposable detached worktree with
one mutation at a time. Each executable returned 1 at the intended assertion;
each observation gate returned 0. The mutations were restored and the worktree
removed; nothing was committed from it.

| Disposable mutation | Expected failure observed |
| --- | --- |
| Close twice in final runtime destruction | `isolation`: event count (`recording.device_event_count == expected.size()`) |
| Report 25 for an initialized extent of 24 | `matrix`: exact capacity (`buffer->getSize() == static_cast<std::int64_t>(capacity)`) |
| Clear prior flags before appending RDMA | `matrix`: distinct collection (`std::is_permutation(distinct.begin(), ...)`) |

### Retained evidence and first attempts

The local evidence root is `build/qa-lifetime/qualification/` in the feature
worktree: `source`, `status`, lane configure/build/inventory/test `.log` and
`.exit` pairs, CTest `LastTest.log` files, and `negative-*.patch`, `.assertion`
and `.observed-exit` records. The 31 final candidate gate records are zero.
Delivery results use the `delivery-*` prefixes and `delivery.status`.

The initial GCC preflight failed to compile because a test used the wrong pinned
setter name; the corrected preflight passed both cases. Both runs are kept in
`build/qa-lifetime/preflight/`. The first campaign inventory check rejected
offline Aravis tooling tests by name even though the backend was disabled; see
`first-inventory-attempt/`. The resume checks CMake's actual backend switches
and all seven selected tests. The local runner was edited before the first run
fully exited, which caused a shell parse error and a redundant detached-worktree
restore to hit a Git lock on resume. The original `campaign.log` and
`campaign-resume.log` are retained under `build/qa-lifetime/`. Reconciliation
reused the completed successful gates, with no repeated CTests or mutations.
No product assertion failure or sanitizer report was observed in the corrected
candidate outside the three intended controls.

## Completeness before and after

Applicable operations **94 → 94**: generic **31 → 31**, delegated **8 → 8**,
partial **19 → 19**, stubbed **26 → 26**, missing **10 → 10**. Exclusions remain
24 operations and 7 type seams. Functional **39/94 (41.5%) → 39/94 (41.5%)**;
surface **65/94 (69.1%) → 65/94 (69.1%)**. No declaration pin changed.

`API_Manager.destroy` and `Buffer.destroy` move from indirect to direct evidence
(SDK-free direct rows **79 → 81**). `Control.destroy`, `Control.init`,
`Buffer.getSize` and `Buffer.addFlag` gain targeted evidence without changing
their implementation classifications. The two inherited Channel buffer rows
remain partial. Track, Instrumentation and REF-TIME decisions are unchanged.