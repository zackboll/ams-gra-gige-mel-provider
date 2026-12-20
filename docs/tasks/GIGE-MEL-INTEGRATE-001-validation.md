# GIGE-MEL-INTEGRATE-001 — Validation record

Base main: `74da88832c249d5275664def9ebbcfa066cdb1e0`, tree
`125fab1c05ae0f42e4853d1705175e9240da1971`.

The pre-change rate-limited example was copied out of its source directory and
configured without `GIGE_MEL_SOURCE_ROOT`. CMake exited 1 at line 8:
`Set GIGE_MEL_SOURCE_ROOT to the matching provider checkout`. The same project
also listed provider implementation files and the private `src` include path.
The baseline log is retained under `build/integrate-001/baseline/`.

Qualification uses the stock checksum-pinned Aravis 0.8.36 runtime and a
controlled software fixture, not a physical Cognex or other camera. Its
ordinary provider must reject MEL Image publication without qualified
integration-start timing. DEPLOY-005 controlled delivery is separate evidence.

## Installed authoring and ordinary factory witness

`GigeMelProfileSDK` exports `gige_mel::profile_sdk`, an SDK-independent PIC
static support library, and installs the canonical matched C++ profile SPI.
The standalone example has one C++ file (56 nonblank lines); it specializes
model admission and the 25 Hz policy ceiling and uses common configuration,
preflight, readback and frame policy. Cognex uses the same authoring helper and
support archive without changing its profile behavior. Existing external
modules must be rebuilt against the new interface closure. This is not a
stable cross-toolchain or cross-version ABI.

The SDK-free and native relocation lanes built the copied example in a
Bubblewrap namespace that could not see the provider checkout or its build
tree. The installed headers and consuming compiler/build settings generated
the external identity independently. Compiler dependencies, CMake imports
and the module's ELF show no native SDK or MEL provider requirement for
authoring. The factory rejected independently built flag and header-closure
mismatches, a wrong selection ID and attempts to replace a built-in profile,
without fallback.

The test loaded the module by explicit selection through the relocated
ordinary Aravis MEL factory. The controlled device admitted the expected
model with legacy feature aliases, rejected the wrong model and enabled
trigger mode, and accepted a complete 20 Hz configuration with matching wire
and capability values. A 40 Hz request with changed ROI and exposure produced
**zero native writes**. A request for 1247 µs read back as 1240 µs and was
rejected rather than echoed; requesting 1240 µs succeeded. Native frames
arrived but produced no MEL Image callback and left consumer storage intact
under the unchanged production integration-start timestamp gate. A retained
detached channel pinned the runtime and module after manager and Control
retirement, without allowing acquisition. Final release retired native
acquisition, the receiver, device control and the mapped module.

## Qualification disposition

The [original full campaign record](GIGE-MEL-INTEGRATE-001-R1-validation.md#original-failure-and-corrective-design)
points to retained first-attempt evidence under `build/integrate-001/` and
remains **QUALIFICATION_FAILED**. The ordinary factory witness completed
(`INTEGRATE001_INSTALLED_FACTORY_COMPLETE`); four shared package-isolation
checks failed on SDK-independent text in the newly installed SPI.
The [corrective qualification](GIGE-MEL-INTEGRATE-001-R1-validation.md#corrective-qualification)
and [integrated ledger](GIGE-MEL-INTEGRATE-001-R1-validation.md#integrated-qualification-ledger)
record the independent R1 evidence under `build/integrate-001-r1/` and the
integrated **PASS**, without rerunning unaffected executable tests. Neither
record qualifies physical cameras or production MEL Image delivery.

The MEL inventory is unchanged: 94 applicable, 31 generic, 8 delegated,
19 partial, 26 deliberately stubbed, 10 unimplemented. Functional completeness
is **39/94 (41.5%)** and surface completeness is **65/94 (69.1%)**. The task's
completeness delta is zero.