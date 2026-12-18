# GIGE-MEL-SURFACE-001 — Validation

## Baseline and scope

Refreshed `origin/main`: commit `6ac2da9a96395200edb43ac83327c8e592ff9a00`,
tree `91d4addf78baf9887f6ca412cba6858f1b33f029`. This includes PR #91.
All changes belong to the independent SURFACE-001 worktree. The pinned files
and manifest, compiled production source, native adapters, public headers,
deployment code/schema, runtime tests and existing sanitizer/build workflow
configuration are unchanged by this task. The delivery commit/tree and hosted
check snapshot are recorded in the PR handoff rather than self-referenced here.

## Executed checks

| Check | Result |
| --- | --- |
| Independent upstream clones checked out at the exact IR/Common pins | Tree identities/path counts (106/37), locked blobs and exact declarations/annotations verified by the traceability checker. Full candidate scan reconciled with the lock; nonvirtual loader members, aliases, supporting types and inheritance were reviewed separately. |
| `check_mel_completeness.py --self-test --upstream-checkouts IR COMMON` | 125 dispositions; dashboard reproduced; 11 negative controls rejected, including omitted required factory/Track operation, wrong scope/status/boundary/task, missing tracked source and stale summary. |
| `check_mel_traceability.py --self-test --upstream-checkouts IR COMMON` | 125 declarations reconciled; 13 original negative controls rejected. |
| Joined JSON output and checked-in inventory JSON | Joined JSON parsed and all 125 operation/seam rows found; completeness dashboard matches the generator. Pinned dependency check verified two nlohmann/json files. |
| `check_qualification_evidence.py --self-test` | 106 existing evidence records validated; five negative controls rejected. |
| `vendor_upstream.py --verify` | 120 pinned files verified offline. |
| SDK-free `docs` target (Doxygen 1.14.0, Graphviz) | 55 authored guides/pages in navigation; 1201 HTML pages and 124 source browsers validated. One existing GenTL parser warning, as in the [warning baseline](../documentation-warnings.md); no new warning. |
| Proprietary-content guard and focused guard tests; `git diff --check` | Guard tests and whitespace check passed; no added proprietary, binary or generated site content. |

Reproduce from the feature checkout (project-relative script paths below;
`IR` and `COMMON` are absolute paths to the exact Git checkouts):

```sh
python3 -B scripts/check_mel_completeness.py --self-test --upstream-checkouts "$IR" "$COMMON"
python3 -B scripts/check_mel_completeness.py --json | python3 -m json.tool > /tmp/gige-mel-completeness.json
python3 -B scripts/check_mel_traceability.py --self-test --upstream-checkouts "$IR" "$COMMON"
python3 -B scripts/check_qualification_evidence.py --self-test
python3 -B scripts/vendor_upstream.py --verify
python3 -B scripts/verify_json.py
python3 -B scripts/check_proprietary.py --history origin/main
python3 -B tests/proprietary_guard_tests.py
git diff --check origin/main...HEAD
```

For the site, use the pinned tools and the [README documentation target](../../README.md#build-the-documentation).
The [dashboard](../mel-completeness.md) is the single checked-in numerical
summary; row and evidence definitions are in the
[traceability schema](../traceability/README.md#implementation-completeness-overlay).

No new provider/native CTest, sanitizer or physical acquisition campaign was
started. Historical evidence is cited by assertion and environment, including
the corrected DEPLOY-005 test-time result and the production timestamp blocker;
neither a new runtime execution nor camera qualification is implied.