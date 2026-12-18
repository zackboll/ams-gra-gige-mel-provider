# GIGE-MEL-DEPLOY-005 validation

[Design](GIGE-MEL-DEPLOY-005-design.md) · [Production negative reproduction](GIGE-MEL-DEPLOY-004-validation.md)

**Disposition: QUALIFICATION_FAILED.** Genuine native delivery with test time
and ordinary production isolation were demonstrated. Two expanded native
CTest lanes failed existing tests; their failures remain part of acceptance.
See [DEPLOY-005-R1](GIGE-MEL-DEPLOY-005-R1-validation.md) for the separate
diagnosis and corrective qualification; it does not replace these results.

## Baseline

Refreshed main at PR #90's merge `7fb71608f171dbaf250df2318bb0a1d5c964c74b`,
tree `432865bd54af03c5c89d224c748f6fb5a7013053`. It includes QA-005/R1/R2,
DEPLOY-003/R1 and the original DEPLOY-004 blocker reproduction. DEPLOY-005
was unused. No physical camera is used.

## Run the controlled delivery test

Enable `GIGE_MEL_BUILD_NATIVE_QUALIFICATION=ON` in an Aravis-only test build
with the native factory enabled. Build `native_qualification_consumer` (which
also builds the distinct qualification provider and both matched profiles).
In a fresh loopback-only network namespace, run CTest serially:

```sh
unshare -Urn sh -ec 'ip link set lo up; exec "$@"' launch \
  ctest --test-dir "$build" -R '^native_qualification_image_delivery$' -V
```

The completion line `DEPLOY005_QUALIFICATION_COMPLETE` requires checked Image
callbacks, payload verification and fixture rebind. Positive completion waits
on observed callbacks, not on a sleep or on native acquisition alone. Negative
cases wait for emitted traffic and increasing lease rejections. The caller
checks the resolved factory and module paths; the instrumented runner audits
the consumer, provider, profiles and actual loaded SDK/GLib closure.

The initial development Debug probe delivered three frames each for mixed
100 and 300 (same native block IDs and times), six for mixed 200 over two
receiver runs, and three each for the integer-only products 100 and 200.
It checked every delivered byte including little-endian binary32/Mono16 and
packed auxiliary extraction from padded native rows. The isolated modes for
missing, invalid, wrong-domain and reception-event time rejected native
leases. Missing and incompatible agreements failed init without acquiring;
an injected destination-port failure refused receiver activation and retired.
Negative oracle controls detect missing publication, timestamp, byte and
product mismatch. Existing provider clock regression/generation tests retain
their authority; neither the gate nor the underlying metadata types changed.

## Committed-source campaign

The acceptance campaign runs in a clean detached worktree of implementation
commit `fafa0171957e0f90c9da19e5fb2c3facf5f35133`, tree
`39a9fd7e6d9d54f63d6a8e920d36431fa431630d`. The host is Debian 13 x86-64,
Linux 6.12.122, GCC 14.2.0, Clang 19.1.7 and CMake 3.31.6, with stock
Aravis 0.8.36 and a separate verified TSan-instrumented Aravis 0.8.36 / GLib
2.84.4 prefix. Fixtures run serially within each loopback-only network
namespace. No retry is used for the repeated positive runs.

The raw results are retained locally under `build/deploy-005/acceptance/`:
`logs/` for source identities and lane exit statuses, `*-attempts/` for every
first attempt, and `matrix-evidence/` for the unsuppressed 15-target evidence
bundle. `completion` and `verification` give the terminal campaign result.
`terminal-verification.log` independently checked the retained first attempts,
corrected install runs and matrix manifest and exited 1 on the two expanded
CTest failures. The original production and coexistence install exit statuses
remain in `verification`; their corrected install-only logs passed.
The `production-controls/` directory holds the additional build-tree DEPLOY-004
reproductions and SDK-free isolation check. Artifacts, payloads and SDK files
are not committed.

The first Release installation launches resolved the right Aravis binary but
failed the install verifier's build-path exclusion: the external SDK directories
`production-runtime` and `native-release-runtime` shared their respective build
paths' string prefixes. The exits and full logs were retained. The tests-disabled
production install-only check passed normal relocation, agreement admission and
the original production blocker with the same binaries and the unambiguously
separate `external-runtime` path. This did not rerun or discard a positive
delivery attempt. The separate first-attempt Release delivery test passed, and
the corrected coexistence install excluded the qualification DSO and profiles.
The guard rejected both a renamed qualification ELF and an injected timestamp
configuration. Both normal relocated installs reproduced all four DEPLOY-004
cases. The original build-tree reproducer also passed on ordinary native Debug
and ASan/UBSan, and as a separate instrumented Aravis/GLib TSan probe. In each
run the mixed multipart receiver emitted four blocks
with eight rejected leases; the other three cases each emitted eight blocks
with eight rejections. All had zero callbacks, unchanged destinations and
acknowledged Start/Stop with restored fixture state.

The first full native Debug CTest lane recorded a failure in the existing
`provider_prepared_acquisition` test, at `provider_multistream_tests.cpp:142`
(`CHECK(ch)`, Image channel attachment) during the second prepared-group pass.
The provider, test and SDK-free fixture sources for that path are unchanged
from main. That does not establish root cause or waive the failure. The
original lane result is retained; an isolated development delivery pass is
not a substitute for the full committed-source lane.

