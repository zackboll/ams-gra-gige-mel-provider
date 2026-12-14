# Select a named MEL sensor instance

Use the existing `getAPI_Manager(instance)`, `getControl(instance, manager)` and
`getBuffer(instance, manager)` with the **same exact name**. For example:

```sh
export GIGE_MEL_DEPLOYMENT_CONFIG="$PWD/examples/deployment.json"
./build/dev/mel_capture "$PWD/build/dev/libgige_mel_provider.so" build/a.pgm camera-test-a
./build/dev/mel_capture "$PWD/build/dev/libgige_mel_provider.so" build/b.pgm camera-test-b
```

The [sample configuration](../examples/deployment.json) binds two independent
synthetic sessions to `synthetic-0`. The [consumer source](../examples/capture.cpp)
uses only pinned MEL headers: it loads the exported symbols, calls `Control::init`,
attaches the advertised Image, registers its own host allocations, captures a
frame in a callback and releases every delivery. It then disables, unregisters,
detaches and destroys the session before unloading the library. See the full
[consumer lifecycle](consumer-integration.md). The example expects Mono8 and
does not establish a timestamp contract for any other source.
The [standalone installed example](../examples/installed_consumer/main.cpp)
also accepts an optional instance argument: `capture_one camera-test-a`.

## File selection and lifetime

- The exact reserved name `synthetic` always uses the legacy SDK-free defaults,
  ignoring `GIGE_MEL_DEPLOYMENT_CONFIG` even if the file is bad. A `synthetic`
  entry is invalid anywhere in a configuration used for named lookup.
- Other names require a nonempty `GIGE_MEL_DEPLOYMENT_CONFIG` containing a single
  absolute path (at most 4095 bytes) to a readable regular file. Unset and empty
  both mean no named configuration. The provider opens the path once, following
  normal local filesystem symlink resolution. There is no directory search,
  working-directory fallback, remote fetch, backend fallback or implicit discovery.
- Every named call reads and validates its own snapshot, then binds the exact
  device ID to an independent backend/manager. Other entries must be structurally
  valid; only the selected row's backend/profile pair must be available in the
  current build. Device existence, compatibility, actual settings and exclusivity
  are checked at `Control::init`, not by the factory. Creating a manager or its
  Control/Buffer wrappers does not open a device, enumerate, configure, create
  a stream or acquire.
- Set the environment before concurrent calls and do not mutate it while other
  threads use it. Publish file edits by atomic replacement (write a temporary
  file beside the original, then rename it over the original). Do not rewrite
  the open file in place. Existing managers keep their selected values even if
  they have not yet initialized. No live reload, shared sessions, hot switching
  or reconnect. Two successful calls for the same name still create independent
  sessions; they do not grant two native opens of an exclusive device.

## Schema version 1

The root has exactly three required members: `schema` (`"gige-mel.deployment"`),
`version` (integer `1`), and `instances` (an array of 1–64 objects). A row:

```json
{
  "instance": "camera-test-a",
  "backend": "synthetic",
  "profile": "mono_free_running_v1",
  "device_id": "synthetic-0",
  "maximum_registered_buffers": 2,
  "horizontal_radians_per_pixel": 0.001,
  "vertical_radians_per_pixel": 0.001,
  "timestamp_domain": "host_monotonic"
}
```

| Instance member | Required / default | Meaning |
| --- | --- | --- |
| `instance` | Required | Exact MEL name, unique within the file |
| `backend` | Required | Exact compiled catalog ID |
| `profile` | Required | Exact profile ID; `mono_free_running_v1` is the only built-in binding |
| `device_id` | Required | Exact backend-specific ID passed unchanged to open |
| `maximum_registered_buffers` | Optional; `16` | Integer in `[1, 256]`, per-channel destination registration limit, not the native buffer count |
| `horizontal_radians_per_pixel`, `vertical_radians_per_pixel` | Optional; `0.001` each | Finite positive JSON numbers; fallback angular-pitch approximation, not physical calibration |
| `timestamp_domain` | Optional; `"host_monotonic"` | One of `"host_monotonic"`, `"device"`, `"utc"`; required label on valid frames, not a conversion or UTC qualification |

The four IDs are nonempty UTF-8 strings of at most **255 decoded bytes** each;
they are not trimmed, normalized or case-folded. The file is limited to **65,536
bytes**, including whitespace. Only the root object, instances array and entry
objects may be nested. Malformed UTF-8/JSON, BOMs, comments, trailing input,
NULs (literal or decoded), unknown fields, duplicate decoded member names,
duplicate instance names and unsupported schemas/versions fail. Key order does
not matter. A bad later entry invalidates lookup even if an earlier row matches.

No camera commands, module paths or image-representation agreements are accepted.
The device's actual settings are authoritative at init; this is not the
[ConfigSet command schema](configuration.md). Version 1 supplies no Float32
agreement, so a Float32 topology fails existing initialization admission.
Choosing `"utc"` or `"device"` never enables a native or synthetic clock mode;
synthetic frames use host monotonic time and are rejected if the required domain
does not match. Production native timestamps remain invalid for MEL delivery.

The manager factory returns an empty shared pointer on error and reports a
bounded reason to standard error, without the path, IDs, file contents or raw
exception text. Unknown instance names fail rather than selecting a default.
Control and Buffer factory mismatches or foreign managers return empty as
before; init failures use the existing MEL results and provider diagnostics.

## Build-local native composition

The common installed `libgige_mel_provider.so` is SDK-independent even when
SDK adapters are built. It only makes `synthetic` available as a backend. For a
separate **uninstalled** Aravis composition, first provision pinned Aravis per
[Aravis integration](aravis-integration.md), then configure with its pkg-config
path set:

```sh
cmake --preset dev -B build/deploy-native \
  -DGIGE_MEL_BUILD_ARAVIS=ON -DGIGE_MEL_BUILD_NATIVE_FACTORY=ON
cmake --build build/deploy-native --parallel 2 --target loader_tests
ctest --test-dir build/deploy-native -R '^native_loader_named_sdk$' --output-on-failure
```

For Pleora, enable `GIGE_MEL_BUILD_PLEORA=ON` and supply the external SDK,
GenApi headers and runtime environment per [Pleora integration](pleora-integration.md).
At least one of Aravis/Pleora must be enabled. The resulting distinct
`libgige_mel_provider_native.so` supports `synthetic` and exactly the enabled
`aravis`/`pleora` IDs, with the same MEL entry points and production adapter
defaults. Load **only one** provider artifact per consumer process. An `aravis`
row needs its exact Aravis device ID; a `pleora` row needs its exact Pleora MAC
ID. Distinct IDs do not establish distinct physical devices. The offline loader
test selects native entries but deliberately never initializes their Control.

No fixture profile, virtual native clock, evaluation permission, camera
enumeration or physical camera is needed for that test. Configured availability
is not camera, timestamp, optics or production Image qualification. Installing
and exporting the native artifact, packaging runtime dependencies, file-driven
profile modules and external deployment qualification remain DEPLOY-002 work.