# Install and deploy the native MEL provider

The SDK-free `libgige_mel_provider.so` and the opt-in
`libgige_mel_provider_native.so` are **alternative** implementations of the same
pinned upstream C++ MEL interface. Load or link **one** per process. Neither
depends on the other. An external MEL consumer does not include camera SDK
headers or construct SDK objects. No new C ABI or cross-toolchain ABI guarantee
is provided.

## Build and package layout

The base development install also provides the SDK-free `GigeMelProfileSDK`.
The [external integration guide](installed-profile-authoring.md) covers
matching it to the native provider and building a separate module.
Installing or rebuilding the native provider is not required to add a compatible
module to a deployment that already has the matching ordinary native provider.

- `GIGE_MEL_BUILD_NATIVE_FACTORY=ON` requires at least one of
  `GIGE_MEL_BUILD_ARAVIS=ON` and `GIGE_MEL_BUILD_PLEORA=ON`. By itself it builds
  a local DSO and **does not install** it.
- `GIGE_MEL_INSTALL_NATIVE_FACTORY=ON` enables the **`NativeFactory`** install
  component. Use a single-config generator with a compatible Linux x86-64 C++20
  toolchain/libstdc++ and prefix-relative install library/include directories.
- `GIGE_MEL_INSTALL_COGNEX_PROFILE=ON` enables the separate **`CognexProfile`**
  component and requires the native install option. It independently builds the
  existing `cognex_cic_5000r_v1` module with the matching provider settings,
  including when `BUILD_TESTING=OFF`.

All options are default-OFF. `cmake --install BUILD --prefix PREFIX` still
installs **only** the ordinary SDK-free package, including the headers and
licenses. Deliberately install the extra component(s) into that same prefix:

| Install operation | Contents (relative to `${CMAKE_INSTALL_LIBDIR}`) |
| --- | --- |
| Default install | `libgige_mel_provider.so*`, static synthetic backend, `cmake/GigeMelProvider`; SDK-free headers and documentation in their normal directories |
| `--component NativeFactory` | `libgige_mel_provider_native.so` → `.so.0` → `.so.0.1.0` (SONAME `.so.0`); `cmake/GigeMelProviderNative` |
| `--component CognexProfile` | `gige-mel/profiles/libcognex_cic_5000r.so` only |

`find_package(GigeMelProvider 0.1 CONFIG REQUIRED)` is unchanged, including on a
prefix with both providers. For a **linked** native consumer use
`find_package(GigeMelProviderNative 0.1 CONFIG REQUIRED)` and link
`gige_mel::provider_native` instead of `gige_mel::provider`. The native package
uses the matching common package for MEL headers, not for its DSO. No camera SDK
discovery occurs in either package. When directly linking, the toolchain may
need the same external runtime environment during linking to resolve transitive
shared libraries. A **dynamic** consumer needs only `gige_mel::mel_headers`,
threads as appropriate, and `${CMAKE_DL_LIBS}`; it chooses the provider via an
explicit path, then resolves `getAPI_Manager`, `getControl` and `getBuffer`.

## External runtime prerequisites

The native DSO has direct ELF dependencies on the compiled SDK(s) and their
support libraries, with **no installed RPATH or RUNPATH**. All enabled SDK
dependencies must resolve at `dlopen(RTLD_NOW)`, even for synthetic. If they
cannot resolve, loading fails; there is no fallback to the common provider or
another backend. For a named native row the factory checks the loaded adapter
SDK's reported version before selecting a profile or constructing the backend.
This is not a check of every transitive library's provenance. Keep a matched
runtime set and verify actual paths, not just similarly named SONAMEs.

- **Aravis:** provision stock **0.8.36** (`libaravis-0.8.so.0`) and compatible
  GLib/GObject/GIO, libxml2, zlib, and other transitive runtime libraries for the
  deployment host. Use the project's checksum-pinned
  [provisioning instructions](aravis-integration.md), or independently install
  the compatible runtime, then use the system linker configuration or launch
  with its library directory on `LD_LIBRARY_PATH`. Do not use the instrumented
  Aravis/GLib TSan qualification prefix in a deployment. Pin/verify the actual
  resolved 0.8.36 library, not only its `.so.0` symlink name.
