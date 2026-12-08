# GIGE-MEL-PAYLOAD-001 — validation

Starting and final base: `50fb884dfd0a9ecdbd1268038bea37738958c04f`.
Implementation tested: `7da444f2ef64e56d7c9c2b499c2231cad4397bc0`, tree
`fcd9a86ceba31cc47337f6cd0f62ae497b6e95a0`. Follow-up records are documentation only.
See the [design audit](GIGE-MEL-PAYLOAD-001-design.md) for API and ownership
boundaries. All tests use controlled inputs; no physical camera was operated.

## Fixture contracts and native evidence

**Aravis 0.8.36 / actual loopback GVSP.** `AuxGvsp` is a project-only model.
Transport 0 emits multipart type `0x000a` with extended IDs: 20-byte packet
header, a 12-byte leader prefix and two 48-byte part records; successive
packet IDs are 0 (leader, part count 2), 1 and 2 (type 7, with 8-byte multipart
data headers), and 3 (trailer). Numeric header fields are big-endian. Both
parts are scalar 2-D images with native Source ID 9; Data Purpose IDs 21 and
47 identify the primary and auxiliary regardless of the shared Source ID.
The fixture data packets carry absolute assembled offsets 0 and 168. The
adapter uses the SDK's original buffer base, received length, part pointers,
lengths and public component metadata, not private SDK structs or injected
facts. The separately frozen expected offsets are not used to locate bytes.

| Transport / product | Format / geometry (ROI origin 0,0) | Native stride | Native part range / readable bytes | Packed pitch |
| --- | --- | ---: | --- | ---: |
| 0 / 100 | PFNC `0x0120012f` Float32, 13×3 | 56 | `[0,168)` / 164 | 52 |
| 0 / 300 | PFNC `0x01100007` UInt16, 5×2 | 14 | `[168,196)` / 24 | 10 |
| 1 / 200 | Plain PFNC `0x0120012f` Float32, 13×3 | 52 | `[0,156)` / 156 | 52 |

Both capacities and actual full received extents are 196/156 bytes on the
respective receivers. Word order is independently checked by the controlled
stream readback at open and start. Padding bytes are `0xee`; final primary
padding separates its last image byte from the auxiliary region. Final padding
is never leased. Float32 uses the shared deterministic binary32 bit-pattern
fixture (including signed zeros, subnormals, finite values, infinities and
distinct NaNs); auxiliary little-endian words are `0000 0001 00ff 0100 0fff
1000 7fff 8000 fffe ffff`. No sample values are converted. The native frame ID
is retained across the two leases; SDK clock observations do not qualify time.

**eBUS 6.5.3.7155 / controlled SDK memory, not wire.** The eBUS writer attaches
two real `PvMultiPart2DImage` sections in reverse order to owned memory. Image
regions `[16,184)` and `[196,224)` preserve the same geometries and IDs; the
prefix, interpart gap, and trailer are reserved. Capacity is 256, with 232
populated bytes in this recorded backing. The attachments use Source ID 9
and Region ID 2; Data Purpose is the qualified key. Both section metadata and
the independent received/storage record are checked. In this writer mode,
`GetDataPointer()` is null for the whole buffer and `GetAcquiredSize()` is zero;
section sizes/pointers are usable but neither buffer size nor their sum proves
contiguous acquired coverage. The controlled source must explicitly supply
the backing and populated length. Each retrieved SDK object is returned once
before publishing either sibling; the test overwrites native memory then
verifies the retained host bytes. Release failure discards every staged lease
without replay. Production fixed-plan rejection and PR #73 fences remain.

**SDK-free recorded facts.** Capacity 96, received length 92; `[0,16)` header,
`[44,56)` gap and `[84,92)` trailer. Two identical 3×2 Float32 layouts with
stride 16 and span 28 occupy `[16,44)` and `[56,84)`; purposes 42 and 11 are
presented in reverse order. This deliberately separates identity from part
position, format and geometry. Recorded negatives exercise whole-payload and
component truncation, overflow, out-of-range offsets, overlap, reserved-byte
crossing, duplicate/unknown/missing identities, wrong representation/order,
geometry, stride, completion/category, mapping and generation. The validator
reads no pixels and constructs no leases on any outcome.

## Delivery and retirement results

* Native loopback negatives (wrong format, duplicate/unknown purpose, short
  or missing part data) publish no healthy sibling. The recorded suite covers
  bounds that cannot be independently injected through public SDK setters.
* Aravis weak finalization counts prove one final retirement per native buffer
  across both release orders, pending cancellation, local stop, rejoin,
  concurrent close/receive, and retention across close. No stale recycling.
  A single run holds at most three siblings of one payload (one in this case).
* Standard MEL discovery yields three product-specific UUIDs, separate
  destinations and listeners, and exactly two receivers. Float32 agreements
  cover products 100 and 200 only. Capabilities, FrameHeaders, virtual-clock
  evidence, source-view retirement and exact packed sample bytes are checked.
  The primary and auxiliary can each continue while the other is disabled or
  out of destination buffers. A held primary callback delays auxiliary
  publication but not transport 1. The last transport-0 subscription retires
  that receiver only; the final device subscription stops camera acquisition.

## Remaining qualification boundary

The shared validator is intentionally not a GVSP packet validator. Aravis's
assembled extent and status do not expose individual packet coverage or raw
headers. No claim is made about arbitrary vendor extensions, GenDC, chunks,
eBUS native multipart reception, physical throughput, or the target detector's
raw sample geometry and time association. A detector ICD/capture and matching
SDK evidence are required before physical integration; no deinterleaving or
production timestamp mapping is implemented.