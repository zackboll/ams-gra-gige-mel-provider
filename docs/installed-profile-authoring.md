# Author a camera profile against an installed package

**Start without code.** Select the compiled native adapter (`aravis` or
`pleora`), exact device ID and built-in `mono_free_running_v1` with
[deployment configuration](deployment-configuration.md). The default handles
manual exposure, integer-Hz frame rate, ROI constraints and write order,
fresh readback, untriggered Continuous acquisition checks, and validated
monochrome frame layouts. It selects the first implemented `AcquisitionFrameRate`
or `AcquisitionFrameRateAbs`, and `ExposureTime` or `ExposureTimeAbs`; an
implemented but inaccessible feature is not silently skipped. It does not
change native acquisition modes or qualify timestamps.

**Write a profile** when the same adapter can own and drive the device but the
model requires specific identity, feature semantics, capabilities, layout or
configuration policy. A proprietary profile can remain entirely in a separate
repository and on a separate network. Only the matching development artifacts
and deployment runtime need to cross the integration boundary; the provider
does not need the module's source and is not rebuilt to add it.

## Build and select

The normal development install (including an SDK-free build) supplies
`find_package(GigeMelProfileSDK CONFIG REQUIRED)`, `gige_mel::profile_sdk`,
and `gige_mel_configure_profile_module(<MODULE target>)`. A developer needs no
provider checkout, build tree, MEL headers or camera SDK to build the module.
For deployment, obtain the ordinary native provider built with the intended
adapter. See [native installation](native-deployment.md#build-and-package-layout)
to produce the package and install the separate `NativeFactory` component.

Copy [the standalone example](../examples/installed_camera_profile/README.md)
into your own repository. For a provider built with `/usr/bin/g++` in Release,
default compiler flags and no sanitizers:

```sh
cmake -S /absolute/profile-source -B /absolute/profile-build -G Ninja \
  -DCMAKE_PREFIX_PATH=/absolute/provider-prefix -DCMAKE_CXX_COMPILER=/usr/bin/g++ \
  -DCMAKE_BUILD_TYPE=Release
cmake --build /absolute/profile-build --parallel 2
cmake --install /absolute/profile-build --prefix /absolute/module-prefix
```

The output is `/absolute/profile-build/libdemo_mono_profile.so`; with `lib` as
the install libdir it installs to
`/absolute/module-prefix/lib/gige-mel/profiles/libdemo_mono_profile.so`. Set
`profile_module` to the exact absolute module path in the example's version 2
deployment file. Export `GIGE_MEL_DEPLOYMENT_CONFIG` with that file's absolute
path. Load the **ordinary native** provider (with its externally provisioned
SDK runtime), call `getAPI_Manager("demo-camera")`, and get `Control` for the
same name. `Control::init` opens the exact device and runs model/feature checks.
The SDK-free provider does not load native modules. There is no search or
fallback if selection or admission fails.

The example only accepts the software fixture `InstalledProfileDemo` with
compatible native features. A 20 Hz complete request succeeds if actual readback
matches; 40 Hz fails the example's 25 Hz limit before writes. A different model
or enabled trigger fails admission. The controlled installation qualification
checks those cases, including the legacy aliases and native exposure quantization.
Do not use this demonstration as a physical-camera profile.

## Supported authoring seam and matching rules

- `gige_mel/profile/camera_profile.hpp`: `ICameraProfile` and independently
  owned per-device `ICameraProfileState`; `device_features.hpp`: a typed,
  synchronous borrowed service, not native SDK nodes or vendor registers.
- `frame_policy.hpp`: native facts, declarations and frame decisions, not
  acquisition workers, pool allocation or buffer ownership.
- `mono_free_running{,_profile,_device}.hpp`: reusable native reads, validated
  capabilities, complete default configuration policy and frame validation.
- `profile_module.hpp`: versioned discovery descriptor with module-owned
  create/destroy. Optional companion headers cover navigation, legacy/product
  Image FOV and image timing. They do not establish that a backend implements
  or a device qualifies those capabilities.

The support archive is PIC and statically linked into the module. The helper
hashes the actual installed transitive headers, then the module compiles its
own identity with its compiler and libstdc++ settings. Match the provider's
compiler/version, C++20, libstdc++/ABI, `CMAKE_BUILD_TYPE`, `CMAKE_CXX_FLAGS`,
configuration-specific flags, any other ABI-affecting options, and
`GIGE_MEL_SANITIZERS`. Use a single-config generator on Linux x86-64. Do not
copy the host's generated identity. Relocation is supported; stable binary or
cross-toolchain compatibility is not. **Rebuild modules made before
INTEGRATE-001:** the interface-closure hash changed. Load trusted code only;
compatibility checks do not authenticate or sandbox the module.

Private implementation includes runtime/channel/control, native handles and
workers, buffer ownership, callback dispatch, test hooks, catalog, selection,
deployment parsing and loader details. See the detailed
[profile contract](camera-profile-authoring.md) for rules on borrowed calls,
independent state lifetimes, validation, partial writes and retirement.

**Use a custom backend** if an existing adapter or the profile SPI cannot
represent your device or its acquisition/ownership model. The installed
[backend embedding route](backend-authoring.md) uses `ICameraBackend`,
`ICameraDevice`, `IFrameStream` and `make_api_manager` without implementing MEL.
It is not an arbitrary backend-plugin route through the standard native factory.

The integrator must establish device identity/capabilities, native feature
semantics, actual pixel representation and geometry, qualified integration-start
time, native acquisition behavior, and any source-backed optional metadata or
capabilities. The native adapter owns SDK objects and acquisition lifetime;
the common provider owns MEL commands, channels, callbacks and buffers. Until
camera time is qualified, production MEL Image publication remains gated: host
reception time is not a substitute. No new MEL operations are implied.