- **Pleora:** explicitly provision the licensed external eBUS SDK with Pv
  **6.5.3.7155**, matching bundled **GenApi 3.4.1** libraries and matching
  headers (3.4.1.1 used for builds). See [Pleora integration](pleora-integration.md).
  Launch with `GENICAM_ROOT_V3_4="$SDK_ROOT/lib/genicam"`, a writable
  `GENICAM_CACHE_V3_4`, and both `$SDK_ROOT/lib` and
  `$GENICAM_ROOT_V3_4/bin/Linux64_x64` on `LD_LIBRARY_PATH` (including for indirect
  dependencies). Supply the environment before process startup. The factory
  does not enable evaluation or change SDK licensing, defaults or environment.
  With both adapters compiled, supply **both** runtime sets to the same process.

The components contain project artifacts and no third-party SDK runtimes,
headers, setup scripts, fixtures or test modules. Retain project and upstream
notices when distributing the common package and project-built artifacts.
Provision Aravis separately under its applicable license; no proprietary SDK
files, SDK-dependent build trees or evidence bundles should be redistributed
by this project. Use Pleora-linked artifacts only under the rights granted by
the vendor. No build/source checkout or runtime download is needed to run.

## Reproducible synthetic and offline example (Aravis)

From the provider checkout on a machine with the
[Aravis build prerequisites](aravis-integration.md), explicitly provision the
pinned SDK. Set `work` to a fresh directory and use a stock compiler/runtime:

```sh
work=$(mktemp -d)
scripts/provision_aravis.sh "$work/aravis-build-sdk"
export PKG_CONFIG_PATH="$work/aravis-build-sdk/lib/pkgconfig"
cmake -S . -B "$work/provider" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_TESTING=OFF -DGIGE_MEL_BUILD_EXAMPLES=OFF \
  -DGIGE_MEL_BUILD_ARAVIS=ON -DGIGE_MEL_BUILD_NATIVE_FACTORY=ON \
  -DGIGE_MEL_INSTALL_NATIVE_FACTORY=ON -DGIGE_MEL_INSTALL_COGNEX_PROFILE=ON
cmake --build "$work/provider" --parallel 2 --target \
  gige_mel_provider gige_mel_provider_native gige_mel_cognex_profile
cmake --install "$work/provider" --prefix "$work/stage"
cmake --install "$work/provider" --prefix "$work/stage" --component NativeFactory
cmake --install "$work/provider" --prefix "$work/stage" --component CognexProfile
mv "$work/stage" "$work/deployment"

# Simulate independently provisioning the runtime directory on the target.
# This local copy is external to both provider packages, not redistributed.
mkdir "$work/aravis-runtime"
cp -a "$work/aravis-build-sdk/lib/libaravis-0.8.so.0"* "$work/aravis-runtime/"
unset PKG_CONFIG_PATH
cp -R examples/installed_consumer "$work/consumer"
cmake -S "$work/consumer" -B "$work/client" -G Ninja \
  -DCMAKE_PREFIX_PATH="$work/deployment" -DGIGE_MEL_DYNAMIC_ONLY=ON \
  -DGIGE_MEL_REQUIRE_NATIVE_PACKAGE=ON
cmake --build "$work/client" --parallel 2

# Generate the absolute profile path after relocation. The device ID in the
# example is intentionally not a camera: the offline command never opens it.
python3 - "$work" <<'PY'
import json, sys
from pathlib import Path
work = Path(sys.argv[1])
config = json.loads(Path('examples/deployment-v2.json').read_text())
config['instances'][1]['profile_module'] = str(
    work / 'deployment/lib/gige-mel/profiles/libcognex_cic_5000r.so')
(work / 'deployment.json').write_text(json.dumps(config))
PY
export GIGE_MEL_DEPLOYMENT_CONFIG="$work/deployment.json"
export LD_LIBRARY_PATH="$work/aravis-runtime"
provider="$work/deployment/lib/libgige_mel_provider_native.so"
"$work/client/capture_dynamic" "$provider" camera-test-a capture-synthetic
"$work/client/capture_dynamic" "$provider" camera-native-a offline
```

Expect one copied and released 64×48 Mono8 frame and a separate process with an
offline manager, Control, Buffer and empty pre-init capabilities. Use
`capture-synthetic` **only** for a known synthetic instance; it calls
`Control::init`. The `offline` and `reject` modes never call init. A real
consumer uses the [ordinary MEL lifecycle](consumer-integration.md) with the
same exact name for all factories. Moving the profile again requires updating
the config's absolute path; no loader-relative interpretation is attempted.

