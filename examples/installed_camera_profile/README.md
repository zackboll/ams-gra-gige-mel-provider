# Installed GenICam profile example

This demonstration policy admits a **software fixture**, not a physical camera.
Copy this directory into an independent repository. It has one C++ source file
(including discovery/ownership glue). Model-specific work is
the exact ID, read-only admission and limiting complete requests to 25 Hz.
`open()` delegates snapshot reads, standard aliases and native capability checks;
`apply()` checks the narrower policy then delegates complete validation, ROI and
timing writes, and readback. Configuration reads, preflight and frame validation
are inherited. In particular, a native 50 Hz readback is not clamped to 25 Hz.

## Build, install and select

Use a development prefix matching the ordinary native provider you will deploy.
The [external integration guide](../../docs/installed-profile-authoring.md)
covers the full workflow and the [walkthrough](../../docs/camera-profile-tutorial.md)
explains what to change for a real camera.
From this copied directory, for a matching GCC Release installation:

```sh
cmake -S "$PWD" -B "$PWD/build" -G Ninja -DCMAKE_PREFIX_PATH=/absolute/provider-prefix \
  -DCMAKE_CXX_COMPILER=/usr/bin/g++ -DCMAKE_BUILD_TYPE=Release
cmake --build "$PWD/build" --parallel 2
cmake --install "$PWD/build" --prefix /absolute/module-prefix
readelf -d "$PWD/build/libdemo_mono_profile.so"
```

Match the provider compiler/version, build/ABI flags, libstdc++ and sanitizer
settings. No camera SDK or MEL headers are needed to build. Expect no provider
or camera SDK in ELF `NEEDED` and no runtime search path. Edit `deployment.json`
to name the actual installed module and export it:

```sh
export GIGE_MEL_DEPLOYMENT_CONFIG="$PWD/deployment.json"
```

Use your MEL application to load `/absolute/provider-prefix/lib/libgige_mel_provider_native.so`
with external Aravis runtime available and select `demo-camera` via the standard
factory. The following offline command with the separate installed consumer
only resolves and selects the module; it does not open a device:

```sh
/absolute/consumer-build/capture_dynamic \
  /absolute/provider-prefix/lib/libgige_mel_provider_native.so demo-camera offline
```

With the repository's isolated acceptance fixture, `Control::init` accepts the
explicit device when it exposes supported legacy timing aliases and a compatible
Mono8 layout. A 20 Hz request succeeds with matching readback; a 40 Hz request
is rejected without native setters. Wrong model, triggered acquisition and a
missing or mismatched module are rejected without fallback. The exact controlled
run is `scripts/qualify_native_install.py --build <native-build> --aravis-library
<external-lib-aravis> --installed-profile` from a provider maintainer checkout.
The example itself does not need that checkout. The controlled run proves native
acquisition and teardown, **not** production MEL Image delivery: the production
timestamp gate still rejects frames without qualified integration-start time.