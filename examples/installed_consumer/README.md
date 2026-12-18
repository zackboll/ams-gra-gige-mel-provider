# Standalone installed MEL consumer

Copy this directory outside the provider checkout. Configure with
`-DCMAKE_PREFIX_PATH=/absolute/deployment/prefix` and build with CMake. No
source-tree includes or camera SDK development packages are used.

`capture_one` links the common provider; `capture_multi` and `capture_mixed`
exercise project-owned SDK-free source fixtures. `capture_dynamic` links only
the installed MEL header target and platform libraries. Set
`-DGIGE_MEL_DYNAMIC_ONLY=ON` to build only this loader, and optionally set
`-DGIGE_MEL_REQUIRE_NATIVE_PACKAGE=ON` to check the native imported target.

```sh
capture_dynamic /absolute/deployment/lib/libgige_mel_provider_native.so camera-test-a capture-synthetic
capture_dynamic /absolute/deployment/lib/libgige_mel_provider_native.so camera-native-a offline
```

Use `capture-synthetic` only for an instance known to be synthetic; this mode
initializes the Control and delivers and releases an Image in registered caller
storage. `offline` verifies manager and wrapper lookup without initialization;
`reject` requires manager lookup to fail. Each invocation loads one provider.
See the [native deployment guide](../../docs/native-deployment.md) for the
complete build/install recipe, runtime environment and v2 configuration.

`capture_mixed` composes its Float32 agreement in code. A consumer using only
the standard factories can instead name the same products in a
[version 3 deployment file](../../docs/deployment-configuration.md#schema-version-3)
`image_agreements` list; nothing in the consumer changes. Either way the
consumer must be provisioned independently with the product mapping and the
binary32 encoding: MEL `Mono` with 32 bits does not identify IEEE binary32.