# GIGE-MEL-DEPLOY-001 — Validation

## Source and environment

- Starting `origin/main`: `67cfb6225d6fec6ab231236d82ca7d94ee6c202b`, tree
  `67c0b0fa08f0b5be938f43f2887dc3ed66a4a1e7` (includes PR #82).
- Tested implementation: `d183078e9f96d7e4b7d50971b6f47332669f7344`, tree
  `8d8a46270b2ffad05afbbd43f898cc15449a2e44`. The subsequent evidence commit is
  documentation only; see the PR for final HEAD and hosted status.
- Executed 2026-12-13 on Debian 13 x86-64, Linux 6.12.121, GCC 14.2.0 and
  Clang 19.1.7. No physical camera was contacted.

## Local regression matrix

| Lane | Result |
| --- | --- |
| SDK-free GCC Debug and Release | 72/72 CTests each |
| SDK-free Clang Debug | 72/72 CTests |
| SDK-free GCC ASan/UBSan | 74/74 CTests, leak detection and halt-on-error enabled |
| SDK-free GCC TSan | 74/74 CTests in the serial run, halt-on-error, no SDK suppressions |
| Aravis/Pleora GCC Debug with opt-in native DSO | 96/96 CTests, including existing controlled Fake, loopback and SDK-memory fixtures |
| Aravis-only GCC Debug with opt-in native DSO | 3/3 focused tests: both named loaders and `builtin_selection_contract`; Pleora unavailable |

The sanitizer lanes included the existing optional control-authority tests. An
initial parallel TSan run had an assertion failure in the unchanged
`gvcp_single_owner` loopback test, not a sanitizer report. A focused serial
recheck and the full serial suite passed. The full suites exercised the final
functional tests; after the last symbol-visibility and example-only refinements,
the SDK-free lanes reran `deployment_contract`, `native_loader_named`, and
`native_loader` against the relinked library. The combined native build reran
those tests plus `native_loader_named_sdk`, `selection_contract`, and
`builtin_selection_contract` against the relinked artifacts.

## Factory and lifecycle evidence

- `deployment_contract` rejects invalid file sources and malformed snapshots
  (including duplicate decoded members, bad non-selected rows, bounds, and
  reserved-name override). The recording backend receives the exact device ID
  only at init; failed init does not cause enumeration, fallback or leaked
  backend ownership. Two same-name managers have separate counters and ROI
  readback. A mixed Float32 fixture is rejected at init without an agreement.
- `native_loader_named` resolves all three exact upstream symbols from the
  selected DSO. It exercises concurrent same-name creation, distinct Control
  and Buffer affinity, foreign-manager rejection, file replacement before init,
  and failed init of a newly bound missing device. It opens two configured
  synthetic sessions, verifies independent registered storage and virtual
  optics in callbacks, checks each Mono8 pixel and explicit release, then stops
  one session and observes that the other still delivers before clean shutdown.
- `builtin_selection_contract` exercises the resolver against compiled catalogs
  and checks the returned backend ID, canonical profile ID and exact bound
  device ID. `native_loader_named_sdk` uses a separate loader process that does
  not link the common provider, and creates native managers and wrappers without
  calling native init. Tested with Aravis 0.8.36 and Pleora eBUS Pv 6.5.3.7155
  (GenApi 3.4.1 runtime, matching 3.4.1.1 headers). Existing fixtures supply open
  and lifecycle evidence; the native factory does not enable a test clock or
  Pleora evaluation. No production MEL Image timestamp qualification is claimed.

## Packaging, ABI and documentation

- `nm -D` and isolated `dlsym` confirmed `getAPI_Manager`, `getControl`, and
  `getBuffer` in each artifact. Calls use `decltype` of each pinned declaration.
  No selection or private provider symbols are exported by either DSO. The
  native artifact has a distinct SONAME and no dependency on the common DSO.
- `readelf`, `ldd` and `verify_package_isolation.py` passed against the install
  from the combined native build. The common provider has no Aravis, GLib,
  Pleora or GenApi dependency. Only the common package targets are installed;
  native factory, private JSON headers and selection libraries are absent.
  Pleora's external runtime environment is required to resolve its indirect
  dependencies in the native composition; those libraries are not packaged.
- The independent installed MEL contract consumer passed. Both the standalone
  installed `capture_one` and `capture.cpp` built against installed headers
  delivered and released a 64×48 Mono8 frame for each sample name. The dynamic
  example wrote both PGM files. All generated outputs stayed outside Git.
- Pinned upstream, private JSON, traceability, qualification index and proprietary
  content checks passed. Doxygen 1.14.0 passed navigation, link, source-browser
  and API checks with the existing GenTL `with_registers` warning.

## Hosted scope and reproduction

Normal hosted Aravis development builds enable the separate native factory and
run its offline loader. The fixed 13-target instrumented Aravis TSan matrix,
its SDK lifecycle registrations, and its assertion/verification policy are
unchanged. Its lane and matrix guard tests passed locally. The hosted native
instrumented run is separate evidence and is not claimed here.

For focused reproduction use `ctest --test-dir <build> --output-on-failure -R
'deployment_contract|native_loader|selection_contract'` after building. See the
[deployment guide](../deployment-configuration.md) for build options and sample
commands, and the [design record](GIGE-MEL-DEPLOY-001-design.md) for the scope
deferred to DEPLOY-002.