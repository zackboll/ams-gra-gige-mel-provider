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
   current build, and only its module (if any) is loaded. Device existence,
   compatibility, actual settings and exclusivity
  are checked at `Control::init`, not by the factory. Creating a manager or its
  Control/Buffer wrappers does not open a device, enumerate, configure, create
  a stream or acquire.
- Set the environment before concurrent calls and do not mutate it while other
  threads use it. Publish file edits by atomic replacement (write a temporary
  file beside the original, then rename it over the original). Do not rewrite
  the open file in place. Existing managers keep their selected values,
  including any version 3 Image agreements, even if they have not yet
  initialized. No live reload, shared sessions, hot switching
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

No camera commands, module paths (version 2) or image-representation agreements
(version 3) are accepted.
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

## Schema version 2

Version `2` has exactly the same root and row grammar, limits, required members
and defaults, with one additional optional **row** member:

| Instance member | Required / default | Meaning |
| --- | --- | --- |
| `profile_module` | Optional; absent | Nonempty absolute local filesystem path (starts with `/`), at most **4095 decoded bytes**, NUL-free UTF-8. No path search or working-directory interpretation. |

`null` is not an omitted path. Version 1 continues to reject `profile_module`
anywhere. Version 2 still supplies no Float32 representation agreement and
rejects `image_agreements`. See the [v2 example](../examples/deployment-v2.json)
(illustrative path and ID).

The provider validates the entire snapshot, including every path's syntax,
before loading anything or constructing a backend. A structurally valid
nonselected entry can reference a missing module or unavailable backend without
affecting selection. Only a compiled native backend accepts a selected module;
synthetic and the common factory never load one. The validated canonical module
ID must equal `profile` byte for byte and its compatibility mask must explicitly
include the adapter. An external module cannot replace the built-in
`mono_free_running_v1`. Missing or incompatible modules fail without fallback.
Modules are **trusted executable code**: initializers can run before validation,
which checks compatibility, not authenticity, and provides no sandbox.

## Schema version 3

Version `3` inherits the complete version 2 grammar, limits, defaults and
module rules, and adds one optional **row** member, `image_agreements`. It
explicitly authorizes Float32 publication of listed logical Image products:

```json
"image_agreements": [
  { "product_id": 100, "representation": "ieee754_binary32_le" },
  { "product_id": 200, "representation": "ieee754_binary32_le" }
]
```

| Member | Rule |
| --- | --- |
| `image_agreements` | Optional array of **0–64** objects. Omission or `[]` keeps the integer-only policy. `null` is invalid. |
| `product_id` | Required. A nonnegative JSON integer in `[0, 4294967295]`, unique within the row. `0` is the compatibility singleton. Signs, fractions (`1.0`), exponents (`1e2`), quoted numbers, booleans, `null` and larger values are invalid. |
| `representation` | Required. Exactly `"ieee754_binary32_le"` (decoded, case-sensitive). It is the provider's little-endian IEEE-754 binary32 representation (`gige_mel::backend::float32`). |

Each entry has exactly these two members; unknown, duplicate (including
escape-decoded) and missing members fail, as do nested arrays or objects
anywhere else in a row. Member order is irrelevant. A malformed list in **any**
row invalidates the whole snapshot before a module is loaded or a backend is
constructed. Versions 1 and 2 reject `image_agreements`, even when empty.
There is no big-endian, integer, signed, Float64, conversion or byte-swapping
token. See the [v3 example](../examples/deployment-v3.json); its native row,
profile and device are **illustrative**, not a qualified detector mapping.

An agreement is the operator's **consent** to publish an existing
representation; it does not configure, command or describe the camera.
`Control::init` still discovers the actual topology and rejects the whole
initialization, with no capabilities, receivers or acquisition, unless:

1. every discovered Float32 product has exactly one agreement;
2. every agreement names an actual discovered Float32 product (an agreement for
   a Mono8/Mono12/Mono16 product, the singleton of an integer camera, or an
   unknown product fails); and
3. all existing topology, representation, geometry and layout checks pass.

A structurally valid file whose agreements do not match the device therefore
produces a manager whose `init` fails; there is no Mono8 fallback, sample
reinterpretation or silent omission of an agreement. Each manager copies the
selected row's list once at `getAPI_Manager`; Control replacement, attachment,
acquisition and later file replacement do not change it.

An agreement does not bypass frame admission. In particular, `timestamp_domain`
selects the expected domain; it does not supply an integration-start timestamp.
See [DEPLOY-004](tasks/GIGE-MEL-DEPLOY-004-validation.md) for the controlled native
Aravis acquisition that reaches this gate without publishing Images.

**Operator responsibility.** MEL reports `PixelFormat::Mono` with a 32-bit
depth for Float32, which does not by itself identify IEEE binary32 samples.
Before deploying, independently establish with every consumer the logical
product mapping (which product ID is which spectral band or auxiliary image)
and its sample encoding. A consumer unaware of the agreement must not attach to
those products. See [Capture Float32 and Mono16](consumer-integration.md#capture-float32-and-mono16-under-one-control)
and the [pixel representation guide](pixel-representation.md).

## Native composition

The common `libgige_mel_provider.so` is SDK-independent and synthetic-only.
The separate `libgige_mel_provider_native.so` supports synthetic and the enabled
`aravis`/`pleora` IDs, with the same MEL factories and production defaults. An
`aravis` row uses the exact Aravis device ID; a `pleora` row uses the exact
Pleora MAC ID. Distinct IDs do not establish distinct physical devices. Load
**one** provider per process. See [native deployment](native-deployment.md) for
installation, external runtime requirements, relocation, and the offline checks.
For an independent module, see [installed profile authoring](installed-profile-authoring.md).