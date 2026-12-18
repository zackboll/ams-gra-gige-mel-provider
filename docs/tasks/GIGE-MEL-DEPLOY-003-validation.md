# GIGE-MEL-DEPLOY-003 validation: deployment-based Image agreements

[Design](GIGE-MEL-DEPLOY-003-design.md) · [Schema version 3](../deployment-configuration.md#schema-version-3)

Raw logs are retained in the ignored `build/deploy-003/` directory. No SDK
artifacts, captures or test modules are published.

## Tested source and fixture scope

Tested implementation commit `67151408b44229ec723daa6bb4c5da0c90112b1f`, tree
`9e10164a97c7473e008e7f6d9f15ced23ec77791`, on base `origin/main`
`7eaf28b8759a5b87e255d497e58756d8205f6d67` (tree
`3328a8bfd91c80b19446944f40caf10c24029789`). Every lane ran from a separate
clean detached worktree of that commit. Each lane recorded the commit, the
tree and an empty `git status --porcelain`. This results-only update changes
documentation only; the PR records the final pushed identity.

Test host: Debian 13 x86-64, Linux 6.12.121, glibc 2.41, GCC 14.2.0, Clang
19.1.7, CMake 3.31.6, stock Aravis 0.8.36.

Fixtures:

- **SDK-free:** the recording multi-stream backend, the synthetic Mono8
  singleton, and the synthetic mixed Float32/Mono16 backend, all through
  injected `BackendCatalog`s.
- **Native:** the controlled loopback GVCP/GVSP wire camera, confined to `lo`,
  with two test-only matched profile modules:
  - `controlled_two_gvsp_v1`: Float32 products 100 and 200 plus Mono16
    product 300
  - `controlled_mono16_gvsp_v1`: integer-only Mono16 products 100 and 200

No physical camera was contacted. The Aravis hardware option was off.

## Before and after

| Behavior | Base `7eaf28b` | Tested commit |
| --- | --- | --- |
| Deployment file expressing Float32 consent | Not possible. Versions 1 and 2 reject `image_agreements`. | Version 3 rows carry 0–64 agreements. Versions 1 and 2 still reject the member, even when it is empty. |
| Standard factories (common and native) | Two-argument `make_api_manager`, so every Float32 topology fails `Control::init` | Both reach the existing three-argument overload through `selection::make_session_manager` |
| `Control::init` admission | `validate_image_agreements` | Unchanged; still the only representation check |
| Integer-only topologies with an empty or absent list | Admitted | Admitted, with identical behavior |

## Parser and structural rejection

`deployment_contract` (in `tests/deployment_agreement_tests.inc`) covers:

- **Accepted inputs:**
  - an omitted or empty list
  - lists of 1, 2, 4 and the maximum 64 agreements, including IDs 0 and
    `4294967295`
  - any member order, and escape-decoded names and tokens
  - row-scoped lists that never leak between rows
  - the 64-entry list at exactly the existing file-size limit (one more byte
    is rejected)
- **Rejected inputs.** Each malformed list is rejected in three positions: the
  selected row, a preceding nonselected row, and a following nonselected row.
  The cases cover:
  - shape and nesting
  - sign, `-0`, fraction, exponent, quoted, boolean, `null` and overflow IDs
    (up to and beyond `UINT64_MAX`)
  - case, encoding, padding, NUL, type and nesting variants of the token
  - missing, unknown, duplicate and escape-duplicated members
  - duplicate product IDs
- **Limits and boundaries:**
  - A 65-entry list is rejected.
  - Misplaced arrays and objects elsewhere in a row are rejected.
  - Versions 1 and 2 reject the member, even when it is empty.
  - A version 4 file with the member returns `invalid_argument`; without it,
    `unsupported`.
- **No construction before validation:** for each invalid snapshot, the
  recording factory recorded zero constructions, opens and enumerations. A
  valid snapshot binds offline, and the first device open happens only in
  `init`.
- **Exported common `getAPI_Manager`:** on the Mono8 singleton, agreements for
  0, 100, and 0 plus 100 each fail `init` with the existing mismatch
  diagnostic. An empty or absent list succeeds. This assertion fails if the
  factory drops the list.
- **SDK-free mixed fixture:** Float32 100 is admitted with agreement `{100}`.
  These lists are refused: an absent or empty list, `{300}`, `{100, 300}`,
  `{100, 200}` and `{0}`.

## SDK-free session lifecycle

`provider_deployment_image_agreements` printed
`DEPLOY003_AGREEMENTS_COMPLETE 7 scenarios`:

1. Two Float32 products and Mono16 through the full MEL lifecycle, with
   bit-exact payloads.
2. Synthetic Float32/Mono16 fixture delivery.
3. Singleton Float32 product 0.
4. Missing, extra, integer and unknown agreements each fail `init` with no
   capabilities.
5. Independent and repeated managers.
6. Snapshot replacement after composition, Control replacement, and clean
   reopen.
7. Composition forwards the agreement list (regression check).

**Mutation check.** A separate worktree of `6715140` was modified in one place:
`make_session_manager` called the two-argument overload, discarding the
agreements. That build compiled. `provider_deployment_image_agreements` failed
all seven scenarios. `deployment_contract` failed at the common-factory
mismatch assertion. The mutation was reverted after the run; it was never
committed, and no counted lane used it.

## Native exported-factory admission

`native_deployment_image_agreements` is a standalone dlopen consumer of the
native `getAPI_Manager`. Results:

- **Malformed nonselected version 3 rows:** no manager was created and no
  module was loaded.
- **Admitted:**
  - `controlled_two_gvsp_v1` with agreements for 100 and 200, in either order:
    3 Image products
  - `controlled_mono16_gvsp_v1` under version 2, and under version 3 with an
    empty list: 2 Image products
- **Composed, but refused by `init` with no capabilities:**
  - only 100, or only 200
  - no agreements, or an empty list
  - an agreement for Mono16 product 300
  - an unknown product
  - singleton 0
  - a wrong device
  - the two-color topology under version 2
  - an agreement on the integer-only topology

  A version 2 file containing `image_agreements` was refused at composition.

These runs cover admission only. A `NoDelivery` listener is attached, and no
native frame delivery is asserted.

## Installed and relocated consumers

- **Relocated native install.** `qualify_native_install.py --agreement-admission`
  passed against the Release relocated prefix. It rebuilt the matched test
  modules and the agreement consumer against that prefix, and repeated every
  native admission scenario above. The existing checks also passed:
  - common package isolation
  - offline native selection
  - the intentional missing-runtime rejection (the expected
    `libaravis-0.8.so.0: cannot open shared object file`)
- **Loaded identities.** `LD_DEBUG` showed that the agreement consumer loaded
  only:
  - the copied stock `libaravis-0.8.so.0.8.36`
  - the relocated `libgige_mel_provider_native.so.0.1.0`
  - the two controlled modules from the temporary relocated tree
- **SDK-free build tree and installs.** The build-tree `mel_capture` ran
  synthetic and named captures. The following ran from a GCC Debug install and
  its relocated copy, without `PKG_CONFIG_PATH` or `LD_LIBRARY_PATH`:
  - the separate MEL, Stack and Task consumers
  - the standalone `capture_one`, `capture_multi` and `capture_mixed`
  - `capture_dynamic` with `examples/deployment-v3.json`: the synthetic row
    captured, and the common DSO refused the illustrative native row with no
    fallback

## Full local qualification

| Lane | Executed result |
| --- | --- |
| SDK-free GCC Debug | 77/77 |
| SDK-free GCC Release | 77/77 |
| SDK-free Clang Debug | 77/77 |
| SDK-free GCC ASan/UBSan | 77/77, zero sanitizer reports |
| SDK-free GCC TSan | 77/77, zero sanitizer reports. The full rerun is the counted run; see [development failures](#development-failures-and-disposition). |
| Stock Aravis 0.8.36 Debug | 90/90 |
| Stock Aravis 0.8.36 + native factory Debug | 93/93, including `native_deployment_image_agreements` |
| Unsuppressed Aravis/GLib instrumented TSan matrix | 13/13, zero sanitizer reports; 11 E3 native child records; selected-timing analyzer validated; cleanup and retention complete |
| Instrumented runner and matrix guards | 130 unittest tests passed (83 lane, 47 matrix) |
| Release relocated native install and external consumers | Passed, as described above |
| Installed SDK-free consumers | Passed, as described above |
| Documentation | Doxygen 1.14.0 passed, with only the existing GenTL `with_registers` warning |
| Integrity and source boundaries | All passed: traceability (125 upstream declarations, 13 negative controls), qualification evidence (92 entries, five negative controls), upstream (120 pinned files), JSON (two pinned files), proprietary content and history, and whitespace |

CTest inventories compared with base worktrees of `7eaf28b` configured the same
way:

| Configuration | Base | Tested | Added |
| --- | --- | --- | --- |
| SDK-free | 76 | 77 | `provider_deployment_image_agreements` |
| Stock Aravis | 89 | 90 | `provider_deployment_image_agreements` |
| Aravis + native factory | 91 | 93 | `provider_deployment_image_agreements`, `native_deployment_image_agreements` |

No registration was removed. `native_deployment_image_agreements` is
registered in `CMakeLists.txt`, outside `cmake/GigeMelAravis.cmake`, so the
13-target instrumented matrix is unchanged. It holds the existing
`gige_gvcp_loopback_3956` resource lock.

> **Superseded by [DEPLOY-003-R1](GIGE-MEL-DEPLOY-003-R1-validation.md).**
> The branch-push ASan job of the tested source failed
> `provider_multi_image_timing` (a test observation-ordering defect, corrected
> in R1). R1 also adds this native target to the instrumented matrix, which
> now has 14 targets, and adds `provider_timing_health_observation`.

How the lanes ran:

- The SDK-free lanes used the `dev`, `release`, `asan` and `tsan` presets.
  Clang used `dev` with `clang++`.
- Stock Aravis suites, the relocation qualifier, the instrumented matrix and
  focused native reruns each held one host lock, so they never overlapped one
  another. Inside a stock suite, CTest `-j3` used the existing fixed-port
  resource lock.
- No sanitizer suppressions, settings relaxations, retries or time-budget
  changes were added.

Module identity: the controlled modules are built against the host's matched
interface, and the interface closure
`c6a1959505536439ba6657e15b42bf088e7df63486d5a70a21f9461fe206ccc7` is
unchanged. `dynamic_profile_module_contract` passed in every CTest lane.

The instrumented matrix ran with the existing verified GCC 14.2 prefix (Aravis
0.8.36, GLib 2.84.4) and recorded the tested commit in its identity. The
independent manifest verifier confirmed 137 files (135,307,082 bytes). The
digest of `MANIFEST.sha256` is
`5f0497e56ee3d861551eac276595f36eb827763de57101e3053a3527840c54e2`.

## Development failures and disposition

**Before the implementation commit.** These were all corrected before commit
`6715140`:

- A compile error from misplaced parentheses in a test.
- The native consumer's first `attach` failed because MEL requires a listener.
  A `NoDelivery` listener was added.
- A recording-catalog registration name did not match its backend `id()`.
- A test expected the wrong error code for a version 4 file containing
  `image_agreements`. The parser was not changed; the test and documentation
  now state the existing unknown-member rule.

**Committed-source lanes.** The first full SDK-free TSan lane ran concurrently
with the other SDK-free lanes and failed one existing test:

- **Failure:** `gvcp_single_owner`, at its heartbeat-fault state assertion
  (`tests/gvcp_control_owner_tests.cpp:252`), with no sanitizer report.
- **Disposition:** the same build, unchanged, then passed a focused rerun and a
  full rerun (77/77, CTest `-j4`). The full rerun was not concurrent with the
  other SDK-free lanes. It did overlap one focused, lock-holding
  `native_deployment_image_agreements` execution in the separate native build.
- **Outside this change:** the commit changes no GVCP source, test, link
  dependency or budget. FOV-002 and QA-001 record the same concurrency
  sensitivity.
- **Evidence:** the failing log is retained as `FAILED-test-tsan-run1.log` and
  is not counted.

No other committed-source lane failed.

## Evidence boundaries and open gaps

- **Native evidence covers admission only.** It does not cover:
  - native Float32 Image delivery or bit-exact payloads through the native
    factory
  - cadence or timestamps
  - Pleora
  - any physical detector

  Payload evidence comes from the SDK-free fixtures.
- **The v3 example's native row is illustrative.** It is not a qualified
  mapping of detector product IDs to spectral bands.
- **The operator remains responsible** for agreeing the product mapping and
  sample encoding with every consumer. MEL's `Mono`/32-bit report does not
  identify IEEE binary32.
- **The controlled profile modules are test-only.** They are never installed,
  and must be rebuilt against a matched build.
- **Tracked separately:** hosted CI and independent review are tracked on the
  pull request.
