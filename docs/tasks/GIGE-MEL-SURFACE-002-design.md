# GIGE-MEL-SURFACE-002 — Inherited buffer contracts

## Authority and scope

Refreshed `origin/main`: PR #92 merge `5fad0550eff5dabb5ace211d457871c4584446e4`,
tree `714c4046ab9c508441598bdf885c9b8378e14c22`. The full pinned trees were
checked out separately: IR MEL `8d9224519f12b44e0b28815755c56a32a28d24a0`
(`bfc72a6a2e1929db9a90c0af78328085fb0ae3ec`) and Common MEL
`f6908437d8fd2f7fb69896f9eb9cfd272d10c439`
(`f1f146d79f03a2ca0a59412aaf3d2c6d7dfba40f`). Neither pin changes.

- IR `Channel.h:42–59` marks both methods required and describes frame data on
  the channel's **image stream**. Registration is before enable or after disable;
  the invalid-pointer comment uses legacy `Error_E::MEL_BAD_POINTER` wording.
  The actual synchronous signature returns IR `Return`; use `Return::BadPointer`
  on the frame path where applicable, not a legacy literal. Unregistration has
  no explicit error or enable-state ordering in the declaration.
- IR `CommonIR_MEL.h:398–424` defines `Success`, `BadPointer`, `Fail`,
  `NotSupported` (unsupported by this implementation) and `NotImplemented`
  (supported but not implemented). `BufferFlag` names Host/GPU/RDMA but does
  not require all three to be admitted. Common MEL `CommonMEL.h`/`Error.h`
  describe request/future and `ErrorCode` types, not these synchronous returns;
  there is no `Return::InvalidState`.
- IR `Buffer.h:27–95` declares initialization, address/size/context access,
  flags and explicit post-delivery `release()`. It does not define channel
  affinity, supported memory kinds or a priority among competing errors.
- Image, StackedImage, C2, HealthStatus, Scheduling, Track and Instrumentation
  virtually inherit `Channel` without overriding either declaration. The
  Image and Stack listeners supply frame destinations' only delivery paths.
  C2/Health/Scheduling deal in commands and/or metadata, not frames. In
  particular, C2 discovery geometry does not make it an Image stream. Track
  and Instrumentation do not attach today; reuse this rejection on future
  non-frame façades unless a separate reviewed delivery contract says otherwise.

## Before/after matrix

Rows are ordered within each group: the first matching condition wins. `Both`
means register and unregister. `Any buffer` includes same/foreign manager,
null, uninitialized, bound to Image or Stack, and consumer-held. Baseline
provider behavior is in `ChannelCore` (both methods), `HostBuffer::bind` and
`ControlImpl` retirement. Health has no separate buffer override; its special
case was in `ChannelCore`, and the same base served the other four live families.

| Family | Operation | Lifecycle / input condition | Actual baseline | Expected after / correction | Basis |
| --- | --- | --- | --- | --- | --- |
| All five live families | Both | Provider callback/sink reentry, Control unavailable/closing, or detached; any buffer | `Fail` | `Fail`; unchanged | Existing provider admission, before the operation lock on reentry or missing Control; detach checked under lock |
| Health | Both | Attached, disabled (including after enable) or enabled; any buffer | `NotSupported` | `NotSupported`; unchanged | Existing Health contract reused as local policy |
| C2 and Scheduling | Register | Attached, disabled (including after enable); any buffer | `NotSupported` | `NotSupported`; unchanged | No frame delivery contract |
| C2 and Scheduling | Unregister | Attached, disabled (including after enable); any buffer | `BadPointer` (empty pool) | `NotSupported`; no pool search | Same semantics as Health; not a pointer/ownership error |
| C2 and Scheduling | Both | Attached, enabled; any buffer | `Fail` | `NotSupported`; enable state immaterial | Same semantics as Health; not an enabled-channel mutation |
| Image and source-admitted Stack | Both | Attached, enabled; any buffer | `Fail` | `Fail`; unchanged | Registration timing in `Channel.h`; existing provider unregistration rule and error priority |
| Image and source-admitted Stack | Register | Attached, disabled; null or wrong wrapper type | `BadPointer` | Unchanged | Upstream invalid-pointer comment, local type check |
| Image and source-admitted Stack | Register | Disabled; valid wrapper type but full pool | `Fail` | Unchanged | Local pool limit, before inspecting the wrapper |
| Image and source-admitted Stack | Register | Disabled, pool not full; foreign, uninitialized or undersized | `BadPointer` | Unchanged | Local affinity and capacity policy |
| Image and source-admitted Stack | Register | Disabled, earlier checks pass; already bound (including duplicate), held or filling | `Fail` | Unchanged | Local ownership policy; explicit release from `Buffer.h` |
| Image and source-admitted Stack | Register | Disabled, idle/unbound and otherwise valid; flags not exactly Host | `NotSupported` | Unchanged | Local supported memory scope |
| Image and source-admitted Stack | Register | Disabled; otherwise eligible Host destination overlapping reserved memory | `Fail` | Unchanged | Local overlap policy, including retired-but-held memory |
| Image and source-admitted Stack | Register | Disabled; eligible nonoverlapping Host destination | `Success` | Unchanged | Upstream frame operation, existing Host admission |
| Image and source-admitted Stack | Unregister | Disabled; not a pool member (including null/foreign) | `BadPointer` | Unchanged | Local membership policy; no affinity conversion or release |
| Image and source-admitted Stack | Unregister | Disabled; member outstanding / idle | `Fail` / `Success` | Unchanged | Protect consumer delivery; only idle member is unbound |
| Track and Instrumentation | Both | No provider façade, no attachable handle | Not callable | Not callable; future reuse only | Out of task scope; no advertisement or simulated acceptance |

