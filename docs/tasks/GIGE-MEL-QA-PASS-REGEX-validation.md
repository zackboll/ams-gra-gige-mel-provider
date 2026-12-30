# GIGE-MEL-QA-PASS-REGEX — Validation

**Qualification pending.** This record will be completed from retained
evidence after the focused campaign on the committed candidate. It records no
results yet. The [design](GIGE-MEL-QA-PASS-REGEX-design.md) describes the
inventory, the launcher contract and the matrix adaptation.

## Source identities

| Stage | Commit | Tree |
| --- | --- | --- |
| Refreshed `origin/main` (PR #105 merge) | `c3a6b98bcc96d267c74ea357d3305238ee907607` | `1bcfcad3a212a74c9318b31f8e59b8119bbd8371` |
| Qualification candidate | pending | pending |

## Planned gates

Qualification is focused on the affected inputs. The full 26-gate
SURFACE-OPTIONAL campaign is not repeated.

- **A. Launcher regression** under CMake 3.31.6 (host), 3.24.3 (project
  minimum) and 3.28.3 (hosted CI), plus the original-defect reproduction.
- **B. SDK-free provider tests.** The three affected tests,
  `provider_optional_metadata_lifecycle` and `run_with_marker_contract` under
  GCC Debug, GCC Release, Clang Debug, ASan/UBSan (leaks on) and TSan. Each
  lane includes the effective inventory and baseline comparison.
- **C. Native admission.** `native_deployment_image_agreements` against stock
  Aravis 0.8.36, GCC Debug and ASan/UBSan, with inventory.
- **D. GenTL examples.** Both example tests with the controlled mock producer,
  GCC Debug and ASan/UBSan, with inventory.
- **E. Instrumented matrix.** Affected-input audit, then the 15-target matrix
  (the registration check is affected) and independent evidence verification.
- **F. Integrity and documentation checks.** Dependency pins, whitespace,
  proprietary content, traceability, completeness, evidence index,
  documentation build and rendered links.
