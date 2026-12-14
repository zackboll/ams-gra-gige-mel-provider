# GIGE-MEL-DEPLOY-002 — Native provider installation design

## Baseline and boundaries

Fetched `origin/main` at `762edc081fca0e22f0de6fefa1c2a45b4fc51c12`, tree
`63f41902de771cfdaf1c464ae312fe0a0c32a621` (PR #83). Preserve the common install
and exact MEL declarations. The native DSO remains a separate composition of
the same provider sources and static adapters, with no link to the common DSO.
Its export map admits the three MEL factories and public `provider.hpp` functions
only. No new public C ABI, adapter SDK, global registry, or live switching.

## Package and runtime

- The ordinary install is unchanged even when both new install options are
  enabled. `NativeFactory` and `CognexProfile` require explicit component
  installs. `GigeMelProviderNative` adds an alternative imported target; it
  uses the common package for the MEL headers, not as a DSO dependency, and
  neither package discovers SDKs. Versioned symlinks follow the common policy.
- Native ELF expects external shared SDK runtimes; installed paths are not
  derived from build SDK directories. Aravis remains 0.8.36, and native deployment
  rejects the linked TSan SDK libraries at configure time. For named native
  selection the version query is offline, and the factory rejects a mismatch
  before module loading. Pleora still requires an external licensed SDK and
  matched GenApi installation; no SDK files or evaluation policies are added.
- The Cognex build is independent of `BUILD_TESTING` and uses the same standalone
  project that exercises the authoring contract. Pass the actual compiler,
  configuration, flags and sanitizer settings; both builds independently compute
  the existing interface closure. Install only the Cognex module binary, never
  authoring internals or test fixtures.

## Selection and lifetime

The parser reads once through the existing bounded regular-file path. It retains
only the exact selected row after validating every row; no caller needs to reopen
or reparse. Version 1 is unchanged. Version 2 allows a single optional bounded
absolute module path per row. Structural validation does not consult backends or
touch modules; a valid nonselected entry cannot trigger either action.

For the selected row the native composition checks availability and SDK version,
rejects module paths for synthetic and built-in profile override attempts, admits
at most one explicitly named module with the existing loader, then checks its
canonical ID and compatibility bit. It uses `make_builtin_catalog(modules)` and
`select_session` to bind the exact device. Only a selected manager keeps its new
backend/profile. The module-side probe and its factory are not shared globally;
the existing pins protect profile destruction and independent state lifecycle,
including navigation and FOV companions. Failures return an empty pointer and
log only known-safe text. All module execution is trusted, not sandboxed.

Both schemas use the existing integer-only manager construction. `Control::init`
alone opens a device. The standalone installed consumer checks native selection
without init, and only synthetic executes the Image lifecycle. It is qualified
in a separate hosted development step, not a new SDK lifecycle registration in
the fixed Aravis instrumented TSan matrix.