## Diagnose and qualify

- `readelf -d "$provider"`, `ldd "$provider"` and `nm -D --defined-only "$provider"`
  show SONAME/NEEDED, resolved library paths, and exports. Use `LD_DEBUG=libs`
  on the offline consumer to verify the actual loaded libraries. Resolve each
  runtime symlink to its provisioned binary and verify its provenance.
- A missing/incompatible runtime can fail even before the MEL factories are
  available. Address missing libraries, wrong architecture or undefined ELF
  symbols in the external runtime; never copy the build's search path into an
  installed DSO. A wrong reported SDK version rejects named native selection.
- A manager rejection after successful `dlopen` emits only a bounded reason.
  Check the [configuration](deployment-configuration.md), compiled adapter,
  absolute path, ELF dependencies and exact compiler, libstdc++, C++ ABI, flags,
  configuration, sanitizer and interface closure of a module. Rebuild an
  incompatible module from matching sources; never edit or copy an identity
  string to bypass the check. Modules are trusted executable code, not sandboxed.

To run the bounded relocation and ELF checks, use a host where at least one
required SDK is unavailable to the default linker search. This lets the test
demonstrate failed loading without fallback:

```sh
python3 scripts/qualify_native_install.py --build "$work/provider" \
  --aravis-library "$work/aravis-runtime/libaravis-0.8.so.0"
```

### Float32 agreements in version 3 (DEPLOY-003)

A native row in [schema version 3](deployment-configuration.md#schema-version-3)
can add `image_agreements` to authorize Float32 publication of listed products,
as in the illustrative [v3 example](../examples/deployment-v3.json). The
native DSO uses the same composition as the common DSO, so the selected row's
list reaches the provider unchanged; `Control::init` still decides admission
from the actual topology the selected profile declares and verifies. A
structurally valid file whose list does not match yields a manager whose
`init` fails with no capabilities and no receiver or acquisition activity.

To additionally qualify agreement admission through the relocated native DSO
with a standalone consumer built against the relocated prefix, add
`--agreement-admission`. It builds two **test-only** matched modules outside the
install and opens only the in-process controlled loopback wire camera (stream 0
Float32 100 + Mono16 300, stream 1 Float32 200); it never enables acquisition:

```sh
python3 scripts/qualify_native_install.py --build "$work/provider" \
  --aravis-library "$work/aravis-runtime/libaravis-0.8.so.0" --agreement-admission
```

That admission check is not native frame delivery, timestamp qualification or
evidence about any physical detector; the test modules are never installed.

[DEPLOY-004](tasks/GIGE-MEL-DEPLOY-004-validation.md) isolates the next boundary:
native Aravis source frames reach the publication gate, but a v3 agreement and
matching `timestamp_domain` setting cannot supply valid integration-start time.
This blocks both Float32 and Mono16 Image callbacks through the standard native
factory, including from a relocated DSO.

The [Cognex reference time audit](tasks/GIGE-MEL-REF-TIME-design.md) also found
no qualified integration-start source for CIC-5000R / V3.7-1 with Aravis 0.8.36.
Selecting `cognex_cic_5000r_v1` admits configuration/representation where
supported; neither it nor `timestamp_domain: "device"` qualifies the time or
enables ordinary production Mono8 Image callbacks.

[DEPLOY-005](tasks/GIGE-MEL-DEPLOY-005-design.md) adds a separately named,
uninstalled build-tree qualification DSO for controlled delivery tests. The
production package and both factory APIs are unchanged. No deployment file,
profile or environment setting can activate its test-generated time in a
production provider. With `--agreement-admission --timestamp-blocker`, the
relocation verifier also runs the original DEPLOY-004 reproducer through the
installed production factory. Use a fresh loopback-only network namespace for
these controlled fixture checks. See the [validation record](tasks/GIGE-MEL-DEPLOY-005-validation.md).

Physical open, camera/firmware compatibility, licensing, time provenance,
physical optics and production MEL Image delivery require independent
qualification. Native selection and installing the Cognex profile are **not**
evidence of any of those. See [project status](status.md) and the
[DEPLOY-002 validation record](tasks/GIGE-MEL-DEPLOY-002-validation.md).