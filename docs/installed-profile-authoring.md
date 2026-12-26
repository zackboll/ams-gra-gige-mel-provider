# Integrate an External GenICam/GigE Camera

Start with the built-in monochrome policy. If it fits, select it in deployment
configuration and write **no C++**. If it doesn't, use the installed
`GigeMelProfileSDK` to supply only the missing camera policy. You do not need to
rebuild the provider, copy its internals, or contribute your camera code upstream.

1. [Choose an integration route](#1-choose-an-integration-route)
2. [Collect camera facts](#2-collect-camera-facts)
3. [Install and build with the matched SDK](#3-install-and-build-with-the-matched-sdk)
4. [Select the profile through the native factory](#4-select-the-profile-through-the-native-factory)
5. [Use the MEL behavior already provided](#5-use-the-mel-behavior-already-provided)
6. [Add optional behavior only when needed](#6-add-optional-behavior-only-when-needed)
7. [Qualify in stages](#7-qualify-in-stages)
8. [Troubleshoot without bypassing validation](#8-troubleshoot-without-bypassing-validation)

## 1. Choose an integration route

| If your camera needs… | Use… |
| --- | --- |
| The existing adapter's single-image monochrome path, manual exposure, integer-Hz rate control and untriggered `Continuous` acquisition | The built-in `mono_free_running_v1` with a compiled `aravis` or `pleora` backend and its exact `device_id`. Omit `profile_module`. See [deployment configuration](deployment-configuration.md) and the [monochrome contract](camera-profile-authoring.md#reusing-the-monochrome-defaults) for admitted layouts. The built-in policy tries `AcquisitionFrameRate` then `AcquisitionFrameRateAbs`, and `ExposureTime` then `ExposureTimeAbs`, advancing only on confirmed absence. |
| Different device admission, alias/units, rate/ROI policy or frame admission, but the same transport and ownership model | A small matched module based on the [standalone example](../examples/installed_camera_profile/README.md). Derive from the monochrome state where its assumptions hold; replace only the policy that differs. |
| Fixed multiple Image products, independent timing or source-backed optional metadata | A specialized profile using the [existing extension points](#6-add-optional-behavior-only-when-needed), only where the selected adapter can execute them. |
| A different transport/SDK, control or buffer ownership model, or native operations the typed SPI and adapter cannot express | A [backend adapter](backend-authoring.md) using installed `ICameraBackend`, `ICameraDevice`, `IFrameStream` and `make_api_manager`. This is source-level embedding, not an arbitrary backend plug-in for the ordinary native factory. |

**Deployment** binds the instance, backend, exact device ID, policy and any
supported publication agreements. It is not a GenICam feature map or a script to
change acquisition modes. **Profile** code interprets device facts and admits
configurations/frames. The **backend** owns SDK objects, native control,
transport, receivers, leases and cancellation. The **provider** owns the MEL
objects, routing, commands, callbacks and host buffers. See the
[responsibility matrix](camera-integration-boundary.md) for the detailed split.

Keep proprietary detector interfaces and camera implementations in the external
repository. Consume the installed SDK; do not copy provider internals. Do not
commit proprietary SDKs, documents, detector details or private configuration
artifacts here. Neither a proprietary detector interface nor an auxiliary raw16
product is required for an ordinary integration.

## 2. Collect camera facts

Record facts against a particular model, firmware, adapter/SDK and native mode.
Mark an unknown as unknown; don't infer support from an enum name or a fixture.

| Needed for | Collect before admitting the corresponding scope |
| --- | --- |
| Device admission | Manufacturer, model, supported firmware revisions and exact adapter device ID. Record native ownership, how control loss is detected, and what happens on stop, disconnect and retirement. |
| Configuration and preflight | GenICam feature names/aliases, types and access; sensor and ROI size/offset constraints, increments and dependencies; frame-rate and exposure ranges, increments, units and enable/auto states; actual trigger selector, trigger mode and acquisition mode. Record what is set outside MEL versus writable through the typed SPI. |
| Image acquisition | Actual format identity, storage and significant bits, packing/alignment, byte order, stride/padding and received extent. Map each physical transport receiver to its logical Image product(s); for a simple camera record the singleton. |
| Production MEL Image delivery | Authoritative integration-start event and clock domain, tick-to-time and epoch mapping, synchronization when claimed, wrap/reset behavior and continuity. Until established, native receipt is not MEL Image delivery. |
| Optional capabilities only | Real optics and calibration provenance, navigation receipt/handling, LOS or other source-specific facts. Do not advertise or implement optional features with invented data. |

## 3. Install and build with the matched SDK

On Linux x86-64 use CMake 3.24+, a single-config generator (e.g. Ninja), GCC or
Clang with libstdc++, and C++20. Obtain the normal runtime/development install
from your provider packager, plus the **optional native factory** built with
the intended adapter. If producing the install yourself, use the
[native deployment build recipe](native-deployment.md#reproducible-synthetic-and-offline-example-aravis).
After building, a `lib`-layout install uses these steps (substitute your paths):

```sh
cmake --install /absolute/provider-build --prefix /absolute/provider-prefix
cmake --install /absolute/provider-build --prefix /absolute/provider-prefix --component NativeFactory
```

The default install contains the SDK config under `lib/cmake/GigeMelProfileSDK`,
`lib/libgige_mel_profile_sdk.a`, and headers including `include/gige_mel/profile/`.
An SDK-free provider install is sufficient for compiling and linking a module
against its own matching archive. **To deploy, use the development package
matching the native provider you will load.** Neither a provider checkout nor
MEL headers nor camera SDK headers/libraries are build inputs for the module.
The native provider at runtime still needs its separately provisioned
[SDK libraries](native-deployment.md#external-runtime-prerequisites).

Copy the [standalone example directory](../examples/installed_camera_profile/README.md)
(`examples/installed_camera_profile/`) from the matching source revision to
your repository. The package installs the SDK, not the example source.
Once copied, it builds without a provider checkout. Its
[CMakeLists.txt](../examples/installed_camera_profile/CMakeLists.txt) calls
`find_package(GigeMelProfileSDK CONFIG REQUIRED)`, declares the `MODULE` target
`demo_mono_profile`, and calls `gige_mel_configure_profile_module(demo_mono_profile)`.
The helper links `gige_mel::profile_sdk` privately, compiles the archive identity
reference and generates the module's own `profile_build_identity.hpp`. The
example keeps the ELF export map and `LINKER:-z,defs` on the target. For a
matching `/usr/bin/g++` Release package with default flags and no sanitizers:

```sh
cmake -S /absolute/profile-source -B /absolute/profile-build -G Ninja \
  -DCMAKE_PREFIX_PATH=/absolute/provider-prefix -DCMAKE_CXX_COMPILER=/usr/bin/g++ \
  -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_LIBDIR=lib
cmake --build /absolute/profile-build --parallel 2
cmake --install /absolute/profile-build --prefix /absolute/module-prefix
nm -D --defined-only /absolute/profile-build/libdemo_mono_profile.so
readelf -h -d /absolute/profile-build/libdemo_mono_profile.so
```

Expect only `gige_mel_camera_profile_module_v1` among defined dynamic exports,
an x86-64 ELF shared object, no `RPATH`/`RUNPATH` or `NODELETE`, and no provider
or camera SDK in `NEEDED`. System and C++ runtime dependencies are expected.

### Match all three participants

| Participant | What must agree |
| --- | --- |
| Ordinary native provider | Its compiled identity is authoritative at load time. A successful module build against a different installation doesn't prove this provider will admit it. |
| Installed `gige_mel::profile_sdk` | The PIC static archive is linked into the module. Its compiled hidden `require_matching_profile_archive` specialization must resolve the module's reference at link time, even if CMake imported an archive via configuration fallback. |
| External module | The helper hashes the actual installed transitive interface-header closure and uses the module's own compilation settings. The discovery descriptor uses this generated `GIGE_MEL_PROFILE_BUILD_ID`; the loader checks version, descriptor, identity and backend compatibility, and checks the factory object's exact ID against the descriptor. |

Match compiler identity/version, target, C++20 mode, `CMAKE_BUILD_TYPE`,
`CMAKE_CXX_FLAGS` and its configuration-specific variant, libstdc++ build and
ABI/debug settings, `GIGE_MEL_SANITIZERS` (and runtime), and other ABI-affecting
options across all three. Request the producer build settings rather than
guessing. Use the matching unmodified installed headers and archive; rebuild
modules made before INTEGRATE-001. A prefix may move, but this is **not a stable
cross-toolchain C++ ABI**: C linkage is only for discovery. Load trusted code
only; descriptor checks neither authenticate nor sandbox a module.

## 4. Select the profile through the native factory

The [example deployment file](../examples/installed_camera_profile/deployment.json)
uses schema `gige-mel.deployment` version 2, with these instance fields:

| Field | Standalone example |
| --- | --- |
| `instance` | `demo-camera` — exact name passed to the MEL factories |
| `backend` | `aravis` — compiled into the native provider and allowed by the descriptor |
| `device_id` | `ProjectFixture-InstalledProfileDemo-MSTREAM003` — fixture-only exact Aravis ID; use the exact ID in the selected adapter's namespace for a real deployment |
| `profile` | `demo_mono_profile_v1` — same ID as the descriptor and `ICameraProfile::id()` |
| `profile_module` | `/absolute/module-prefix/lib/gige-mel/profiles/libdemo_mono_profile.so` — replace with your actual installed absolute path |

Export `GIGE_MEL_DEPLOYMENT_CONFIG` with the absolute path to the edited file.
Load `/absolute/provider-prefix/lib/libgige_mel_provider_native.so`, call
`getAPI_Manager("demo-camera")` and request `Control` for that same instance.
Explicit selection loads and validates the module without discovering or opening
a camera. The adapter opens the exact device and calls profile admission at
`Control::init`. No module scan, implicit fallback or camera configuration is
performed by selection. The SDK-free factory cannot select this native module.

You can verify selection without hardware using the separate
[installed MEL consumer](../examples/installed_consumer/README.md). Copy
`examples/installed_consumer/` to `/absolute/consumer-source`; after preparing
the edited deployment file and the external SDK runtime environment:

```sh
cmake -S /absolute/consumer-source -B /absolute/consumer-build -G Ninja \
  -DCMAKE_PREFIX_PATH=/absolute/provider-prefix -DGIGE_MEL_DYNAMIC_ONLY=ON
cmake --build /absolute/consumer-build --parallel 2 --target capture_dynamic
export GIGE_MEL_DEPLOYMENT_CONFIG=/absolute/profile-source/deployment.json
/absolute/consumer-build/capture_dynamic \
  /absolute/provider-prefix/lib/libgige_mel_provider_native.so demo-camera offline
```

`offline` deliberately does not call `Control::init`. The demo is a profile
module, not an executable or a real-camera policy. Run its open/apply/acquisition
witness through the [controlled harness](#7-qualify-in-stages) instead. See the
[minimal profile walkthrough](camera-profile-tutorial.md) for what to change,
including how the discovery descriptor registers the policy without private APIs.

## 5. Use the MEL behavior already provided

Use the [completeness dashboard](mel-completeness.md) and its
[operation inventory](mel-traceability-evidence.md) for classifications and
evidence limits. The reusable behavior below does not upgrade any row or mean
all operations on a named interface are supported.

| MEL responsibility reused by a camera | Boundary and limits |
| --- | --- |
| Manager and Control lifetime | The provider owns instance/handle affinity and lifecycle; device open/admission, control loss and native execution come from the adapter/profile. |
| Channel attachment and enable/disable | The provider validates channel/listener, routes admitted products, and coordinates enable, disable and detach. Source-dependent channels or requests do not become available just because a device opens. |
| Image buffers | The backend retires native receivers and retains source storage while leased. The provider validates and copies accepted frames into registered consumer Host memory. Held bytes are not overwritten until explicit `Buffer::release()`; detach or unregister is not release. See the [Host buffer contract](implementation-profile.md#registered-host-memory-and-release). |
| Configuration responses | The profile supplies full writes and actual readback or an error. The provider preserves command-ID correlation, result routing and callback retirement; camera policy doesn't receive MEL IDs or execute MEL callbacks. See [ordering](configuration.md#configuration-response-ordering). |
| Health and errors | Common Health reports supported software observations and lifecycle/errors, not made-up detector BIT or telemetry. Preserve native error codes and context; the provider maps backend errors and exposes its supported results and diagnostics. See [Health](health-status.md) and [unsupported surfaces](implementation-profile.md#unsupported-surfaces-and-diagnostics). |
| Instrumentation | No channel, advertisement or profile/backend companion. Use `provider_statistics` for provider diagnostics, not as a MEL Instrumentation report. See the [contract audit](tasks/GIGE-MEL-SURFACE-INSTR-design.md). |
| Scheduling | Common typed admission, rejection and acknowledgement correlation are reusable; unsupported operations don't call a source. The only positive execution profile is a recording executor, not generic camera tasking. See [Scheduling](task-scheduling-provider.md). |
| Callback retirement | The provider owns reservation, reentry handling and drain across disable/detach/Control retirement; the adapter handles native stop and receive wakeup. Keep listeners and consumer storage live as required by the [shutdown contract](implementation-profile.md#callbacks-threads-and-shutdown). |

Distinguish a failed access or invalid request from an unavailable operation.
Use `Result`/`Status` with the actual failure in the SPI and omit unavailable
capabilities. MEL uses its existing result/future/ack contracts (e.g.
`Return::NotSupported` for admitted non-buffering channel buffer operations),
not fake success, guessed metadata or an unsupported result for every error.

### Device diagnostics are not inferred

Health scheduling, reporting, software BIT and subsystem correlation are shared
provider functions; ordinary camera profiles need no Health-specific code. There
is no installed diagnostic companion to implement today. A device that opens,
has valid configuration, or passes software BIT is not thereby reachable or
healthy. Hardware BIT, local-function status, discrete status, security audits
and NUC temperature are not supplied by this profile. A future optional source
must provide genuine, bounded observations with explicit validity, freshness,
identity, and retirement; the provider, not the profile, constructs MEL values.
See the [camera responsibility boundary](camera-integration-boundary.md#health-and-device-diagnostics).

## 6. Add optional behavior only when needed

### Static Image defect facts (source-level embedding)

When supplying an opened device for a fixed Image topology, implement the
optional `IStaticDefectListSource` alongside `ICameraDevice` from the installed
`gige_mel/static_defect_list.hpp`. Explicitly select that backend in the
source-level manager composition. Native Aravis/Pleora profile-module state is
not a `ICameraDevice`: it is not forwarded for this companion. Do not add MEL
code to the adapter to emulate the companion. See the SDK-free
[source fixture](../tests/install_static_defects/profile.cpp) and
[fixed-product contract](implementation-profile.md#fixed-product-static-defect-lists).

Select calibration for the exact opened device, product, geometry and
configuration. Return a stable read-only view of the ordered pixel facts from
the opened device; the provider copies it once at admission. Report `unknown`
when provenance or applicability is missing. `known_empty` explicitly asserts
that the raster has no known defects from the qualified source; an empty list
alone does not assert that. No SDK, MEL payload construction, callback or
synchronization is required in the companion. Rebuild installed profile archives,
modules and hosts against the matched interface closure; this is not a stable
cross-version or cross-toolchain C++ ABI.

The [authoring contract](camera-profile-authoring.md) defines ownership and API
details. These are existing seams, not a checklist of features every device owes:

| Need and interface | Already handled | Supply and fail closed |
| --- | --- | --- |
| Camera-specific configuration: [`ICameraProfileState`](../include/gige_mel/profile/camera_profile.hpp) and [`IDeviceFeatures`](../include/gige_mel/profile/device_features.hpp) | Adapter serializes typed calls and checks native access; provider handles MEL command/response. The monochrome state supplies ordered writes and fresh readback. | Supply only differing admission, semantics and ordering; use guards, native units and actual values. Try aliases only on confirmed absence. Report invalid facts/partial effects; no rollback or implicit trigger/format change. |
| Multiple transport receivers or fixed Image products: `native_image_plan()` and `verify_native_image()` on [`ICameraProfileState`](../include/gige_mel/profile/camera_profile.hpp), [`NativeImageTransport` / `NativeImageComponent`](../include/gige_mel/profile/frame_policy.hpp) | Supported adapters execute checked selection/acquisition; the provider discovers logical products and routes each independently, not by receiver order. No plan keeps the legacy singleton path. | Declare fixed channel/source-to-product mapping, component identity, layout, capacities and native extents; verify the selected transport read-only. Declare live select/join/retire only when qualified for that adapter. Reject unknown or inconsistent plans, and do not assume adapters support arbitrary multipart layouts or lifecycle combinations. See [fixed products](implementation-profile.md#fixed-image-products-under-one-control-gige-mel-mstream-002). |
| Float32 per-product publication: [`ImageProductDescriptor`](../include/gige_mel/backend.hpp) and deployment v3 `image_agreements` | The provider checks the exact discovered Float32 product set at Control init, then checks frames against admitted layout and copies them. | Supply proven native little-endian binary32 identity/layout and list each actual Float32 `product_id` with `representation: "ieee754_binary32_le"`. Missing, extra, or incompatible agreements fail; do not list integer products. Use the [v3 contract](deployment-configuration.md#schema-version-3); the agreement cannot reinterpret a native format. |
| Writable multi-product timing on a fixed multi-transport topology: [`IProfileImageTiming`](../include/gige_mel/profile/image_timing.hpp), exposed by a supporting device through [`IMultiImageTimingConfiguration`](../include/gige_mel/backend.hpp) | Adapter supplies borrowed guarded access and transport selection where supported; provider handles the [stopped-state ConfigSet](configuration.md#multi-image-timing-schema-version-1) and readback. No companion keeps fixed timing. | Declare `fixed`, `device`, `transport` or `product` scope independently for rate and exposure, with units and sharing; implement complete fresh snapshots, guarded writes and relationship checks. Report invalid or unavailable timing; never synthesize readback or independent rates from shared controls. |
| Field of view: [`IProfileProductImageFieldOfView` / `IProfileImageFieldOfView`](../include/gige_mel/profile/image_field_of_view.hpp) | Provider validates and freezes the angles per subscription. Product-aware handling takes precedence over the legacy companion. | Use an immutable deployment-specific optics model and actual ROI. Explicit product absence can allow supported pitch approximation; an unknown product, missing required model or invalid result is an error, not fallback. No inferred calibration or LOS. |
| Navigation: [`IProfileNavigationHandler`](../include/gige_mel/profile/navigation_handler.hpp); backend [`INavigationSink`](../include/gige_mel/backend.hpp) when actually supported | [Generic receipt](navigation-reception.md) validates, retains and acknowledges on each eligible logical Image attachment; fixed products need no camera-specific code for receipt. Legacy Image forwards if the device exposes a sink. Fixed Image rejects with a device-wide sink because the sink has no product identity. | Implement only real camera-specific preparation if needed. Qualify device transport/acceptance separately; the profile bridge is not a production transport. Neither receipt nor sink acceptance proves detector processing or supplies frame-associated navigation, inertial state or integration-start time. |
| Integration-start provenance: [`FrameDescriptor::timestamp` / `FrameTimestamp`](../include/gige_mel/backend.hpp) in the backend, **not** a profile override | Provider checks validity, `integration_start`, declared/configured domain and continuity; regression or clock-generation change after admission faults the applicable route. | Establish event, units/epoch/domain and reset/wrap/invalidation behavior before marking a timestamp valid. Current production Aravis/Pleora frames lack qualified time; keep them invalid. Host receipt, numeric SDK timestamps, test clocks and changing `timestamp_domain` are not qualification. |

Use the [reference provenance audit](tasks/GIGE-MEL-REF-TIME-design.md) as an
evidence checklist: obtain model-, firmware- and mode-specific event semantics,
prove association with the exact frame and SDK path (including every fallback),
check the conversion and counter lifecycle, and agree the domain with the Skill.
An independently qualified backend can supply these facts through the existing
lease contract without reimplementing MEL publication. A profile alone cannot
promote a numeric SDK getter or substitute exposure configuration for event time.

If a target Skill needs Instrumentation, establish what it records and how the
Skill consumes the result with the upstream/profile authority before proposing
a source. Bring documented per-level behavior, report field meanings and
native observation provenance (including absence and clock semantics). The
common provider should own MEL admission, dispatch and retirement; do not copy
its channel code or extend the matched module SPI to supply placeholder reports.

Track has no installed source contract. The [mission-channel audit](tasks/GIGE-MEL-SURFACE-MISSION-design.md)
identifies the workflow and source facts needed before adding one. An adapter
that already produces a qualified Stack can use the existing source-level
`IStackedImageSource` companion; see the [Stack contract](stacked-image-provider.md).
Neither a matched profile nor a multi-product Image plan implies Stack or Track
support. Keep formation and mission data in the external adapter and leave
MEL discovery, attachment and retirement to the provider.

## 7. Qualify in stages

Keep exact build/SDK identities, input configuration and observed results for
each adapter/model/firmware combination. Stop at the first failed stage and
retain its evidence; later fixtures cannot discharge an earlier physical gate.

| Stage | Evidence needed before moving on |
| --- | --- |
| 1. SDK-free compilation | Build the copied standalone profile against a relocated development prefix with no camera SDK or provider source visible. |
| 2. Matched archive and module | Verify ELF and archive match, explicit ordinary factory selection and rejection of incompatible archives/modules. Selection alone is offline. |
| 3. Identity and capability admission | Explicitly init the controlled device. Reject wrong identity, feature/type/access and trigger/mode inputs without writes to make them pass. |
| 4. Configuration and actual readback | Full requests, policy rejection before writes, native constraints and quantization. The demo fixture accepts 20 Hz with matching readback, rejects 40 Hz before writes and demonstrates a quantized exposure failing MEL request agreement. |
| 5. Native acquisition and retirement | Receive real native leases on the controlled transport, verify frame layout/extent, wakeup on stop, and byte lifetime through retirement. Native receive is not proof of MEL publication. |
| 6. Authoritative integration-start admission | Independently establish the physical event and clock mapping before enabling production delivery. The ordinary fixture expects rejection with unchanged consumer storage, not a timestamp workaround. |
| 7. MEL Image delivery | Verify callbacks, metadata, copy and release. Test-generated time can validate controlled delivery mechanics only; production success requires the qualified source from stage 6. |
| 8. Restart and repeated lifecycle | Repeat init/run/disable/detach/close with held buffers and retained handles, full pool/fault cases and an actual restart; ensure stale frames and callbacks do not cross generations. Controlled retirement is not a physical restart verdict. |
| 9. Physical qualification | With owner authorization, record exact firmware/SDK, settings, format, topology, loss, timing and failure/restart results on hardware. Snapshot initial state, restore and independently verify it. Do not enumerate or access hardware during offline validation. |

Maintainers can reproduce the existing **no-camera** witnesses from a provider
checkout with CMake/Ninja, system tools, bubblewrap and user namespaces enabled.
Build the [SDK-free provider](../README.md#sdk-free-quick-start) and the Release
native Aravis provider using the [native recipe](native-deployment.md#reproducible-synthetic-and-offline-example-aravis).
Use the actual build paths, separately provisioned Aravis runtime and new work
directories (`--work` retains artifacts). The native run below enables loopback
only; it uses the ordinary factory, not a qualification-time factory:

```sh
python3 -B scripts/qualify_native_install.py --build /absolute/sdk-free-build \
  --profile-sdk-only --work /absolute/new-sdk-free-witness
unshare -Urn sh -ec 'ip link set lo up; exec "$@"' profile-witness \
  python3 -B scripts/qualify_native_install.py --build /absolute/native-build \
  --aravis-library /absolute/aravis-runtime/libaravis-0.8.so.0 \
  --installed-profile --agreement-admission --timestamp-blocker \
  --work /absolute/new-native-witness
```

The native witness must complete with `INTEGRATE001_INSTALLED_FACTORY_COMPLETE`
and exit zero; expected negative controls include incompatible links and a
publication rejection despite controlled native acquisition. Compare the
[DOC-INTEGRATOR validation record](tasks/GIGE-MEL-DOC-INTEGRATOR-validation.md)
and [evidence index](qualification-evidence.md) before inferring any stronger
claim. The [Cognex case study](camera-profile-tutorial.md#cognex-cic-5000r-case-study)
separates fixture results and historical capture from `GIGE-MEL-REF-TIME`, the
outstanding production integration-start and ordinary-factory delivery work.

## 8. Troubleshoot without bypassing validation

| Symptom | Likely cause | What to check |
| --- | --- | --- |
| `GigeMelProfileSDK` not found | Wrong prefix or missing development install | Inspect `CMAKE_PREFIX_PATH` or set `GigeMelProfileSDK_DIR` to the directory containing `GigeMelProfileSDKConfig.cmake`. Use a clean build directory if CMake cached a different package. |
| Compiler/build-configuration mismatch | Mixed compiler, library, Debug/Release, flags or sanitizer settings | Compare provider and module `CMakeCache.txt`, compiler versions and verbose compile/link lines with the package build settings. Rebuild from one matched package/settings set. |
| Undefined `require_matching_profile_archive` | The selected archive lacks the specialization built with the module's identity, or helper/archive is missing | Use `cmake --build … --verbose`, `nm -C` on the actual archive and the module's generated identity header. Check the selected import configuration, installed header bytes and helper usage; don't remove the link-time check. |
| Descriptor identity or ID rejected | Wrong provider/DSO pair, version/size/build mismatch, incompatible flags, or inconsistent profile IDs | Start with the native factory's bounded diagnostic and the exact paths. Check exported symbol, generated identity, descriptor and `id()` against deployment. A valid archive link doesn't prove loader admission; don't edit identity strings to match. |
| Camera model or firmware rejected | Correct module, wrong real device or unqualified revision | Compare the native identity strings and exact backend ID to `open()` policy in authorized inspection or a fixture. Add support only with evidence; no generic fallback. |
| Missing/incompatible GenICam feature | Absent alias, bad type, wrong units or inaccessible implemented node | Inspect actual type/access, availability, current bounds/increments and native diagnostics. A failed query or inaccessible preferred node is not permission to pick another alias. |
| Trigger configuration unsupported | Current trigger/acquisition state is outside the profile | Check `TriggerMode`, `TriggerSelector` where used, and `AcquisitionMode`. Correct authorized external setup or choose a genuinely supported policy; do not bypass preflight or assume the typed SPI can write enums. |
| Camera accepts a write but MEL configuration fails | Native quantization or changed dependency/constraint | Read fresh actual values, compare them with the full request, then choose a supported representable request. Record partial effects; don't echo the request or promise rollback. |
| Acquisition succeeds but no MEL Images arrive | Frame admission failure, wrong product, no eligible buffer or invalid time | Look at provider error/counters, admitted product/layout, actual geometry/generation, and registered/held Host buffers. A combined frame rejection diagnostic is not proof of one specific cause. |
| Missing or invalid integration-start provenance | Time unset, in the wrong domain, a receipt event, or discontinuous | Verify source event, units/epoch/domain and clock generation. Treat confirmed unqualified time as a production blocker; do not substitute receipt time, relax the gate or deploy a test clock. |
| Missing/incompatible image agreement | Version 2 used for Float32 or v3 product/representation mismatch | Compare `image_agreements` exactly with discovered Float32 product IDs and proven layout; check non-Float32 entries are absent. Agreements aren't pixel conversion. |
| Module remains mapped at retirement | A factory, profile, state, channel or lease still pins code/storage | Follow normal stop/detach/teardown, release consumer buffers and drop retained handles/leases. Verify state and module-owned objects retire before unload; don't force it. |