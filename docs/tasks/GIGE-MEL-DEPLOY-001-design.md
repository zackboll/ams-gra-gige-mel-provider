# GIGE-MEL-DEPLOY-001 — Named instance factory design

## Baseline and scope

Fetched `origin/main` matched `67cfb6225d6fec6ab231236d82ca7d94ee6c202b`, tree
`67c0b0fa08f0b5be938f43f2887dc3ed66a4a1e7`. This bridges standard factory
lookup to existing selection, without changing the MEL declarations, backend
contract, profile module loader, device locking or acquisition code.

## Boundaries

- `factories.cpp` preserves the reserved legacy branch. Otherwise it builds an
  owned catalog, resolves the named deployment entry, and invokes the existing
  two-argument `make_api_manager`. The exception boundary emits only known-safe
  diagnostics. All three lookup names and exact signatures remain unchanged.
- `selection/deployment.cpp` reads a bounded regular-file snapshot through one
  fd; a strict vendored JSON parse rejects duplicate decoded keys before the
  DOM can overwrite them, and limits container depth. It validates all rows,
  including shared `ProviderSettings` constraints, then delegates exact
  backend/profile compatibility and device binding to `select_session`.
  File data is not a registry: only the selected settings and backend survive.
- No session or catalog is process-global. Repeated lookups create separate
  backend/profile instances. `BoundBackend` passes the existing device through
  unchanged, so existing native exclusivity and lifetime rules apply. Control
  lookup and initialization are still distinct. Image registrations, counters,
  generation state and callback/lifetime behavior remain manager-local.
- The installed artifact links SDK-free selection only. A separate build-local
  DSO compiles the same provider sources and chooses the existing native builtins
  instead. No installed targets reference it; it does not link the common DSO.
  Its isolated loader process uses only one provider implementation. Selection
  internals are not an installed API; neither DSO adds a C API.
- Version 1 invokes the integer-only manager overload. No producer/profile
  representation, timestamp validity, exposure, optics or calibration is
  inferred from configuration. Module registration remains matched-C++ and
  explicit in internal composition; version 1 cannot load modules from a file.

## Qualification scope

SDK-free recording tests observe construction counts, exact init-time open and
teardown after failure. An external-style symbol loader tests independent
synthetic sessions with registered buffers and checks native composition without
native open. The existing built-in selection contract also exercises the resolver
against its compiled catalog; established controlled native fixtures remain the
open/readback/acquisition evidence. No physical camera is contacted.

The native-export loader is registered only with the explicit native factory
option. The normal hosted Aravis development builds enable it. It tests artifact
composition (offline only), not a new Aravis software SDK lifecycle scenario;
the instrumented 13-target matrix and its strict registration guard are unchanged.