The expanded native ASan/UBSan suite also found a failure in unchanged
`native_deployment_image_agreements` (the DEPLOY-003 admission consumer).
LeakSanitizer reported 1,485 bytes in 33 allocations with GLib allocation
frames, and the required admission completion marker was absent. The check
was not part of the 91-test stock Aravis ASan baseline; the original log is
retained. The isolated delivery and DEPLOY-004 reproduction consumers own
and retire their process-global SDK discovery state separately. No sanitizer
setting or suppression was changed to clear the existing admission consumer.

### Qualification artifact identities

The qualification DSO is `libgige_mel_provider_native_qualification.so.0.1.0`
(SONAME `libgige_mel_provider_native_qualification.so.0`). The build-tree MEL
consumer loads that exact artifact, not the installed production factory. The
private timed-build selector is absent from the ordinary provider's exports and
link graph, and neither deployment examples nor schema add time authorization.

| Configuration | SHA-256 of qualification DSO |
| --- | --- |
| Stock Aravis GCC Debug | `1f7334ca090c3a6f3a176c96c00da55213efa813ef6fbacad5059f2217acdea8` |
| Stock Aravis GCC Release | `fb52c93adb7c64432e47f4170208738fec39f2eabc19319c55623fb3dec00e66` |
| Stock Aravis ASan/UBSan | `cf1a4d88d45b311d1b121c6f77132e705e8d3ffacb06ba90d885520110d06` |
| Instrumented Aravis TSan | `5e09e586fe16085237c676b55ef9d49d8e90c13bd09c13267d4aa15836f74b24` |

### Executed lane results

| Lane | Result |
| --- | --- |
| SDK-free GCC Debug | 78/78 |
| SDK-free GCC Release | 78/78 |
| SDK-free Clang Debug | 78/78 |
| SDK-free ASan/UBSan | 78/78 |
| SDK-free TSan | 78/78 |
| Stock Aravis Debug | 91/91 |
| Stock Aravis ASan/UBSan | 91/91 |
| Stock Aravis GCC Debug with both factories | 94/95; new delivery target passed, existing prepared acquisition failed |
| Stock Aravis ASan/UBSan with both factories | 94/95; new delivery target passed, existing native admission reported a leak |
| Stock Aravis GCC Release with both factories | 1/1 focused delivery; 95 registered |
| Unsuppressed instrumented Aravis TSan matrix | 15/15 targets, zero sanitizer reports, 149 manifest entries verified |
| Installed SDK-free consumers | Passed, including relocated package and v3 synthetic row |
| Normal relocated native Release | Passed after correcting external runtime path |
| Coexistence install, loader and isolation checks | Passed after correcting external runtime path |
| Documentation, traceability and evidence index | Passed; 1,195 HTML pages, 124 source browsers, 125 traced declarations, 101 indexed evidence rows |
| Upstream, JSON, proprietary and whitespace guards | Passed; no pin, vendored header or upstream factory change |
| Qualification infrastructure guards | 175 assertions across six guard suites passed |

### Instrumented delivery

The complete matrix retained all 14 previous targets, all 11 native E3
children, and the selected-timing analyzer validation. The added
`native-qualification-image-delivery` completed in 12.336 s with exit 0,
all 12 ordered markers, final completion, complete process retirement and UDP
3956 free. The consumer (`b0f8122bb93e892d157264e7134bbc12bcdd2ff4d995a7e0aef57a6585b9f308`)
had two instrumented project translation units; the qualification provider
had 34 and each matched profile had two. Loaded Aravis and GLib/GIO/GObject/
GModule matched the instrumented prefix fingerprints. There were no TSan
reports or added suppressions. The matrix evidence root manifest SHA-256 is
`bc45963044b2c13a83ec29e9b1b61c57e4302f9c773f942d2abff26c4598a89b`.

That target verified mixed product counts 100/300/200 of 3/3/6 and integer
counts 100/200 of 3/3. Mixed 200 includes a restart that resets the explicitly
virtual clock sequence with a new receiver mapping. No relation between
transport time bases is inferred.

### First-attempt delivery repetitions

The following counts exclude the separate CTest and matrix runs. Every attempt
verified callback timestamps and exact payloads on both receive paths, buffer
return, fail-closed controls, and fixture retirement. No attempt was retried or
discarded; no sanitizer report occurred in these delivery attempts.

| Configuration | First attempts passed | Mixed 100 | Mixed 300 | Mixed 200 (including restart) | Integer 100 | Integer 200 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Stock Aravis GCC Debug | 10/10 | 30 | 30 | 60 | 30 | 30 |
| Stock Aravis ASan/UBSan | 10/10 | 30 | 30 | 60 | 30 | 30 |
| Unsuppressed instrumented Aravis TSan | 10/10 | 30 | 30 | 60 | 30 | 30 |

The focused GCC Release run verified 3/3/6 mixed and 3/3 integer frames.
QA-005 retirement and scheduling regressions passed in all nine full CTest
lanes, including the two lanes with the documented existing-test failures.
The final delivery commit updates documentation only; the implementation,
test sources and build/test configuration are those of `fafa017` above.

## Limits

Only controlled fixture timing and initial Image delivery are in scope. The
test time does not map any physical integration start, synchronization or
delivery cadence. Strict stopped-only Aravis retirement remains unsupported.
Simultaneous multi-product delivery under buffer pressure and independent
enablement are follow-up work, as is any relocated qualification package.