# GIGE-MEL-INTEGRATE-001-R1 — Profile SDK package-isolation correction

## Original failure and corrective design

The original campaign (`build/integrate-001/`) remains
**QUALIFICATION_FAILED**, `TERMINAL_QUALIFICATION_EXIT=1`.
It ran commit `0cc681597df92538ab026ea8253feca6606b293a`, tree
`eba2693b14ab58b7c6a0a47ee7c58855596886c3`, on main
`74da88832c249d5275664def9ebbcfa066cdb1e0` (includes PR #95).
The original four package-isolation failures, install inventories, identities
and passing results are retained separately from `build/integrate-001-r1/`.

The original verifier, extracted from that commit, reproduced both
`installed-text` failures on the retained GCC Debug installation. The installed
headers in each of the four failing prefixes compare byte-for-byte with the
candidate. The full case-insensitive `aravis` inventory is:

| Installed header | Line | Reference and meaning |
| --- | ---: | --- |
| `include/gige_mel/profile/profile_module.hpp` | 16 | `inline constexpr std::uint32_t aravis = 1;` — SDK-independent module selection bit. |
| `include/gige_mel/profile/profile_module.hpp` | 29 | `std::uint32_t compatible_backends;  ///< Nonzero subset of aravis and pleora bits; explicit promises only.` — descriptor compatibility explanation. |
| `include/gige_mel/profile/mono_free_running.hpp` | 22 | `inline constexpr std::string_view profile_name = "aravis-mono8-free-running-v1";` — historical diagnostic identifier. |

The old check stopped at the first match in each file, so it did not report
line 29. None of these matches is an SDK dependency. The correction consumes
each exact approved line at most once, only in its canonical regular header
after the normal file validation. It checks all other matches, even on the
same line or after permitted metadata. No header, package, or class of
comments is exempt. The Aravis/GLib dependency, symbols, cache, artifact,
traversal, binary, symlink and installed-consumer checks are unchanged.

## Corrective qualification

Verifier correction: `d7dfba9bbe1eea79043f72f2c69475eefa73817b`, tree
`458476c04fe9d09d0c3ec5760cb78b4c694cd775`. R1 retained the four original
prefixes, verified their paths against the install logs and the installed
headers and binaries against the qualified source and build outputs, and
recorded file hashes and symlink inventories before and after verification.
No installation was recreated. Each verifier run used a fresh consumer build
directory outside the original evidence directory.

| Gate | Original exit | R1 exit |
| --- | ---: | ---: |
| `isolation-dev` | 1 | 0 |
| `isolation-stock-dev` | 1 | 0 |
| `isolation-stock-release` | 1 | 0 |
| `isolation-stock-clang` | 1 | 0 |
| Shared verifier on the retained relocated SDK-free authoring prefix | Not run | 0 |

Each pass scanned 140 non-documentation text files and three binaries, counted
exactly three permitted metadata matches, verified provider dependencies and
the provisioned Aravis adapter test separately, and configured, built and ran
the common installed consumer without pkg-config search overrides.

All 37 verifier tests passed (29 preserved, eight added), both directly and as
the `package_isolation_verifier` CTest in each of the ten retained build lanes.
New controls cover exact metadata, placement and context, changed and repeated
declarations, symlinks, SDK includes and multiple later forbidden matches,
CMake discovery/link references and recorded SDK discovery. Documentation and
integrity gates passed, including pinned upstream and JSON, publication,
traceability and MEL completeness checks.

The relocated SDK-free prefix still imports a PIC static archive with no
transitive link requirements or options. The compiler used the installed
headers, and the retained module's link command names only the support archive
as a project library. The module has only system runtime ELF dependencies;
its CMake cache has no native SDK or provider discovery entries. Reinspection
matched the archived standalone module and independently generated identity
hashes. The SDK-free provider still has no Aravis/GLib or Pleora dependency.

## Integrated qualification ledger

Git comparison found only the verifier, its tests, and documentation changed
from the original candidate. Build definitions and runtime/qualification code,
fixtures, installed SPI and identity generation, Cognex, examples, dependency
pins and completeness inputs are unchanged. The shared verifier is invoked by
the four installation checks and the hosted isolation step; its tests are in
the ten CTest suites. The affected CTest was rerun in every lane above. Neither
relocated harness mode nor the instrumented matrix invokes this verifier;
the native harness does its own installation and loader isolation checks.
R1 verified the original evidence hashes and the relocated native provider,
external module and generated identity against the original logged hashes.

| Original qualification gates | Retained result / R1 treatment |
| --- | --- |
| `dev`, `release`, `clang`, `asan`, `tsan` | 85/85 each; original executable cases retained, verifier case replaced by R1. |
| `stock-dev`, `stock-release`, `stock-clang`, `stock-asan` | 100/100 each; original executable cases retained, verifier case replaced by R1. |
| `stock-tsan` | Hosted-equivalent 96/96; original executable cases retained, verifier case replaced by R1. |
| `installed-dev`, `installed-release`, `installed-clang` | All passed; separate installed consumers and examples retained. |
| `relocated-native`, `relocated-sdk-free` | Both passed; unchanged harness inputs and retained artifact identities. The separate shared-verifier check of the SDK-free prefix also passed in R1. |
| `instrumented` | Unsuppressed Aravis/GLib TSan 15/15, zero sanitizer reports, 11 native children and verified 149-file evidence manifest; retained. |
| `integrity`, `documentation` | Passed originally and in R1. |
| Four `isolation-*` gates | Original failures preserved; the four R1 replacements above passed. |

**Integrated verdict: PASS.** This combines original unaffected passes with
the R1 replacement checks; it does not change the original failed terminal
result. See the [main validation record](GIGE-MEL-INTEGRATE-001-validation.md)
for the installed factory witness and its limits.