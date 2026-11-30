# GIGE-MEL-PIXEL-002 — Design and baseline audit

Starting `origin/main`: `6fb874288358126d53e0802ad8c7e07e58e7b57b`, tree
`2821147bddc7ce0b747df290c50e8ba1e505b69f` (PRs #68–#70 merged).

| Boundary | Baseline and design |
| --- | --- |
| `pixel_representation.hpp`, `backend.hpp` | The structural validator already recognizes IEEE floating-point widths without integer qualifiers. Add canonical scalar little-endian `float32`; do not change descriptor layout, checked layout/span arithmetic, transport identity, product identity or virtual interfaces. Structural validity alone does not admit a product. |
| `provider.hpp`, `control.cpp`, `capabilities.cpp` | Image admission is an exact Mono8/12/16 allowlist and dereferences integer significant bits. Admit exactly `float32` in the layout helper, but require an immutable, session-scoped list of exact product ID/descriptor pairs at composition. Each entry must identify one actual Float32 product, each Float32 product must have one entry, and duplicates (even identical ones) are errors. Validate before committing open state or publishing any discovery. Existing two-argument composition and upstream factories remain unchanged. |
| `channel_core.cpp`, `stream_state.hpp`, `frame_delivery.cpp` | Geometry and representation are already frozen per route. A transport worker validates actual identity, complete representation, span/stride, generation, and timestamp; copies rows directly into registered MEL memory and retires the lease before invoking the consumer. No new worker or full-frame copy, byte swap, number conversion, sample validation or synchronization. |
| `frame_policy`, `mono_free_running*`, `camera_profile` | Pool and frame layout are already descriptor-driven. Expand exact symbol and numeric PFNC matching, and require the existing `DeviceStreamChannelEndianness=Little` precondition at open/readback/start. Keep exact frame/native identity, plain single-part extent and capacity checks. Mono12's unused-bit check remains Mono12-only. No automatic PixelFormat change, virtual interface expansion or Cognex policy change. |
| Synthetic and recording fixtures | Synthetic currently writes one or two bytes per sample; write the four bytes directly into the existing lease pool. Keep default Mono8, pacing and identity. Supplement the recording fixture with identical Float32 geometries and different bytes on transports 0/1, plus Mono16 on transport 0. Test retained pools, faults and independent routing without synchronization assumptions. |
| Installed consumers | Existing factory callers stay Mono8 by default. A separately composed SDK-free example will independently verify the agreed product mapping and MEL storage before attaching; byte loads and `std::bit_cast` avoid alignment and object-lifetime assumptions. |

## Pinned MEL contract

The unmodified IR MEL closure is pinned to `8d9224519f12b44e0b28815755c56a32a28d24a0`.
`CommonIR_MEL.h` defines `PixelFormat::{Mono,RGB,Bayer}`; none describes sample
encoding. `FrameHeader.h` defines `bitsPerPixel` as the number of bits in each
pixel and requires byte-aligned rows. `Buffer.h` exposes raw `void*` memory, a
byte count, and explicit release; it does not describe typed storage.
`ChannelCapability.h` defines 32-bit unsigned row pitch, image size and buffer
size fields. It describes `bitDepth` as the “bit-depth of the dynamic range of
the images,” with 12 for a 12-bit ADC as an example; it is not simply the
stride-derived storage width (e.g. unpacked Mono12 has depth 12 and stores 16).

Under the explicit bilateral convention, `getBitDepth() == 32` describes the
width of the **image value encoding**: all binary32 sign, exponent and fraction
bits encode image values, without unused storage bits. The ADC example does
not require a physical detector or restrict the field to linear integer
quantization. This is not a claim of detector dynamic range, effective bits,
number of radiometric levels, fraction width or significand precision. MEL
alone cannot tell this encoding from a 32-bit integer one. A consumer must
already agree to the exact session/product representation; no metadata is
repurposed. Publish Mono, one band, 32 header bits/pixel, pitch `W*4` and
image/buffer size `W*H*4`. Preserve integer depth semantics and reject excess
MEL sizes before advertising anything.

## Native identification and evidence plan

[EMVA PFNC 2.5](https://www.emva.org/wp-content/uploads/GenICam_PFNC_2_5.pdf)
(2026-11-04), §5, defines `f` as binary floating point compatible with IEC
60559; omitted means unsigned. The [EMVA Pixel Format Names and Values
register](https://www.emva.org/wp-content/uploads/GenICamPixelFormatValues.pdf)
(2026-05-13) assigns `Mono32f=0x0120012F`, `Data32f=0x0120011C`,
`Mono32=0x01200111`, and `Coord3D_A32f=0x012000BD`. Admit only `Mono32f`; the
other exact codes are not scalar Float32 image declarations in this profile.
The occupied width field is 32 for all four, so it cannot identify encoding.
The numeric code also does not establish byte order. Stream image order must
come from the independent native feature, not host order, GenApi register
endianness or a user assertion in the MEL agreement.

- **Aravis 0.8.36** (`97ff5e330919d7a44b871df4eda669feeafdf342`): no named
  `Mono32f`/`Data32f` constant or stock Fake generator. `ArvPixelFormat` is a
  numeric value; Fake payload capacity uses `ARV_PIXEL_FORMAT_BIT_PER_PIXEL`
  (occupied width). `arvgvstream.c` forwards the GVSP numeric identity, geometry
  and padding into part 0, assigning the actual received bytes to the plain
  image part; `arvbuffer.c` exposes the part and total receive lengths separately.
  The existing adapter already reads these facts and knows the allocated
  capacity independently. Use only real SDK-reported extents for receive
  qualification: Fake's custom fill has no public received-length setter.
  The network simulator sends from Fake's calculated payload capacity, so a
  public fill callback can populate the outgoing allocation and the receiving
  `ArvGvStream` independently measures the actual UDP image. The fixture
  arranges the simulated format and stream-order declarations via the public
  GenApi DOM; the existing decoded-facts hook observes but does not replace
  facts. The stock sender sets both padding fields to zero. Keep the retained
  native stream/buffer lease, with no new staging copy. Nonzero Aravis Float32
  wire padding remains unqualified by this fixture.
- **Pleora eBUS Pv 6.5.3.7155 / GenApi 3.4.1**: `PvPixelType.h` names Mono32
  but not Mono32f or Data32f. The public `PvImage::Alloc` probe at 7×3 with
  three bytes X padding reports success for exact numeric Mono32f, returns the
  same `GetPixelType`, 32 `GetBitsPerPixel`, 93 `GetImageSize` bytes and
  sufficient capacity. `PixelTypeToString` calls it `CustomPixel_0x120012f`;
  this demonstrates generic numeric storage, not semantic recognition.
  Data32f likewise allocates as generic numeric storage, which does not admit
  it. Test the actual SDK buffer through the bounded host-copy path and verify
  native retirement. No evidence yet of licensed/live GVSP Float32 receive.
- **GenTL 1.6**: the existing controlled producer's GenApi value and stream
  endian features can establish read-only open/profile admission. Its register
  byte order is independent of sample order. Do not add streaming, remote
  acquisition, writes, or a new producer claim.

All native testing is local SDK/controlled-fixture work. Neither synthetic
evidence nor fabricated decoded facts qualify native reception. Test-clock
delivery does not qualify production timestamps, and nothing in this task
requires a physical camera, auxiliary decoding, or native multi-stream work.