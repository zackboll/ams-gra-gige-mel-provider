# GIGE-MEL-PAYLOAD-001 — bounded auxiliary images

## Baseline audit

Fetched `origin/main` at `50fb884dfd0a9ecdbd1268038bea37738958c04f`; PRs
68–73 are included. The merge has the same tree as the reviewed PR #73 HEAD.

| Surface | Existing assumption and proposed boundary |
| --- | --- |
| `backend.hpp`, `pixel_representation.hpp` | The installed contract already distinguishes receiver, product, checked representation/layout, move-only view, and shared retention token. No installed API change. |
| `camera_profile.hpp`, `frame_policy.*`, `mono_free_running.cpp` | Fixed plans declare one image per native channel; native frame facts describe part zero. Keep legacy admission intact; add a bounded component plan and independent container facts, and rebuild matched-C++ modules. |
| `aravis_stream.*`, `aravis_multistream_contract`, wire fixture | A single pop gives one lease and a receiver-local `LeasedBuffer`. Keep one pop owner, decode once, retain one buffer for all components. Never pin the device through a lease. |
| `pleora_device.cpp`, `pleora_stream.*`, `pleora_multistream_contract`, controlled SDK fixtures | A retrieved buffer is returned once and a host slot pins the admitted image. Preserve the PR #73 coordinator/close fences; production fixed plans stay refused. Any controlled multipart copy must use one host slot per payload and establish section memory bounds independently. |
| `frame_delivery.cpp`, `channel_core.cpp`, `stream_state.hpp`, `provider_multistream_tests` | The provider already has one worker per receiver, product-specific routes, admission and buffer pools. Its row copy retires the delivered logical lease before callback; a sibling can still retain the native buffer. No batching or additional routing copy. |

## Evidence boundary

* Plain GVSP image: assembled bytes and standardized image leader fields exposed
  through SDK image accessors. Default admission still rejects anything but
  qualified plain images (Cognex remains Mono8 only).
* GenICam chunks: payload-associated metadata interpreted through chunk layout
  and nodes, not an implicit second image. Aravis has `has_chunks`, chunk data
  lookup and a chunk parser; eBUS has chunk enumeration/access and parsing.
* GVSP multipart: a native leader describes multiple bounded components.
  Aravis 0.8.36 has payload/status, part count/type, per-part geometry/padding,
  PFNC, part data pointer/size, frame ID and SDK times. Its
  `get_part_component_id` is populated with the leader's **Data Purpose ID**,
  not wire Source ID or packet part index (verified in the pinned tarball).
  `get_data` reports SDK received bytes; capacity comes from allocation.
  The pin assembles parts from packet offsets and reports accumulated bytes;
  it does not expose packet-by-packet coverage or original headers to the
  adapter. These facts qualify a controlled sender, not arbitrary wire input.
* eBUS 6.5.3.7155 exposes `GetMultiPartContainer`, section count, section
  Source/Data Purpose/Region IDs, data type, pointer, capacity/effective
  extent and image geometry; writer interfaces can create controlled storage,
  including independently attached sections. Writer sizes are not evidence
  of wire reception. A contiguous receive view cannot be inferred from
  writer section pointers; provenance must come from a known attachment or
  documented SDK receive storage and actual acquired length. The controlled
  copy seam verifies each SDK section against a separately supplied backing
  and populated extent; no production device can select this path.
* GenDC is a different descriptor/data format. Aravis exposes GenDC payload
  categories and buffer-level descriptor/data access; this is not a qualified
  detector component decoder. No GenDC path is selected here.
* Proprietary headers/leaders may be consumed without retention by either SDK.
  Vendor bytes in accessible storage still require a separate ICD and bounds
  proof. Never derive an auxiliary offset from primary packed geometry.

## Admission and lifecycle design

Freeze one declaration per receiver. Each component binds a qualified native
identity to one product, exact PFNC/representation, independent ROI, stride
and extent. Multipart declarations require an exact received extent and
component lengths; initial policy requires every component, rejects unknown
identities, and admits only recognized scalar representations. Explicit fixed
offsets can restrict the image regions when the contract reserves other bytes.
Match by identity, never by position or representation. Validate completion,
payload category, capacity, ranges by subtraction, checked packed row and final
row span, and pairwise disjoint full ranges before constructing any lease.
An SDK accessor's pointer is not proof of provenance; construct views from
the checked original backing, not unchecked component pointers.

Aravis uses one receiver-local retained payload per pop. Pending leases for
just that payload are drained before another pop, or discarded on cancellation.
The pending set is run-local. The shared owner retains the popped SDK buffer
strongly and the original run weakly, so there is no ownership cycle. Its lock
is not held across native wait or consumer code; cleanup never waits on a consumer. The native
buffer returns or frees once when the last owner releases it, on its original
receiver and generation. Bounded backpressure: a slow callback can delay its
siblings and temporarily occupy one native slot; another receiver continues.
The registered MEL buffer is independent and still requires explicit release.
Budget transport capacity once per native buffer, not packed destination sizes
or the number of leases. Bounded descriptor storage adds no pixel copy. The
controlled eBUS path copies validated spans into one host slot and returns the
SDK buffer before offering either component. It does not change the coordinator.

Use controlled two-transport traffic and recorded malformed facts, not a
physical camera. The native block ID is common provenance, not proof of
simultaneous integration. Only the existing virtual clock authorizes positive
fixture MEL delivery. Neither native time observations nor shared payload
membership qualify production timing or cross-transport synchronization.

Before integrating the detector obtain a capture and/or ICD establishing the
exact payload category; component/header identities and where each SDK exposes
them; auxiliary offset, extent and reserved regions; sample organization;
geometry, ROI and pitch; byte order; and exposure timing/block association.
Ambiguous interleaved raw data is not Mono16 imagery. No deinterleaving,
numeric conversion, proprietary header parsing or raw packet interception.