## Decision and compatibility

Use one private frame-family predicate in the two base implementations after
the existing admission gates, before enablement, buffer inspection or pool
access. No additional lock, virtual override, public API, profile field or
source operation. The frame path retains the same order, errors and ownership
transitions, including retained bytes until `Buffer::release()` even after
detach. This change does not broaden memory types, modify copy-first delivery,
or touch Float32 agreements, timestamp admission or acquisition. A runtime in
Standby is not inherently detached; attached non-frame handles still reject
both calls with `NotSupported`.

Upstream does not settle the scope of the `@Required` wording on non-frame
families or require a winner when non-frame scope, invalid arguments and
lifecycle overlap. The existing Health policy and the shared handle gates
resolve the provider-local choice: does this *admitted* channel have a frame
pool? Returning `BadPointer` first would make the result depend on irrelevant
storage, suggest that supplying a different buffer could succeed and break
existing Health null behavior. Returning `Fail` for an enabled non-frame
channel implies that disabling might make the operation available; accepting a
buffer has no defined use. Returning `NotSupported` even on retired handles
or callback reentry would break common admission behavior. Clients that
special-case C2/Scheduling `Fail` or `BadPointer` on otherwise attached handles
must now handle `NotSupported`. No successful input loses support.

The wider upstream conformance decision remains open: confirm whether the
required inherited wording permits non-frame rejection and what scope, if any,
GPU/RDMA or other external-memory registration/unregistration must cover. If
non-frame registration is required, an upstream delivery/use and ownership
contract is needed; this provider will not invent one. Both rows remain
`PARTIAL`, not because there is remaining C2/Health/Scheduling generic work,
but because the full applicable upstream contract is not established. No
denominator or unrelated classification changes. See the
[validation record](GIGE-MEL-SURFACE-002-validation.md) for boundary tests.

## Qualification boundaries

The hosted stock-library TSan configuration and the unsuppressed instrumented
Aravis matrix are complementary, not interchangeable. The Aravis step in
[`ci.yml`](../../.github/workflows/ci.yml) adds only `GIGE_MEL_BUILD_ARAVIS=ON`
to the `tsan` preset. It uses stock Aravis and GLib and retains the existing
test-scoped suppressions. The separate
[`aravis-instrumented-tsan.yml`](../../.github/workflows/aravis-instrumented-tsan.yml)
job instruments those libraries and enables the native and test-time factories;
its matrix covers native agreement admission and controlled Image delivery
without those suppressions. The test-time artifact is not installed or a
substitute for production timestamp validation.

The original local stock TSan build inadvertently included the native and
test-time factories. A separate SDK-free GCC Debug build also lost its preset
settings when CMake reset a reused cache. Neither configuration is accepted as
the intended qualification lane. Fresh, separately recorded builds on the
unchanged candidate passed both intended lanes without changing the code,
tests, suppressions or workflows. The original results and the unresolved Fake
stream timing/delivery finding remain in the
[validation record](GIGE-MEL-SURFACE-002-validation.md#retained-attempts-and-open-findings).