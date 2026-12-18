# GIGE-MEL-SURFACE-001 — MEL surface inventory design

## Scope and authority

Audit the native C++ camera-to-IR-MEL provider (not the consumer bridge).
The refreshed base was `6ac2da9`, the merge of PR #91, in a new feature worktree.
No provider, public interface, schema, adapter, acquisition or timing change
belongs in this task. Do not qualify an implementation solely from a pure
virtual override, a capability enum value or a declared data type.

The [upstream lock](../traceability/upstream-lock.json) is the independent
interface census. Its IR/Common revisions and tree IDs are rendered in the
[dashboard](../mel-completeness.md); the [manifest](../../third_party/manifest.json)
also pins the AMS Math include closure (`00be45190f0e47d268cece8b8c2f8fb58b5418d2`),
which contributes value types, not MEL entry points. Inspect complete upstream
trees, not just the vendored headers or provider implementations. The Common
MEL exception utility and the security event value hierarchy's virtual methods
are not provider surfaces. Common version/state/BIT/time/navigation/error
payloads constrain implementations but do not supply another Admin interface.
No unrelated specification or new upstream revision was used.

The declaration scan reconciles virtuals, overrides and C-linkage entry points
against lock locations on the vendored closure or both exact full checkouts.
The existing traceability checker verifies signature, tag, revision and pinned
source identity. Manually cross-check class inheritance/`using`, nonvirtual
registry/loader members and type aliases, ordinary/deleted special members and
supporting types. The scan is deliberately not a C++ parser; a future pin or
nonmatching declaration style requires renewed manual inspection.

The [coverage overlay](../traceability/README.md#implementation-completeness-overlay)
keeps deployment applicability and historical evidence in the existing records.
Methods in scoped but absent families stay in the denominator; consumer methods
and alternate architecture declarations have explicit excluded dispositions.
The dashboard alone publishes the derived totals. `onImage` and `onImageStack`
are provider invocation obligations, not implementations of service listeners.

## Contract probes and decisions

| Contract | Source and evidence boundary | Open decision |
| --- | --- | --- |
| Admin and session lifecycle | Factories validate instance/manager identity, defer I/O to `Control::init`, and use a shared runtime. Control owns retirement; buffer wrappers do not own service allocation. Loader and retained-handle tests exercise the graph, not manager-first final close. | Arbitrary alternate aperture IDs and a cross-implementation version packing policy are not specified here. |
| Channel and configuration | Common channel code resolves flags/registration, callback closure and delivery. `Config` selects an advertised channel; C2 ConfigSet and both CameraCommand paths perform validated transactions/readback. Mode and unsupported C2 reserve status before unlocking; do not infer that this is guaranteed by all configuration paths. | Non-frame buffers: upstream calls them Required but describes frame storage; verify C2/Scheduling/Health error precedence. Confirm which command outcomes must be emitted when detach races. Project ConfigSet schema and correlation rules are not upstream requirements. |
| Health/BIT | Source contains operational software snapshots, status subscriptions, one observed software BIT and current faults. Tests inspect acceptance and completion/fault results and actual rejection codes; this is not hardware BIT. | Missing metadata enumerators (also calibration/NUC); actual hardware/discrete/audit sources, authorization, catalogue and recovery semantics. No reserved values or synthetic events. |
| Image/Stack | Provider validates product IDs, exact payload/layout, frozen exposure and time/generation before copying. Header carries exposure/time, geometry, storage bits, face/FOV and lineage for the admitted product; defaults/empty sensor inertial/navigation/band fields are not calibrated observations. The separate Stack delivery consumes a source-formed volume. SDK-free tests hold buffers across detach, exhaust the pool and assert exact payloads. DEPLOY-005 observes plain/multipart on an isolated native factory, while DEPLOY-004 retains the production fail-closed boundary. | Resolve time/event/domain on hardware; agree required Stack class availability when no source exists, actual TSI and field semantics, and service listener reuse. Do not concatenate ordinary frames into a Stack. |
| Optics/navigation | Frozen session/product FOV and optional LOS observations have virtual fixtures. Legacy navigation validates and stores the latest report and issues receipt; optional `INavigationSink` acceptance is separate. Native fixed products do not establish navigation linkage. | Agree installation facts, calibration and coordinate/time provenance, fixed-product association and whether receipt, sensor acceptance or downstream processing is required. Default source fields are not a navigation or optics claim. |
| Task/mission behavior | Source session is exclusive with acquisition; real fixture admission/active phase/cancel/retire is distinct from MEL `ExecuteTaskAck`, which is admission only. Unsupported scan/track/list futures bypass the admission checks applicable to the implemented stare/abort paths. Track and Instrumentation do not attach at all. | No authoritative current-vs-targeted AbortTask identity accessor; Task enum lacks an obvious stare value. Scheduling class tag vs scan/stare member tags, queue-zero semantics outside the local profile, event/performance mapping, Track candidate routing and Instrumentation meanings require upstream/profile decisions. |

## Unsupported-operation completion policy

Keep the pinned signature, decide admission and error precedence per declaration,
and prove state/ownership are unchanged by a rejected action. A future must
settle with the pinned `ErrorOr` type (`ErrorCode::Unsupported` for a supported
request path with an unavailable device function); a synchronous unimplemented
metadata registration whose declaration says so returns `Return::NotSupported`
and must not retain or call the consumer. `Return::NotImplemented` has a distinct
meaning in CommonIR_MEL and is not a blanket substitute. Use the documented
ready typed rejection and C2 correlation contract where applicable, not a
fabricated response, Health record, time, future success or task completion.
Use the commit-pinned declaration plus `CommonMEL.h`, `Error.h` or the IR `Return`
definition for the result basis. The declaration is authoritative for its own
callback rules; C2 correlation, validation order, and how unsupported callbacks
interact with null/reentry/detach are not uniformly specified upstream. Document
local policy and get a profile decision before changing it.

Complete generic inherited buffer/state validation and correlated dispatch first.
Make Scheduling rejections consistent, but don't accept work or expose fake
codes to create a stub. Design missing family surfaces around real admission or
explicit unavailability, not discovery of placeholders: ask upstream how a
required class with no usable source is to be represented. For delegated inputs,
choose static profile facts before adding a virtual interface; use existing
backend contracts where appropriate. Honest no-source stubs remain preferable
for optional unsupported operations. A required but unfulfillable callback can
be a correctly returning callable stub while remaining a conformance blocker.

Review the [ordered backlog](../mel-completion-backlog.md) and
[integration matrix](../camera-integration-boundary.md) as the next implementation
plan. Proprietary detector integration is intentionally external and optional.