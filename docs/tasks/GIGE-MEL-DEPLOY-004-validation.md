# GIGE-MEL-DEPLOY-004 validation: native Image delivery blocked

[Design](GIGE-MEL-DEPLOY-004-design.md)

**Disposition: NATIVE_DELIVERY_BLOCKED.** Actual native acquisition reaches
the provider through the exported factories; no Image is published. Neither
agreement admission nor successful receiver activation is delivery evidence.

## Baseline and controlled observation

Fetched `origin/main` at PR #89 merge `6582949ad1146780b2053e1b3679d595f96a98e8`,
tree `e1001d8d3566c1f9271b19b48822487176342edd`. The task identifier was unused.
The initial Debug probe used the retained QA-005-R2 binaries built from
`3e3b4794526df218b0336bc59955ebfa8640977d`, tree
`09f4749002c2cfe940fb797769fbc8abab4934c1`; only documentation differs from the
merge. GCC 14.2.0, stock Aravis 0.8.36, controlled GVCP/GVSP in a fresh Linux
network namespace with only `lo` up. No physical camera was contacted.

| Profile and active native transport | Wire blocks emitted | Leases rejected by MEL | Image callbacks |
| --- | ---: | ---: | ---: |
| v3 `controlled_two_gvsp_v1`, transport 0 (100 and 300) | 4 | 8 | 0 |
| v3 `controlled_two_gvsp_v1`, transport 1 (200) | 8 | 8 | 0 |
| v2 `controlled_mono16_gvsp_v1`, transport 0 (100) | 8 | 8 | 0 |
| v2 `controlled_mono16_gvsp_v1`, transport 1 (200) | 8 | 8 | 0 |

The inactive receiver emitted no blocks. The observed rejection came from the
MEL frame gate, not from application-buffer exhaustion or a terminal worker
fault. All destinations retained their sentinel; unregister, detach, one
acknowledged Start and Stop per run, destination restoration and control
release completed. Both fixture instances retired, and all fixture sockets
could be rebound. Counts are observations, not cadence assertions.

The first relocated Release and instrumented TSan probes produced the same
four observations. Both used the unchanged provider implementation from
`3e3b479`. For Release the consumer used the relocated package headers;
`LD_DEBUG` identified the relocated native DSO, the separately copied stock
Aravis and both newly matched Release modules built outside the install, not
the build-tree provider or profile. For TSan the consumer was instrumented
alongside the retained instrumented provider and matched modules. Loader logs
show Aravis 0.8.36 and GLib/GIO/GObject/GModule 2.84.4 from the instrumented
prefix. Both probes exited 0, with no TSan report and no suppressions. These
are blocker probes, not delivery runs or additions to the sealed matrix.

## Focused regression and harness correction

The first committed reproducer was `5987f4585aa8dd557f1f7bea4167629e305c31c2`,
tree `52a158adfdb61fc2c6b6ae7ca175a5d300924d76`. Its clean-worktree diagnostics,
documentation, dependency and traceability checks, 174 guard tests, and the
recheck of the prior 14-target matrix's 143-file manifest passed. The unchanged
stock Debug `aravis_auxiliary_payload` and `native_deployment_image_agreements`
targets passed 2/2 using the retained QA-005-R2 build. The former tests native
source payloads and virtual-clock publication; the latter tests admission and
agreement negatives only.

The first ASan/UBSan probe of `5987f45` reproduced the rejection but failed at
process exit: LeakSanitizer reported 1,485 bytes in 33 allocations with GLib
allocation frames. The failed log and exit are retained at
`build/deploy-004/committed/logs/asan.log` and `asan.exit`. A harness-only
correction calls the pinned SDK's documented `arv_shutdown()` in this exclusive
process, after all MEL objects and fixtures have retired and before unloading
the SDK. The same ASan provider and matched modules with the corrected consumer
reproduced all four cases and exited without a sanitizer report, with leak
detection still enabled. This tests process-global SDK cleanup, not a new
provider shutdown policy. The comparison log is under
`build/deploy-004/correction/`.

## Reproduce

Use the standalone source at `tests/repro/native_factory_image_timestamp`.
Build it against an installed provider's headers, passing that installation
prefix with `CMAKE_PREFIX_PATH`. It links to neither provider nor SDK. Supply
absolute paths for the native provider, its matched controlled module directory
(the native test build's `controlled-profiles` or separately built by
`tests/controlled_profile_module`), and the intended Aravis SONAME file. The
probe verifies the mapped files, and confines Aravis discovery to `lo`.
Serialize runs and use a fresh loopback-only network namespace, for example:

```sh
unshare -Urn sh -ec 'ip link set lo up; exec "$@"' launch \
  env LD_LIBRARY_PATH="$aravis_libdir" timeout --kill-after=5s 60s \
  "$repro_build/native_factory_image_timestamp_repro" \
  "$provider_dso" "$matched_module_dir" "$aravis_libdir/libaravis-0.8.so.0"
```

Expected: four `BLOCKER OBSERVED` lines and one
`DEPLOY004_TIMESTAMP_BLOCKER_CONFIRMED (no Image delivery)` line. Exit 0 means
the blocker was reproduced, not that delivery passed. Local development logs
are retained under `build/deploy-004/feasibility/`.

## Unqualified outcomes

No accepted native callback, bit-exact native-factory payload, held-buffer
reuse, independent delivery enable/disable, integer-only Image delivery, or
relocated Image delivery is claimed. DEPLOY-003 and DEPLOY-003-R1 remain
admission records. The minimum first-attempt counts and negative controls for
**delivery** cannot be satisfied. There is no new matrix or CTest entry, and no
change to the existing admission target, supervision or sanitizer policies.
No production timestamp, configured cadence, stopped-only native retirement,
vendor raw header, Pleora or physical detector qualification is implied.