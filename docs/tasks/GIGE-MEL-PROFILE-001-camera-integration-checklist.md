# GIGE-MEL-PROFILE-001 — camera integration checklist

**Planning only.** The [design audit](GIGE-MEL-PROFILE-001-design.md) found no
authorized detector evidence. This checklist does not authorize opening or
operating a camera, writing features or selector/destination registers, or
changing the network. Use existing approved artifacts first. Physical execution
requires separate written scope and independent engineering review.

## Session prerequisites

- [ ] Identify the camera owner, engineering evidence custodian, exact unit and
  approved firmware. Obtain the revision-controlled ICD, GenICam XML, native
  feature dump, representative captures/samples and exposure/timing definition
  through authorized channels. Correlate each artifact to the same model,
  firmware, XML revision, acquisition mode and capture conditions. Resolve
  contradictions with the custodian. Keep original restricted artifacts outside
  Git; record provenance and hashes in the authorized evidence store. Commit
  only approved sanitized descriptions and project-owned regression inputs.
- [ ] Approve a dedicated non-operational network and device reservation. Record
  the exact NIC/route, negotiated link, MTU/packet-size compatibility, receive
  buffer capacity, expected aggregate rate and loss/saturation abort criteria.
  Confirm no competing controller or receive destination, and restrict traffic
  and capture to the approved camera/host link. Keep private addresses,
  credentials and capture logs out of the repository. Do not tune a shared host
  or disable safety controls to make a test pass.
- [ ] Use pinned [Aravis 0.8.36](../aravis-integration.md), matching configured
  host/module toolchain, build identity and profile interface revision 3. Record
  SDK hashes and provider commit/tree. Keep physical test switches off until
  authorized. For read-only work, verify the chosen SDK/open path and observer
  against the authorized traffic policy; an `inspect` label is not proof of
  write-free open. Prefer offline or passive evidence if open claims control or
  selector changes could reach device registers.
- [ ] For a later active session, preapprove command/write scope, timing and
  frame budgets, fault cases, independent wire/readback observer, stop criteria
  and owner-led restoration. Record original authority, selector, destinations,
  transport settings and configuration before any active step. Abort on an
  unexpected command, invalid readback or loss of control; treat uncertain
  cleanup as failure, not restoration success. Verify final state independently.
