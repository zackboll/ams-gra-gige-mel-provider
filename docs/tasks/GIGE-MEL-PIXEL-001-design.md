# GIGE-MEL-PIXEL-001 — Design and baseline audit

Audited `origin/main` at `5e2a5d5660b88d75d752f6bb0cc18f90e87f2f69`
(tree `7047622cbabebafcd3f0f5959917c4c70fe8b731`), after both MSTREAM merges.

| Boundary | Existing assumption and planned change |
| --- | --- |
| Installed `backend.hpp` | An exhaustive two-value `PixelFormat` determines layout; frames separately carry stored bits, significant bits, bands and byte order. Replace with one descriptor in capabilities (singleton view), products, and frames. Topology validates structural storage and source span, not MEL support. Stack declarations are a separate, strictly Mono8 contract. |
| `frame_policy` / `camera_profile` / `mono_free_running*` | Pool budgets use native `PayloadSize` but compare against enum-dependent packed bytes; frame admission separately recomputes stride/span and interprets two PFNC values. Replace with checked shared storage math and equality of admitted and observed descriptors. Require symbolic and numeric format agreement and explicit Little stream order for words. Preserve snapshot/readback, write guards and acquisition preflight. |
| `control`, `capabilities`, `channel_core`, `stream_state`, `frame_delivery` | Discovery/enable compute MEL sizes and freeze `ImageRoute`; delivery compares several duplicate fields and calculates the source span separately. Freeze the complete descriptor per route and check it before touching the destination. Preserve the transport/product lookup, source retirement before callback, registered-buffer lifetimes, and existing timestamp/geometry admission. |
| Aravis | SDK PFNC, part geometry and X padding are observed; Mono12 order was assigned after profile admission, not read from the image buffer. Use the current SDK format to establish representation and the preflight-qualified order for word data. Keep strict plain-image extent, part and buffer checks and the return-to-stream lease. PGM diagnostic remains Mono8. |
| Pleora | `PvImage` supplies pixel type, occupied bits and padding; significant bits/order were populated from the selected enum. Map actual SDK type and cross-check occupied bits; preserve native retirement, bounded host copy and device-wide start/stop. Retain Mono12 unused-bit checks without applying them to full-width Mono16. |
| GenTL | Read-only backend uses the shared profile and GenApi access. Add numeric enumeration readback; no streaming is admitted. The separate producer diagnostic intentionally keeps its Mono8 probe gate. |
| Synthetic and recording fixtures | Two-byte generator assumes Mono12. Add an explicit Mono16 selection and full-range byte pattern. Fix allocation when fixed stride is supplied without a span: allocate the checked minimum span including all inter-row padding. Leave the original two-stream fixture intact; exercise all three representations in the routing fixture. |
| Cognex, profile modules, examples and diagnostics | Cognex requires actual Mono8 and must remain narrower than the generic profile; preserve identity, discrete rates and its diagnostic restriction. Update matched-C++ overrides and teaching fixtures; recompile backend embedders and modules. MEL-only consumers retain the same headers and factory ABI. |

## Proposed contract

The descriptor describes uniform, unpacked samples (encoding, byte-multiple
storage width, integer significant bits, byte order and alignment) and uniform
pixel components (scalar, interleaved or planar). Structural validation at
image-layout and discovery boundaries is independent of publication; a Float32
scalar or uniform component planes can be sized without new format enumerators.
There is no packed decoding, subsampling or heterogeneous component support.
Use an explicit native format identity in native evidence, separate from the
normalized sample descriptor. A vendor namespace plus code can identify future
vendor evidence without treating it as PFNC; there is no vendor decoder here.

EMVA's [GenICam Pixel Format Values table](https://www.emva.org/wp-content/uploads/GenICamPixelFormatValues.pdf)
lists Mono8 `0x01080001`, unpacked Mono12 `0x01100005`, and Mono16 `0x01100007`.
The values match Aravis 0.8.36 `arvenums.h` and Pleora eBUS 6.5.3.7155
`PvPixelType.h`. Assert those SDK mappings at build time. Occupied bits alone
do not imply signedness, significant bits, byte order or detector ADC range.
Native word order must be observed at preflight; there is no byte swapping.

Destination rows are tight. Native stride and the minimum readable image span
are separate from the transport payload extent and destination capacity. For
plain native images preserve the no-prefix, no-tail, single-part rule (final
row padding can be present or absent). Multi-plane sizing describes consecutive
uniform planes only and grants no publication or native extraction capability.

```text
device -> transport(s) -> logical product (frozen representation) -> MEL channel
            receiver -> source lease -> validate route/representation/span/time
                     -> copy rows directly into registered destination
                     -> retire source lease -> callback -> explicit MEL release
```

MEL publication explicitly admits only scalar unsigned Mono8, little-endian
LSB-aligned unpacked Mono12, and full-width little-endian Mono16. MEL capability
bit depth is the profile's declared sample range; the frame header reports
storage width. `Mono` plus storage width does not encode signedness or floating
point. No additional routing worker, staging image, or format conversion is
needed. Timing and FOV remain independent evidence.

The installed backend interface and matched-C++ module inputs change; there
will be no second authoritative legacy field. Include the descriptor header in
the module identity closure and test both compatibility and stale identity
rejection. Keep the pinned upstream MEL declarations and factories unchanged.

## Qualification plan

Exercise descriptor/overflow, plain native layout, explicit byte order and ID
negatives, and mixed-product byte-exact MEL acquisition, including Mono12 and
Mono16 with equal storage width. Run SDK-free GCC Debug/Release, Clang and
sanitizers; native Aravis Fake/loopback and Pleora host-copy fixtures; GenTL
read-only regressions; module, install, isolation, documentation and integrity
checks. Fixture byte evidence is not physical or production timing evidence.