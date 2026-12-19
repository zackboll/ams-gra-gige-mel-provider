# GIGE-MEL-SURFACE-003 — Validation

## Deterministic regression

Baseline commit/tree are recorded in the [design](GIGE-MEL-SURFACE-003-design.md).
Raw evidence is under the feature worktree's ignored `build/surface-003/`.
`baseline/` retains the original source identity, test-only patches, logs and
isolated source worktree. The valid baseline experiment adds only the test,
gates and registration of the test target: the production dispatch/retirement
algorithm is unchanged. Earlier diagnostic setup errors remain in `run.log`,
`corrected-test-run.log` and `ordered-regression.log` (listener signature,
`ErrorOr::get` constness, and CTest option spelling, respectively).

The submitter is stopped with a determined result and a committed configuration
but before callback dispatch. The detach thread signals either that it has
reached the real drain with an outstanding reservation or that it has returned.
No delay or polling decides ordering. `baseline/ordering-result.log` (CTest
exit 8) records:

| Submission / retired recipient | Baseline drain | Baseline deliveries | Required after fix |
| --- | --- | --- | --- |
| ConfigSet / C2 | No | 0 of 1 | Drain; one C2 status |
| C2 CameraCommand / C2 | No | 1 of 2 | Drain; Image reply then status |
| C2 CameraCommand / Image | No | 1 of 2 | Drain; Image reply then status |
| Image CameraCommand / Image | No | 0 of 1 | Drain; one Image reply |

The baseline test checked valid ready futures, unchanged no-subscriber
behavior, and fixture device/backend cleanup before reporting failure. The
corrected probe checks the same ordering plus independent requests, last-owner
Control release, callback exceptions/reentry and no delivery to a retired
recipient. Readback and apply counts are checked against the SDK-free fixture.
The existing timing fixture covers backend exception, partial/quantized and
invalid/unavailable readback, actual Health reporting and retirement fences;
status counts and correlation are checked against those configuration outcomes.

## Qualification checkpoint

Full qualification records are pending. The dedicated Debug probe passed after
the fix (`logs/focused.log`); that focused pass is not a full qualification
result. The first full Debug run (`logs/dev-first.log`) returned CTest exit 8
(83/84): the old `provider_contract` scenario explicitly required C2 detach to
complete and suppress status while the Image callback was held. The forced
ordering test replaces that obsolete expectation with a drain assertion and
`provider_contract` retains its independent final-owner-release assertion. No
production change was needed to resolve this test failure.

The campaign retains effective caches, inventories, first-attempt logs,
candidate commit/tree and terminal exit in `build/surface-003/`. Native tests use
stock Fake or controlled loopback fixtures only; no physical camera was contacted.

The completeness overlay upgrades only `C2Channel.cb-CommandStatus` to
`IMPLEMENTED_GENERIC`; Image response remains `IMPLEMENTED_GENERIC`. Camera
commands and ConfigSet remain delegated; both inherited buffer operations remain
partial. See the [dashboard](../mel-completeness.md): 31 generic, 8 delegated,
21 partial, 24 stubbed, 10 unimplemented; functional 39/94 (41.5%) and surface
63/94 (67.0%). This does not qualify backend/device behavior beyond the existing
profiles or change BIT, native acquisition, or production timestamp scope.