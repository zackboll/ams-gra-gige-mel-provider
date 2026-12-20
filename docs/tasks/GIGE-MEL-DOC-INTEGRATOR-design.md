# GIGE-MEL-DOC-INTEGRATOR — External camera guide design

## Baseline and audience

Start at refreshed `origin/main` commit `61189c8acea49372a25d9c1c56097cc2abf05693`,
tree `7110e87afdc349b2ec298bd5cb8e55d470ad6cc2` (PR #96). INTEGRATE-001
implementation `0cc6815`, R1 `d7dfba9` / `eba2794`, R2 `3631e18`, and R3
`3465d82` / `0d69646` are ancestors. Author on a dedicated branch/worktree.
The audience is a C++ camera developer with installed artifacts, not a provider
maintainer. A standard camera should need no bespoke code; model variations
should need only policy, not a separate MEL runtime or transport implementation.

## Documentation boundaries

- Make [installed profile authoring](../installed-profile-authoring.md) the
  canonical integration path: decision tree, facts, matching CMake workflow,
  deployment, generic behavior, optional seams, qualification and diagnostics.
- Use the existing standalone module as the worked example; transform the old
  tutorial into a [code walkthrough and Cognex case study](../camera-profile-tutorial.md).
  Keep detailed SPI/lifetime rules in the [authoring contract](../camera-profile-authoring.md),
  package/schema details in their own references, and the uninstalled selector
  in [runtime selection](../runtime-selection.md). It is not an external API.
- Link from README and generated site navigation. Reuse the authoritative
  [MEL inventory](../mel-completeness.md) and [integration matrix](../camera-integration-boundary.md).
  No reclassification, proprietary detector work, or mandatory auxiliary product.
- Separate source-level admission, controlled fixture results, native wire
  receive, test-generated time, and physical production delivery. Document the
  ordinary factory's expected rejection; `GIGE-MEL-REF-TIME` stays separate.

## Acceptance and affected inputs

Build from a relocated SDK-free prefix and exercise the existing relocated
ordinary native Aravis authoring/factory, agreement-admission and timestamp
blocker witnesses. Verify the public offline command, installed consumers and
package isolation. Generate/validate Doxygen, check edited documentation links
and source references, validate inventory/traceability/evidence, and run
upstream, JSON, proprietary and whitespace checks. Keep first attempts and
terminal results in untracked evidence directories. Do not contact a camera.

Allowed changes are documentation only. Audit changed paths and the install
copy of the traceability evidence; match all executable, package, SPI, fixture,
qualification, dependency and sanitizer inputs to the baseline. Historical
sanitizer campaigns are not acceptance requirements for an unchanged binary
input set; installed docs/site/evidence are affected and must be revalidated.
Report any implementation or harness failure without modifying production
behavior or redefining the witness. Expected MEL completeness delta: zero.