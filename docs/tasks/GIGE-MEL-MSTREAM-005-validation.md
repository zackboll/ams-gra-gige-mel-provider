# GIGE-MEL-MSTREAM-005 — Validation

Starting commit `d66056f1aeadf81b71d9d0d403018127c5c732b0`, tree
`b759bad9d2750c5ac910a78d693720e4c332dff3` (fetched `origin/main`, PR #84).
See the [design and admission limits](GIGE-MEL-MSTREAM-005-design.md).

## SDK-free prepared receiver fixture

`provider_prepared_acquisition` uses two recording receivers, respectively
products 100/300 (Mono8 and Mono16) and 200 (Mono12). It asserts a complete
ordered batch even when the initiating transport is second in discovery order,
one worker per receiver, one camera-wide start/stop per successful generation,
and a fresh provider token across restart and rollback. It exercises unattached
and dormant routes, lease recycling, buffer nonmutation, retained bytes, later
attach and FOV admission, nonfinal disables, final detach, Standby and Control
replacement. Startup checks include refusal, missing/extra/null handles,
injected auxiliary failure, failure before the first worker and a barrier at
the second worker creation. Fault checks include stale frames, invalid and
regressing dormant timestamps, dormant transport failure, listener exceptions,
unresolved cleanup, callback drain and destruction on the last callback's
Control pin. Test seams are not present in the installed provider.

## Aravis loopback

The `auxiliary` runner retains previous multipart native ownership,
negative payload and live-join MEL cases before the prepared case. The
prepared case uses Aravis 0.8.36, the controlled `AuxGvsp` wire camera, fixed
little-endian binary32 products 100 and 200 (exact consumer agreements) and
Mono16 product 300. Products 100 and 300 share one native multipart backing
payload and receiver. The test-only virtual clock supplies integration-start
values; production timestamps are still invalid. No physical camera was used.

The fixed runner requires the exact path marker
`PASS prepared MEL batch: 2 receivers, 3 products, 1 Start, 1 Stop, dormant leases retired`
before `ARAVIS_MULTISTREAM_COMPLETE auxiliary`. It checks both loopback
destinations before Start, one nonzero port setup per transport, selector and
destination writes unchanged across nonfinal enables/disables, correct bytes
and logical routing, and retired leases for dormant products (including a fully
dormant transport). Final disable restores both destinations and the selector;
Control/manager teardown adds no Start/Stop. There is no new CTest registration
in the Aravis matrix: the complete, unsuppressed 13-target matrix checks the
expanded auxiliary runner as well as the prior fixed scenarios.

## Local regression runs

Implementation tested at `6127bc9e35d3f6b318480c2ff108ccf5992a10b8`, tree
`d41b86243332b6b057c3890063ae10811c645d40`. Debian 13 x86-64,
Linux 6.12.121, GCC 14.2, Clang 19.1.7. The focused prepared provider test
passed in all five SDK-free builds and the focused stock Aravis 0.8.36 run
passed 4/4 (`aravis_multistream_contract`, `aravis_selected_timing`,
`aravis_auxiliary_payload`, `aravis_product_image_fov`).
The stock Aravis Debug suite passed 87/87.

| SDK-free lane | Full run |
| --- | --- |
| GCC Debug | 73/74: unchanged `controlled_gvcp_loopback` thread-count assertion at `controlled_gvcp_tests.cpp:379` |
| GCC Release | 74/74 |
| Clang Debug | 74/74 |
| GCC ASan/UBSan | 73/74: unchanged `gvcp_single_owner` cancellation assertion at `gvcp_control_owner_tests.cpp:330`; no sanitizer diagnostic |
| GCC TSan | 73/74: unchanged `gvcp_single_owner` register-write assertion at `gvcp_control_owner_tests.cpp:354`; no sanitizer diagnostic |

The unchanged GVCP failures above are full-run failures, not clean suites.
Each failed test passed one isolated rerun. The relocated native installation
and common isolation runner passed with stock Aravis and separately staged
runtime, `BUILD_TESTING=OFF`, and the rebuilt Cognex module. The SDK-free
matched-profile and external-module contracts passed; the host and those Debug
modules used closure digest
`219b698686494098821c0a1b70367154d881be5b2e835605f12c54c66e704c28`.
The Doxygen 1.14.0 build and site checks passed with the existing GenTL
`with_registers` warning. Pinned upstream/JSON, proprietary-content,
MEL traceability and evidence-index checks also passed.

## Unsuppressed instrumented Aravis qualification

The first launch of the complete matrix overlapped the stock Aravis CTest
suite's UDP 3956 lock. Two targets (`aravis-gige-loopback-full` and
`aravis-multistream-contract`) did not launch; the result was 11/13, not a
passing matrix. The expanded auxiliary mode passed including its prepared
path marker, with no sanitizer diagnostic. For the complete rerun, the stock
suite and the first attempt were allowed to exit before starting the matrix.

The serialized run recorded commit `25b4d3660200e389cbdb4f6aa50fc4b6ba45a7db`,
tree `00c7c124e20147401e24b1fef7da3571153a87d4` (documentation-only changes
after the implementation above). Using the existing verified GCC 14.2
instrumented GLib 2.84.4 / Aravis 0.8.36 prefix, all **13/13** fixed targets,
including the prepared auxiliary marker, passed with **zero sanitizer
reports**. E3 retained 11/11 native child and 3/3 Python orchestration
records, the selected-timing analyzer passed, and process cleanup completed.
`instrumented_tsan_matrix.py verify` verified the sealed 137-file evidence
bundle; `MANIFEST.sha256` SHA-256:
`af64a50dde6121b09572387f3fbf9ddb9aa2563f6c0e6c1a7ec53bb354786757`.
No sanitizer suppressions were added. Hosted checks are tracked on
[PR #85](https://github.com/zackboll/ams-gra-gige-mel-provider/pull/85).