# GIGE-MEL-MSTREAM-002 — MEL product routing design

Audited base: fetched `origin/main` at `1fe4b311254d0dcc86de483008fbeb5b85e6a144`.

## Baseline inventory

| Area | Singleton assumption and disposition |
| --- | --- |
| `include/gige_mel/backend.hpp`, `provider.hpp`, synthetic backend | MSTREAM-001 supplies topology and selected starts. Multi synthetic has no legacy configuration; the common provider still reads one. Consume product descriptors, keep installed interfaces and session-wide statistics. |
| `control.cpp`, `control.hpp`, `capabilities.cpp` | Discovery constructs one Image UUID and attaches one of each type. Build the full validated product set before publishing; match Image on UUID and type and keep other attachment policies. |
| `runtime.hpp`, `runtime.cpp`, `channel_core.cpp`, `channel_core.hpp`, `stream_state.hpp` | One mutable geometry, Image response target, strong acquisition owner on its channel and weak Health publication. Keep the mutable geometry and response target only for the legacy pair. Separate Image receive ownership from publication; keep the existing Stack worker exclusive. |
| `frame_delivery.cpp`, `image_channel.cpp` | Single Image destination pool, listener, stream generation and clock history. Freeze attachment delivery state; validate stream generation once per receiver and maintain timestamp history independently per product. Do not duplicate navigation, defect-map or LOS services. |
| `host_buffer.cpp` | Bind and fill are attachment-local, but the address-range reservation ledger is session-wide, including orphans with outstanding delivery. Keep both and retire the source lease before consumer entry. |
| `health_snapshot.cpp`, `c2_channel.cpp`, `tasking.cpp` | Health/BIT, Standby, configuration and tasking rely on the one acquisition slot. Observe all transport ownership and failures; Standby retires all Image/Stack paths without detach or buffer release. Preserve exclusive Stack/tasking ownership. |
| `callback_context.cpp`, Control/runtime destruction | Callback guard spans sessions; weak Control pins during delivery keep attachment teardown out of active callbacks. Continue to drain external retirement, handle the last pin exiting on a worker, and prevent replacing Control while its predecessor is retiring. |

## Identity and discovery

```text
Manager / Control / retained channels ──> Runtime ──> one opened device
Control ──> attached Image channels (one per product), C2, Health, optional Stack/Scheduling
Runtime ──> active transport receivers (one owned receive loop each)
Transport 0 ──> product 100 and product 300 (independent Image publications)
Transport 1 ──> product 200 (independent Image publication)
Channel ──> registered HostBuffers ──> session affinity token, not Runtime
```

Validate the backend topology again at the MEL boundary, including packed MEL
byte counts and ROI/timing constraints. No partial discovery: malformed topology
fails open admission and releases the device; construction failure during MEL
publication keeps the admitted Runtime for retry, but exposes no partial vector.
The legacy one-stream/one-product zero pair keeps UUID `00…01`, label
`<instance>/image`, current readback, commands and metadata. Other product UUIDs
encode the full uint32 product key in network byte order in a separate UUID
namespace from reserved singleton IDs. Identity is session/device-topology local,
not a cross-camera identifier. The mapping is injective and duplicate product
keys are rejected, regardless of enumeration order or transport membership.

## Acquisition, locking and retirement

Lifecycle is serialized by `Runtime::operations`. It may take `state_mutex`
(Health/configuration) and per-receiver routing or channel callback locks in
short, separate scopes. A worker reads the receiver's frozen descriptors and
uses the routing mutex only to snapshot a subscription or update fault state;
it never acquires `operations`. Channel callback admission and draining are
separate from routing. No listener call, join or backend operation takes place
under a routing, callback or snapshot lock. Retirement may hold `operations`
while draining; callback-context mutation entry points reject reentry.

Enable prepares buffers, layout and FOV, then joins the existing receiver or
starts one selected backend receiver. An admitted subscription is visible only
on successful preparation and worker startup. Failure retires staged resources
only; the backend remains the authority for joins and device-wide start/stop.
Workers hold receive state and pin the weak Control and recipient only for
publication. The pin outlives the reservation. External disable closes admission,
removes the subscription and drains its reservations, without waiting for peer
listeners. Detach also closes metadata admission and unbinds buffers. Last
subscription removal cancels receive, joins the worker and stops the backend
receiver. The Health slot is cleared before receiver destruction. On last-owner
Control teardown on a worker, other admitted dispatches
cannot hold Control pins. Self teardown stops the backend and detaches that
thread handle; the worker's remaining scopes retain their own state.

Each frame is validated by source and product key against the receiver's frozen
descriptors before selecting a destination. Bad descriptors are counted and
skipped; validated unsubscribed products do not consume a destination or count
as buffer starvation. Copy packed rows directly into one registered destination;
retire the native lease before invoking the listener. A held destination never
returns to the pool until explicit release, including when the listener throws.
Synchronous dispatch permits a slow listener to delay peers on the same transport,
but neither that delay nor pool exhaustion serializes another transport.

Terminal receive/worker failure faults its transport. Timestamp discontinuity
and listener exceptions retire the affected product path; unrelated healthy
subscriptions continue. A receiver with only one declared product stops on a
product fault. A shared receiver remains available for other products until its
final subscription is removed. Faulted ownership remains visible until explicit
disable, detach or Standby. Restart always requires backend acceptance; a clock-discontinuous
product requires a fresh receiver run. Health/BIT treat any owned fault as
degraded, even with healthy peers. The provider does not attempt native recovery
or invent success when a backend refuses a join or restart.

Nonlegacy products describe fixed views; they do not provide device-wide
CameraCommand/ConfigSet, Image navigation or device-wide Image metadata. FOV is
frozen independently using the existing qualified source or explicitly configured
session pitch contract, and times are not correlated across products. This task
does not expand upstream MEL, matched-C++ profile or installed backend interfaces,
representations, SDK reception, payload interpretation or hardware qualification.