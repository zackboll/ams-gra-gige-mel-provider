# GIGE-MEL-DOC-INTEGRATOR — Validation record

## Baseline, evidence and first attempt

Starting main: commit `61189c8acea49372a25d9c1c56097cc2abf05693`, tree
`7110e87afdc349b2ec298bd5cb8e55d470ad6cc2`. This is the merge of
[PR #96](https://github.com/zackboll/ams-gra-gige-mel-provider/pull/96)
including R1–R3. See the [design record](GIGE-MEL-DOC-INTEGRATOR-design.md)
for the documentation split and acceptance criteria.

First candidate: commit `9a9bacbe83747377c4c3e13e60137e06e17a0096`, tree
`cf9689bf9627ba5ec1709cb5005f94cc85a4bfdf`. The bounded campaign retained its
stdout/stderr, per-gate exits, and before/after source identities under
`build/doc-integrator/candidate/` in the dedicated worktree. The original
campaign ended with `TERMINAL_QUALIFICATION_EXIT=1`. Only documentation
generation/validation failed: `Homepage must lead with the quick start,
consumer guide and current status`. The correction puts the new direct guide
link after those three links and leaves the validator unchanged. The one
Doxygen warning matches the [known baseline](../documentation-warnings.md).
The original `docs.log`, `docs.exit`, `terminal.txt` and generated output are
retained; the original verdict is not rewritten.

The navigation correction (`75bb127c86b4363c0037f5f904057fd9038bc994`, tree
`223e1239615657b4ea33d92fe5f310982da7e791`) passed links and integrity, including
the cached Aravis source archive checksum against the pin, but failed the
corrected site's documentation gate: `md_docs_2camera-profile-tutorial.html:
no navigation to api_extensions.html`. The walkthrough restores the required
C++ reference link. `build/doc-integrator/nav-correction/` retains this second
attempt, including its terminal failure; neither validator was changed.

The C++ reference correction (`2f1b23f574bb54663ad1020ff3b479f446ea78f7`, tree
`b0b72a6d379253d6c3c176fee208ec0bda78c108`) passed that navigation check but
exposed the next missing tutorial cross-link, to the SDK-free qualification
evidence. The walkthrough restores both required evidence-tier links. The
failed documentation log and passing link/integrity logs are retained under
`build/doc-integrator/qualified/` (the attempt's label, not a passing verdict).

## Qualified candidate and delivery

Qualified candidate: commit `abb452b8731aaf3df40cc78f9af3a3d87f9d6696`, tree
`858ed2f775822bd8a968945ef8b3b7a5f81a9901`. The corrected documentation scope
passed Doxygen 1.14.0 (`cmake --build … --target docs`), site validation, and
522 edited Markdown relative path/fragment checks. The integrity lane passed
MEL completeness/traceability (including the pinned upstream checkouts and
negative controls), evidence index, upstream and JSON files, cached Aravis
source archive checksum, proprietary history and whitespace checks. Logs and
`TERMINAL_QUALIFICATION_EXIT=0` are under `build/doc-integrator/corrected-site/`.

The executable witnesses below carry forward unchanged. The explicit
`build/doc-integrator/affected-input-audit.log` compares each candidate to the
tested executable inputs, and compares the installed traceability report byte
for byte. No validation or sanitizer configuration was altered. The guide
replaces the internal-selector workflow with installed SDK/factory instructions,
the tutorial walks the existing demo and Cognex policy, and the README,
generated navigation and reference pages point to those canonical documents.

The delivery commit adds this result and marks the documentation backlog item
complete. Its exact commit/tree (which cannot be recorded inside that same Git
tree) are recorded with the PR and in `build/doc-integrator/delivered-source.txt`;
the exact-HEAD docs and integrity logs are under `build/doc-integrator/delivery/`.
Hosted CI is a separate PR check, not local qualification evidence.

## Executable witnesses

All rows below passed on the first attempt on the candidate above. GCC 14.2.0,
CMake 3.31.6 and Ninja on Debian 13 x86-64; SDK-free Debug and stock Aravis 0.8.36
Release; no sanitizers, physical interfaces, Pleora runtime or qualification
factory. Retained scratch: `/tmp/gige-mel-doc-integrator.Js7b3z` (external to
the repository and build, as required by the isolation harness).

| Gate | Result and evidence under `build/doc-integrator/candidate/` |
| --- | --- |
| Relocated SDK-free authoring | `sdk.log`, exit 0. Fresh SDK-free install and `qualify_native_install.py --profile-sdk-only`: copied standalone configured and linked in bubblewrap with the checkout/build invisible and no camera SDK. |
| Relocated ordinary native factory | `native.log`, exit 0. Fresh stock Release build of `gige_mel_provider`, `gige_mel_provider_native` and `gige_mel_cognex_profile`. `qualify_native_install.py --installed-profile --agreement-admission --timestamp-blocker` in a loopback-only network namespace, using the independently provisioned runtime path. `INTEGRATE001_INSTALLED_FACTORY_COMPLETE` and `DEPLOY003_NATIVE_FACTORY_ADMISSION_COMPLETE` emitted. Explicit selection and no fallback, legacy aliases, wrong model/trigger rejection, 40 Hz rejected before setters, 20 Hz admitted, 1247 µs request quantized to 1240 µs and rejected on actual readback, retirement with a retained channel. |
| Archive/module identity | `native.log`: matching installed archive linked and module admitted; wrong GCC ABI flag, Debug/Release, altered header closure and missing archive marker all rejected at the link check. Stale/wrong-ID modules and missing runtime rejected by their existing loader paths. |
| Fail-closed timestamps | `native.log`: `DEPLOY004_TIMESTAMP_BLOCKER_CONFIRMED` with four blocker observations. In the installed example witness native frames were acquired, but there were zero deliveries and unchanged sentinel bytes in consumer storage. No test-generated time entered the ordinary factory. |
| Commands as documented | `literal.log`, exit 0. Copied both examples; the guide's CMake configure/build/install and `nm -D` / `readelf -h -d` steps ran against the relocated Release prefix. Edited only the deployment module path in the copied JSON; launched `capture_dynamic … demo-camera offline` with `GIGE_MEL_DEPLOYMENT_CONFIG` and external SDK runtime. It selected Manager, Control and Buffer without init or capability queries. |
| Installed consumer/package isolation | `isolation.log`, exit 0: `verify_package_isolation.py` on both the relocated SDK-free prefix and fresh native-build common component, including independently built/run `tests/install_consumer`. The unchanged R2 adapter binary was used for the verifier's `ldd` SDK positive control. Native harness separately verified relocation, loaded identities and missing-runtime failure. |
| Initial integrity and source links | `links.log` and `integrity.log`, exit 0: 320 repository-relative Markdown references/fragments; upstream, JSON, proprietary history, whitespace, traceability, completeness and evidence-index validators. |

## Applicability and remaining limits

Executable, installed interface/archive/build, deployment parser/schema,
dependency, test/harness and sanitizer inputs did not change. The install copies
documentation, so package isolation was checked and the installed traceability
evidence was confirmed unchanged. No historical full sanitizer campaign was
rerun. This validation does not exercise Pleora, physical camera contact,
real detector metadata or optional hardware-specific companions, nor positive
production Image delivery or physical restart. Controlled retirement and
test-generated timestamp evidence are not physical qualification. Production
integration-start remains [GIGE-MEL-REF-TIME](../mel-completion-backlog.md#gige-mel-ref-time--reference-integration-start-mapping-and-factory-delivery).

**Exact MEL completeness delta: zero.** 94 applicable, 31 generic,
8 delegated, 19 partial, 26 stubbed and 10 missing; functional 39/94 (41.5%),
surface 65/94 (69.1%). The operation assessments and scope have not changed.