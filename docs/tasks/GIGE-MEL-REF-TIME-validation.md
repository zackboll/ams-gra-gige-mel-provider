# GIGE-MEL-REF-TIME — Validation record

**Disposition: `TIMESTAMP_PROVENANCE_BLOCKED`.** The ordinary exported factory
is unchanged and does not publish Aravis Images without valid integration-start
time. No physical inspection, acquisition, configuration write, or production
Image delivery was attempted: `PHYSICAL_QUALIFICATION_PENDING`. See the
[design and owner-approval gate](GIGE-MEL-REF-TIME-design.md).

## Baseline and scope

Refreshed `origin/main` and confirmed [PR #97 (DOC-INTEGRATOR)](https://github.com/zackboll/ams-gra-gige-mel-provider/pull/97)
merged. Started the dedicated `docs/gige-mel-ref-time` worktree at that merge:
commit `174d745e743dbe502c0c30be764b5bd7b0fca3f7`, tree
`035359c223f494b7695c0bbb8d9d9ac0f5aa4055`. This baseline also includes the
installed profile SDK work from PR #96. The reading and fresh focused native
build used the executable inputs of that exact tree. Documentation revisions
are qualified separately; delivery identities are in the PR and local ledger.

The affected-input audit limits this change to Markdown. No production, test,
profile SDK header/archive/import, build/install rule, parser, configuration
schema, sanitizer or workflow input changed. The install already copies the
documentation tree; changed documentation bytes are intentional. No production
mapper was justified, so no mapping or validation-removal regression was added
and no broad historical local sanitizer or package campaign was repeated.

## Evidence reviewed

| Evidence | Finding and limit |
| --- | --- |
| [Retained CIC-5000R observations](../cognex-cic-5000r.md#timestamp-observations-not-qualification) and [matched Cognex policy](../../camera_profiles/cognex_cic_5000r/README.md) | Exact historical camera/firmware identity, 125 MHz observation, real Mono8 capture and virtual-time callbacks. The recorded frequency and deltas are not a source or event definition. The matched profile validates configuration and representation, not clocks. No new raw leader/SDK/event correlation was available; the original raw evidence is not checked into Git. |
| Retained 2026-11-12 [receiver comparison](../pleora-integration.md#r1-watermarked-hardware-qualification-2026-11-12) | Operator-retained `extended-state-original.txt` confirms the observed Timed exposure, FrameStart selector with trigger off and disabled chunk mode; `aravis-hardware-contract.log` corroborates source capture/lifecycle, not an exposure-start timestamp. These are historical observations, not permissions or a current hardware snapshot. |
| Pinned upstream declarations and provider source | Staring `systemTime` is integration start in nanoseconds. Upstream does not specify an epoch or reset policy. Local admission requires valid time, event, configured domain and continuity, before buffer acquisition, copy or callback. |
| Pinned Aravis release archive and [TIME-001A observation record](GIGE-MEL-TIME-001A-validation.md) | Recomputed SHA-256 matches the provisioning pin. Checked the wire extraction, separate stream frequency read, unchecked conversion, wall-clock fallback, buffer getters and chunk parser in the release source. Selected and singleton probes are observations, not production clock qualifiers. |
| Public vendor-document lookup | Attempts to access the Cognex support resources and CVL help were rate-limited (HTTP 429); public model/manual searches did not supply a usable firmware-specific timestamp definition. This is an evidence gap, not a claim that such documentation or a usable event does not exist. No semantics from other models were imported. |
| [DEPLOY-004](GIGE-MEL-DEPLOY-004-validation.md) and [DEPLOY-005/R1](GIGE-MEL-DEPLOY-005-R1-validation.md#corrected-source-qualification) | Retained evidence distinguishes rejection by the installed ordinary factory from controlled publication in a separate test-time DSO. Earlier coexistence/install isolation and full sanitizer results are historical, not renewed physical or production-time evidence. |

The unresolved facts are (1) a firmware-specific definition or independent
reference measurement showing the physical start of integration and association
to the same frame, (2) a usable origin/domain and reset/wrap/validity contract,
and (3) a production-observable path proving source identity and safe
conversion, rather than the stock getter's silent host fallback. They are
separate requirements. The model name, rate/exposure readback and successful
packet/frame delivery do not satisfy any of them.

## Controlled negative boundary

Re-ran the unchanged DEPLOY-004 reproducer against the retained relocated
ordinary Release installation and matched controlled modules from the
[DOC-INTEGRATOR executable witness](GIGE-MEL-DOC-INTEGRATOR-validation.md#executable-witnesses):
commit `9a9bacbe83747377c4c3e13e60137e06e17a0096`, tree
`cf9689bf9627ba5ec1709cb5005f94cc85a4bfdf`. The executable input diff to
the baseline is empty; later DOC-INTEGRATOR commits touched only documentation.
Only a private loopback namespace was used. There was no qualification DSO or
time injection. The results below are four first **executed** observations:

| Fixture profile | Transport | Emitted blocks | Rejected leases | Image callbacks |
| --- | ---: | ---: | ---: | ---: |
| `controlled_two_gvsp_v1` | 0 | 4 | 8 | 0 |
| `controlled_two_gvsp_v1` | 1 | 8 | 8 | 0 |
| `controlled_mono16_gvsp_v1` | 0 | 8 | 8 | 0 |
| `controlled_mono16_gvsp_v1` | 1 | 8 | 8 | 0 |

The probe checked unchanged destination sentinels, Start/Stop and destination
restoration, control release and retirement. This is rejection evidence, not
frame cadence, physical Mono8 delivery or reset qualification. An initial
namespace launch with `bwrap --unshare-net` could not bring up its own `lo`
(`Operation not permitted`, exit 2); it never executed the probe. The retained
first result is `deploy-004.log` / `.exit`; `deploy-004-lo.log` / `.exit`
is the result using the existing user-mapped `unshare -Urn` recipe (exit 0).
No fixture ran on the host network.

## Focused validation

Local logs and exit files are retained under
`/home/zboll/git/gige-mel-ref-time/build/ref-time/`.

| Gate | Result |
| --- | --- |
| Fresh stock Aravis 0.8.36, GCC 14.2 Debug, hardware switches off | Five focused tests passed: `aravis_timestamp_contract`, `native_deployment_image_agreements`, `native_qualification_image_delivery`, `dynamic_profile_module_contract` and `cognex_profile_contract`. The first namespace setup (`native-test.log` / `.exit`) failed before CTest (exit 2). With user-mapped `unshare -Urn`, the first two tests passed (`native-test-lo.log`) before the command runner's 30-second timeout interrupted the third. The remaining three were run in a detached invocation (`native-test-resumed.log` / `.exit`, 3/3, exit 0); no completed test was repeated. Fixture tests ran serially, on private `lo` only. |
| Timestamp and native factory assertions | Existing coverage retains invalid, wrong-domain, wrong-event and discontinuity cases; time rejection leaves consumer storage untouched. DEPLOY-005's positive callbacks, lifecycle/ownership and production negatives use the existing controlled qualification tests. PROFILE-SDK compatibility, Cognex policy and Image agreement checks are unchanged. The historical isolation evidence is retained; this focused run did not rebuild the relocated package or repeat its isolation campaign. |
| Documentation and index | SDK-free Doxygen 1.14.0 site and publication checks passed with the [known GenTL warning](../documentation-warnings.md). Evidence index verified 108 entries and five negative controls. |
| Integrity and scope | Pinned MEL files (120), JSON files (2), Aravis source archive hash, proprietary-content guard, Git whitespace, MEL traceability/completeness and the affected-input audit passed. |

## MEL operation completeness

No change to the [operation inventory](../traceability/completeness.json) or
traceability classifications. `API_Manager.getAPI_Manager`, Configure/readback,
enable and retirement retain their existing scope; `ImageListener.onImage`
remains delegated with no qualified production native time. The existing
limitations on attachment, metadata and other partial/unsupported operations
are unchanged. Reconciliation: 94 applicable, 31 generic, 8 delegated,
19 partial, 26 stubbed and 10 missing; functional 39/94 (41.5%),
surface 65/94 (69.1%).