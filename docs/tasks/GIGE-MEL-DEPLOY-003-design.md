# GIGE-MEL-DEPLOY-003 design: explicit per-product Float32 agreements

## Problem

PIXEL-002 made Float32 Image publication opt-in per logical product through
`make_api_manager(settings, backend, image_agreements)`. Deployment schemas 1
and 2 could not express those agreements, and both standard factories called
the two-argument overload. A MEL consumer that only uses `getAPI_Manager`,
`getControl` and `getBuffer` could not initialize any Float32 topology.

## Decision

Deployment schema **version 3** inherits version 2 and adds one optional row
member, `image_agreements`: an array (0–64) of objects with exactly
`product_id` (JSON integer in the `uint32_t` range) and `representation`
(exactly `"ieee754_binary32_le"`, mapped to `backend::float32`). Versions 1
and 2 are unchanged and still reject the member. See
[schema version 3](../deployment-configuration.md#schema-version-3).

The token names the single existing provider representation; it is not a
descriptor language. There is no big-endian, integer, signed, Float64,
conversion, byte-swapping or component-layout negotiation.

## Data flow

```text
deployment file (read once per getAPI_Manager)
  -> read_deployment: whole-snapshot validation, v3 agreements per row
  -> DeploymentInstance.session.image_agreements   (row-owned copy)
  -> select_session / select_builtin_deployment     (moves the list through)
  -> SelectedSession.image_agreements               (session-owned copy)
  -> make_session_manager(SelectedSession)          (single composition)
  -> make_api_manager(settings, backend, agreements)
  -> Runtime::image_agreements                      (fixed for the manager)
  -> Control::init: validate_image_agreements(actual topology, agreements)
```

`selection::make_session_manager` (`src/selection/session_manager.cpp`) is the
only place either factory composes a manager. The common factory calls
`make_deployment_manager` (synthetic catalog, then `make_session_manager`); the
native factory reads the snapshot, admits any selected module through
`select_builtin_deployment`, then calls `make_session_manager`. No factory or
adapter validates representation; the unchanged `validate_image_agreements`
in `Control::init` remains the single authoritative check. The function has
its own translation unit in the deployment archive, so selection-only users
gain no provider dependency, and the existing `*9selection*` version-script
rule keeps it local to each provider DSO.

## Parser changes

The bounded callback parser previously rejected every array or object at depth
≥ 3. It now admits exactly one extra shape: an array at depth 3 (a row member)
whose elements are objects at depth 4. Objects at depth 3, arrays at depth ≥ 4
and objects at depth ≥ 5 are rejected while parsing. Duplicate decoded member
names are tracked at all five depths. The row grammar then admits the array
only as `image_agreements` and only in version 3. Product IDs must satisfy
`is_number_unsigned()`: the parser types `-0`, negative, fractional,
exponent-form and > `UINT64_MAX` tokens as signed or floating, so they fail
before the explicit `UINT32_MAX` range check. File size, instance count,
identifier, path and UTF-8 limits are unchanged.

As before, rows of an unknown version are validated with the version 1 member
set, so a version 4 file containing `image_agreements` reports an unknown
member (`invalid_argument`); without it the version is `unsupported`.

## Lifetime and isolation

- The selected row's list is copied into `SessionSelection`, moved into
  `SelectedSession` and then into the provider `Runtime`. Nothing is shared
  between rows, managers or sessions; no global state is added.
- The snapshot is read once per named `getAPI_Manager`. `Control::init`,
  Control replacement, attachment and acquisition never reopen it. Atomic
  replacement affects only later managers. A failed `init` leaves the list
  unchanged for retries and replacement Controls.
- Composition performs no enumeration, open, configuration, receiver creation,
  acquisition or representation discovery. The reserved synthetic name, module
  admission and matched-build identity, exact device binding, DSO separation
  and log-safe diagnostics are unchanged.

## Admission semantics (unchanged)

Agreements are consent, not configuration. `Control::init` rejects the whole
topology unless every discovered Float32 product has exactly one agreement and
every agreement names an actual Float32 product with the exact expected
representation. On rejection nothing is published, no receiver is created, no
AcquisitionStart occurs and the device is closed as before. Integer-only
topologies with an empty list behave exactly as before.

## Alternatives rejected

- **Agreements in version 2:** would change the meaning of valid v2 files and
  of its documented rejection.
- **A generic representation descriptor:** invites endianness/conversion
  semantics the provider does not implement.
- **Per-factory validation:** duplicates and could diverge from
  `validate_image_agreements`.
- **Test fixtures in the production catalog:** tests use the existing
  injectable `BackendCatalog` and the existing module loader.

## Test design

- `deployment_contract` (SDK-free): grammar, limits, malformed lists in
  selected/preceding/following rows, version 1/2 rejection, no backend
  construction for invalid snapshots, log-safe messages, and the exported
  common factory with version 3 rows.
- `provider_deployment_image_agreements` (SDK-free): seven lifecycle
  scenarios through `make_deployment_manager` with the recording multi-stream
  and synthetic fixtures, including the composition regression.
- `native_deployment_image_agreements` (Aravis + native factory): standalone
  dynamic consumer, test-only matched modules and the controlled loopback wire
  camera; admission only. Registered in `CMakeLists.txt`, not
  `cmake/GigeMelAravis.cmake`, so the QA-004 13-target matrix is unchanged.
- `scripts/qualify_native_install.py --agreement-admission`: the same consumer
  built against the relocated prefix, run against the relocated native DSO.
