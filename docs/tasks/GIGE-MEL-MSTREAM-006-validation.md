# GIGE-MEL-MSTREAM-006 — Validation

Starting commit `72d0894260d2424f9264be054cb0d089080f4675`, tree
`bf8122c931fdef0ceb58069a1999af69444c9e29`. See the
[design and SDK admission blocker](GIGE-MEL-MSTREAM-006-design.md).

## SDK-free provider and direct ownership

`provider_prepared_acquisition` runs both prepared policies without changing the
independent receiver assertions. The group fixture records, for a successful
generation: prepare 1, prepare 0 (discovery order), Start, explicit retirement
of that token, Stop attempt, confirmed Stop, finalize 0, finalize 1, restore 0,
restore 1. Nonfinal disable/re-enable changes only the subscribed products.
The provider never calls individual `stop()` in group mode. Retained source and
MEL buffers survive retirement, and a discarded wrapper cannot stop a peer.
The fixture tests repeat/stale tokens, explicit close, missing companion,
second receiver setup rollback, malformed success, auxiliary and first/second
worker failures, dormant faults, callback drain, Standby and last Control
release on a callback worker. Uncertain Stop never produces retired Health;
repeated disable and Control replacement do not clear the fence. Typed cleanup
failure and confirmed loss are also checked at the direct backend boundary.

## Controlled Aravis wire qualification

The strict two-transport, three-product plan is refused before native selector,
destination or acquisition writes. The unchanged prepared MEL case still uses
products 100/300 (shared multipart backing) and 200, with virtual integration
start; it is evidence for **independent native retirement**, not strict MEL
delivery. Direct usage of the actual SDK against the stopped-only wire fixture
isolates the native finalizer, not a substitute ownership path in the adapter.

The auxiliary runner checks and emits attempted and applied writes (including
reply/drop and the fixture's pre-write acquisition state). Normalized wire
history (`D` = address; `P` = port; `S` = selector):

| Case | Ordered wire evidence |
| --- | --- |
| Admitted prepared MEL (MSTREAM-005 regression) | CCP acquire; selector verification; D0, P0, S1, D1, P1, S0; Start; logical changes with no writes; on final logical disable P0=0 and D0 restored while active, then Stop; P1=0, S1, D1 restored, S0; CCP release. One Start and one Stop attempt in total. |
| Admission refusal (strict, then inconsistent live join) | For each open, CCP acquire/release only. No `S`, `D`, `P`, Start or Stop. |
| Confirmed Stop, direct SDK | CCP acquire; S0, D0, P0, S1, D1, P1, S0; Start; acknowledged Stop; P0=0, P1=0; CCP release. Both clears apply only after Stop. The SDK does not restore the addresses. |
| Rejected Stop, direct SDK | Same setup and Start; rejected Stop; P0=0 and P1=0 **attempted while active, both rejected**; SDK CCP release. No successful teardown is inferred. |
| Lost Stop ACK, direct SDK | Same setup and Start; SDK sends Stop five times in one API call; the fixture applies each but suppresses the replies. API reports failure. Both SDK finalizer clears still apply at the fixture because the camera is in fact stopped. This is not stopped-state evidence available to the adapter. |
| Confirmed control loss, admitted prepared adapter path | Selector verification; both setups; S0; Start; fixture revokes CCP; SDK heartbeat reports loss; no explicit Stop or adapter-directed restoration. Both SDK finalizer clears are attempted and rejected; SDK attempts CCP release. |

No physical camera was contacted. Pinned SDK source, project production timing,
the camera policies of previously admitted profiles, and MEL declarations are
unchanged. Strict native MEL delivery remains unsupported.

The strict adapter completion criterion could not run. Control loss during
Stop is covered by the SDK source analysis, not a separate executed strict
adapter scenario. For a rejected Stop, the strict server must reject the
subsequent port-write attempts; rejection by this fixture is not a guarantee
that a physical camera will reject them.

## Local qualification

Executable source: `daeeabbb7ea2f4245b58fbe19ea249454f6f877d`, tree
`8c7c12c7d9407d7376e7e993048985499047ba2c`. Debian 13 x86-64, Linux 6.12.121,
GCC 14.2 and Clang 19.1.7. The focused stock
Aravis set passed 4/4 (`aravis_multistream_contract`, `aravis_selected_timing`,
`aravis_auxiliary_payload`, `aravis_product_image_fov`). The stock SDK is
Aravis 0.8.36; all physical-camera switches were off.

| Lane | Full CTest result |
| --- | --- |
| SDK-free GCC Debug | 74/74 |
| SDK-free GCC Release | 74/74 |
| SDK-free Clang Debug | 74/74 |
| SDK-free GCC ASan/UBSan | 74/74 |
| SDK-free GCC TSan | 74/74 |
| Stock Aravis Debug | 87/87 |

No failing full suite was replaced by an isolated rerun. All loopback runs
were serialized across the suites and the instrumented matrix.

The Release native installation runner passed the relocated external-Aravis
runtime and common package isolation checks with `BUILD_TESTING=OFF` and the
rebuilt Cognex module. Matched profile closure
`a306f29a4a67cecc85db0ba57ed76044d65b07af202a2d3e919033aeaf6a1ef7` is identical
between host and modules; the SDK-free module/closure contracts passed. The
SDK-free Doxygen 1.14.0 target passed after correcting the new evidence-index
row, with the known GenTL `with_registers` warning. Pinned upstream/JSON,
proprietary-content, traceability and evidence-index checks passed.

## Unsuppressed Aravis matrix

One complete run with TSan-instrumented GLib 2.84.4 and Aravis 0.8.36, using
the existing verified GCC 14.2 instrumented prefix. Matrix identity:
`f5523fb2d4028bb9f99dff17c9a8710530aee4ac`, tree
`07d0e9c238dd2b4dda80c1f5e837b0c02f18a23c`, clean tracked checkout. This only
adds documentation to the local executable source above. **13/13 passed,
zero sanitizer reports**, E3 retained 11/11 native-child and 3/3 Python
orchestration records, the selected-timing analyzer passed, and process
cleanup completed. Both the prior prepared MEL and new strict-finalizer path
markers were required and observed in the auxiliary target. No suppressions
or CTest registrations were added. The seal verifier confirmed 137 files;
`MANIFEST.sha256` SHA-256:
`229514f812096e8eb0b2d482d93f01218a01810088ffafdd0c81836c00ff6bc0`.

Hosted checks and independent review are tracked on the pull request, not
inferred from these local results.