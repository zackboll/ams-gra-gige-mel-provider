# Walk Through a Minimal Camera Profile

Use the [external integration guide](installed-profile-authoring.md) for route
selection, standalone build, deployment and qualification. This walkthrough
explains the [canonical standalone source](../examples/installed_camera_profile/profile.cpp),
which admits a software fixture, not a physical device. Consult the
<!-- subpage --> [authoring contract](camera-profile-authoring.md) before overriding shared behavior.
Use the [camera extension C++ reference](index.md#camera-profile-c-interface)
for the installed types and their source links.

## Read the example from open to discovery

1. **Declarations.** The module includes installed `mono_free_running_device.hpp`,
   `mono_free_running_profile.hpp` and `profile_module.hpp`. It implements
   `ICameraProfile::id()` and `open(IDeviceFeatures&)`; the derived
   `MonoFreeRunningProfileState` satisfies the required state operations. No
   MEL declarations, native SDK headers, catalog or loader headers are needed.
2. **Open-time admission.** `DemoProfile::open()` reads `DeviceModelName` and
   requires `InstalledProfileDemo`. Failed reads propagate; identity mismatch
   is `ErrorCode::unsupported`. In a physical policy, use the qualified vendor,
   model and firmware envelope. No writes or mode changes are made to pass open.
3. **Aliases and native facts.** `mono::read_snapshot()` and
   `mono::capabilities_from()` handle standard aliases, units, bounds and
   native capability validation. `IDeviceFeatures` is synchronous and typed;
   it is not a native node map. An inaccessible implemented node is not absent.
4. **Configuration policy.** The demo narrows the advertised maximum to 25 Hz
   and rejects a full apply request above it before writing. It keeps the native
   snapshot intact; the inherited readback can report an actual 50 Hz rather
   than clamping it. The base class handles the ordered transaction, actual
   readback, preflight and frame checks. If a real camera imposes a separate
   run-time restriction (e.g. discrete allowable rates), check it in preflight
   as well as apply. The demo's 25 Hz apply rule is not a custom preflight.
5. **State ownership.** `open()` constructs and returns a nonnull
   `shared_ptr<const ICameraProfileState>` with owned native facts and policy
   capabilities. Make one state per open, independent of the parent profile.
   Don't retain `IDeviceFeatures`, borrowed guards, node references or native
   handles. Streams can outlive the profile; the host pins the module through
   both profile and state retirement. The adapter owns native leases and the
   provider owns MEL buffers, not the policy.
6. **Discovery and registration.** Export `gige_mel_camera_profile_module_v1`
   with C linkage, default visibility and `noexcept`. It returns a borrowed
   immutable `module::Descriptor`. Use the supported API/interface versions,
   exact descriptor size, generated build identity, nonempty NUL-terminated
   profile/vendor/version fields, and only the compatible backend bits.
   Pair `module::guarded_create` with a matching module-side `destroy`; no
   camera I/O or retained host error buffer. The ordinary native factory
   registers the explicit `profile_module` path from deployment and verifies
   that the descriptor and created profile agree. No external catalog code is
   required. Keep the export map and helper in the example build.

| Normally change | Normally keep |
| --- | --- |
| Profile ID in code and deployment, descriptor metadata/bits, backend and exact device ID | Discovery signature, factory/destroy ownership, generated identity, explicit deployment selection |
| Identity/firmware admission and only the feature mappings or constraints that differ | Borrowed typed feature service, native guards, actual readback and shared ROI/timing/frame policy where valid |
| Product, optics or navigation policy only for an admitted use case | Independent per-open state, provider channel/callback/buffer implementation and timestamp gates |

For additional source references see <!-- subpage --> [Camera Profile Examples](camera-profile-examples.md)
and <!-- subpage --> [profile portability](camera-profile-portability.md).

## Cognex CIC-5000R case study

The [Cognex profile](../camera_profiles/cognex_cic_5000r/README.md) layers a
small vendor/model policy on the same monochrome state. The
[implementation](../camera_profiles/cognex_cic_5000r/profile.cpp) checks
`COGNEX`, `CIC-5000R` and exact firmware `106349-08;U;CIC-5000R;V3.7-1;0`
before reading a configuration snapshot. It requires `AcquisitionFrameRateAbs`
in Hz, `ExposureTimeAbs` in microseconds, `AcquisitionFrameRateEnable=true`,
`TriggerMode=Off`, `AcquisitionMode=Continuous`, and Mono8. Where implemented,
it also checks `TriggerSelector=FrameStart` and `ExposureAuto=Off`. It does not
write those modes. ROI checks and fresh native readback reuse the shared policy.

Its discrete rates are 1, 2, 4, 5, 8 and 10 Hz, subject to native constraints.
An advertised envelope is not a promise that every integer in it will work.
The profile checks the set on apply and preflight but can read back an actual
16 Hz and explicitly correct it to an admitted value. The receive policy checks
Mono8, then delegates layout validation. The descriptor allows Aravis and
Pleora; those flags do not certify a physical deployment.

Compare the [SDK-free profile evidence](qualification-evidence.md#sdk-free-provider-and-profiles)
with the [historical physical observations](qualification-evidence.md#cognex-cic-5000r-physical-observations).

| Evidence | What it establishes |
| --- | --- |
| [Historical physical record](cognex-cic-5000r.md) | The observed camera identity and firmware, and prior full-frame 2592×1944 Mono8 native capture at 2, 5 and 10 Hz on the observed 1 Gb/s link, with loss under heavy load. This was not a qualification of the current module, all admitted rates or production delivery. |
| [Cognex module validation](tasks/GIGE-MEL-036-validation.md) | Typed fixtures, Aravis Fake and native Pleora GenApi/PvBuffer fixtures validate selected policy paths. Fixture features, limits and clock behavior do not prove a new camera/firmware combination. The standalone `InstalledProfileDemo` loopback settings and exposure quantization are not Cognex camera facts. |
| [Production follow-up](mel-completion-backlog.md#gige-mel-ref-time--reference-integration-start-mapping-and-factory-delivery) | `GIGE-MEL-REF-TIME` must independently qualify integration start and ordinary-factory Image delivery, including lifecycle on the physical reference camera. No physical camera is needed or contacted for the documentation workflow. |