- [ ] Keep eBUS evaluation separate: establish [SDK entitlement and versions](../pleora-integration.md#external-sdk-provenance-and-license)
  before any use on this camera. Use matching GenApi headers/runtime and a
  separately approved physical qualification plan. No change to the production
  Pleora fixed-plan rejection, and no GenTL streaming in this session plan.

## Required contract observations

“Hardware” means a future **authorized** session if equivalent attributable
evidence cannot be obtained from existing artifacts. “Active” includes commands,
configuration or destination changes; none was authorized or executed here.

| Check | Required evidence and observation method | Acceptance criterion | Responsibility | Remaining blocker / hardware |
| --- | --- | --- | --- | --- |
| Vendor, model, firmware, XML | Compare ICD, exact identity readback and authorized XML export/digest. Observe reported access and version metadata without setting features. | Exact device whitelist and explicit firmware/XML compatibility rule; wrong or missing identity fails, with no fallback. | Profile admission; adapter obtains typed facts. | No identity artifacts; offline review, read-only on unit if absent. |
| Topology, authority and modes | ICD, GVCP discovery/readback and feature inventory; compare channel count and scope, current modes, controller privileges and required rights. Check whether SDK selector is local or wire-visible. | Map both actual channels to stable transports; prove needed modes and least authorized ownership; no side effects hidden in inspection. | Adapter authority and selection; profile policy. | No native readback or control scope; passive/read-only first, active only to qualify ownership if needed. |
| Processed products A and B (each separately) | ICD and authorized payload sample: native identification (including component key or qualified singleton), exact PFNC/namespace, binary32 samples with independent byte-order oracle, width/height/origin, padding, source stride/span. Match SDK facts to the same block on wire. | Both satisfy the existing Float32 descriptor and exact geometry and stride; sample interpretation is byte-exact; no routing by layout or position. | Profile binds native key and geometry; adapter supplies measured facts. | No descriptions/capture; offline first, hardware capture if no representative samples exist. |
| Capacities and frame identity (each transport) | Selected-channel `PayloadSize`, actual SDK allocation/received byte count and wire completion, block IDs and wrap/scope rules. | Allocation capacity and received extent are independently known, bounded by adapter budgets, with exact fixed component regions where required. Truncated or changed input fails closed. Block identity does not imply timing. | Profile declarations; adapter receive and resource limits. | No per-channel evidence; read-only readback plus attributable capture or active receive. |
| Auxiliary location and SDK retention | Identify actual payload category and key in ICD/capture. Reconcile wire offset with offsets from the SDK backing base; check exact byte length, reserved ranges, and retention until last lease retires. Check SDK docs/public accessors; compare wire and SDK bytes of the same received block. | Exact bounded disjoint ranges with owned backing and no spare-capacity assumptions. Do not assume Data Purpose IDs or use packed primary size for the offset. If SDK consumes a leader extension or lacks a supported path, document missing access/decoder and keep unsupported. | Adapter storage proof; profile policy; shared bounds checks. | Unknown location/access; offline first, active receive if no native SDK record exists. |
| Auxiliary representation and association | ICD/sample oracle for encoding, byte order, organization including any interleaving, geometry/stride, and association to processed images and block. | Exact raw bytes with no reorganization; only a qualified scalar UInt16 layout maps to `mono16`. Otherwise record representation/firmware dependency and leave unadvertised. | Profile interpretation; provider keeps existing scalar path. | No sample organization evidence; offline first, approved samples/capture if needed. |
| Fixed configuration and preflight | Read node type, visibility/availability, value, unit, access, scope and bounds for geometry, ROI, format, exposure, rate, trigger/acquisition mode and required camera-specific fields. Compare readbacks before and at start. | Complete field support matrix; fixed geometry never written; unsupported requests fail; actual exposure/rate reported without rounding or assumed synchronization; drift fails closed without corrective writes. | Profile and typed adapter feature service. | No target inventory; read-only if possible. Writable controls require separate active authorization and evidence. |
| Stopped selection and batch startup | ICD and bounded wire/SDK history under approved control: stopped selection, both prepared destinations and one camera-wide Start/Stop with both streams observed. | Save/restore selector; verify each owned destination without taking over a peer. Both receivers deliver under one camera-wide command pair; failure leaves no partially published set. | Existing adapter coordinator; profile declares permissions. | No target sequencing; active unless equivalent qualified evidence exists. |
| Live selection, join, retirement and rejoin | Observe wire/SDK history for each operation, including peer receiver continuity and cleanup. Separate local sibling subscription changes from starting/stopping a native receiver. | No extra Start for join, no Stop for nonfinal retirement; peers continue, rejoin uses a new receiver generation, destination restoration verified. Unsupported operation stays rejected. For batch-only startup, sequential MEL enable remains rejected. | Profile permission bits and coordinator. | No live policy; active unless equivalent qualified evidence exists. |
| Retirement and recovery | Bounded authorized failure/close tests; record new traffic, local ownership, stop outcome, destination/selector readbacks and retained bytes. | One owner, no stale reuse or command replay, held leases remain readable, and cleanup failure is reported/fenced. No implicit restart or control reacquisition. | Adapter coordinator and lease owners; provider lifecycle. | No device failure/cleanup record; active; test-only exception regressions do not qualify hardware. |
| Exposure/timestamp semantics | Clock and exposure ICD plus attributable time observations and independent exposure/event reference. Per product: raw counter domain, unit, width, epoch, rollover, reset/discontinuity and what event is stamped; compare across components/transports. | Demonstrate integration-start and duration mapping with documented uncertainty and handling of discontinuities. Host arrival and matching block IDs are not substitutes. Keep timestamps invalid until separate qualification passes. | Dedicated clock/exposure follow-up; adapter maps only qualified time. | No target timing evidence; active independent measurements needed for production qualification. |
| eBUS capabilities (separate gate) | Licensed, pinned SDK evidence for actual wire reception on both destinations, readable multipart provenance, live join, independent retirement and restoration. | Native SDK/wire evidence per operation; attached memory is not wire evidence. Do not enable production admission as part of this task. | Pleora adapter, same camera profile policy. | Not qualified; separate authorization and hardware plan. |

The [TIME-001A selected observer](../aravis-integration.md#selected-multi-stream-timing-observation-time-001a)
is a fixture-qualified evidence tool, not a detector profile. If separately
authorized, record each receiver's payload occurrence, native block ID and
generation, and each product's parent association. A common payload stamp does
not establish a per-product integration event; a matching block ID on another
transport does not establish correspondence. Keep absent/ambiguous SDK clock
evidence explicit. The selected probe is **active** (control, destinations,
acquisition commands); the detector remains blocked and all items in the
[camera-timing qualification checklist](../aravis-integration.md#camera-timing-qualification-checklist)
still apply.

## Consumer composition acceptance example (not runnable on the detector)

Combine the existing [explicit module composition example](../runtime-selection.md#explicit-module-loading)
with the [standard Image mixed-product example](../consumer-integration.md#capture-float32-and-mono16-under-one-control)
after the contract is established. The installed example is SDK-free and uses
its own smaller manifest; it is **not** a detector session.

1. Select Aravis, load the trusted matched module by absolute path, check its
   exact profile ID and register it without fallback. Bind the exact authorized
   device in `select_session` without opening it.
2. If the proposed IDs are retained, pass `{{{100}, b::float32}, {{200}, b::float32}}`
   to `make_api_manager(settings, backend, agreements)` (`b` is
   `gige_mel::backend`). Product 300 needs no Float32 agreement if admitted as
   `mono16`. Use an independently supplied deployment manifest, not a manifest
   inferred from discovery or fixture dimensions.
3. Use one standard Control. After authorization and native admission, initialize
   it and discover Images. Before any attachment, compare the exact expected
   product-specific MEL UUIDs and complete storage layouts (format, band count,
   stored depth, dimensions, pitch and byte size) with that manifest. `Mono` at
   32 bits alone is not proof of binary32. Reject missing, unexpected or
   mismatched products; do not attach a partial or guessed mapping.
4. Attach through standard MEL, register independent buffers and listeners per
   Image, and enable only under the qualified sequencing and timing policy.
   Use normal callbacks and explicit buffer release; check disable, Standby and
   detach while another route or retained destination is present. Keep the
   physical enable path disabled until all gates pass. For controlled acceptance
   use the existing virtual-clock fixture, not host timestamps on a detector.

Before proposing a module PR, turn the approved facts into sanitized positive
and negative tests: exact identity and firmware, missing/drifted features,
unsupported category, bad layout/order/extent/components, no partial discovery,
no unexpected writes, independently retained source bytes, and exact matched
module load/destruction with no composition-time device I/O. Run the existing
controlled delivery and retirement regressions; do not use them as a substitute
for the provenance above.