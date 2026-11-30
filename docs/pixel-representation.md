# Image pixel representation

An Image product declares the interpretation of the bytes it returns. The
physical device, transport receiver, logical product, representation, and MEL
channel identity are independent. Multiple products can share a receiver even
if their representations differ. The provider freezes each product descriptor
in its Image route and compares every received descriptor against that route.
Equal byte counts or container widths do not imply equal representations.

## Representation and storage

[`PixelRepresentation`](../include/gige_mel/pixel_representation.hpp) combines:

- Sample encoding: unsigned integer, signed integer, or IEEE-754 floating point.
- Storage bits per sample: a nonzero multiple of eight in this unpacked model.
- Optional integer significant bits: the declared sample range, not detector
  ADC resolution or floating-point mantissa precision. Sub-width integers
  require an explicit LSB or MSB alignment; full-width and unspecified-range
  integers, and floats, use no alignment qualifier.
- Explicit little or big byte order for multibyte samples; byte order is not
  applicable to an octet. Unspecified order is not an admitted layout.
- Uniform component count and organization: one scalar, multiple components
  interleaved per spatial pixel, or consecutive full-resolution planes.

`valid_representation()` and `image_layout()` reject inconsistent descriptors.
`image_layout()` checks packed row, plane and total byte counts and gives plane
offsets. For scalar/interleaved images `minimum_source_span()` checks the native
pitch and computes `(height - 1) × stride + row_bytes`. Trailing padding on the
last row is not required. Packed plane offsets do not describe arbitrary pitched
native planes. The transport payload can be larger than a logical image; the
current native profiles nonetheless require a complete, plain single-image
payload with no prefix, chunks, extra parts or unrelated trailer. Host leases
describe readable image bytes; MEL registered capacity is checked separately.

For example, a 640×480 little-endian Float32 scalar layout can already be sized:

```cpp
#include <gige_mel/pixel_representation.hpp>
namespace b = gige_mel::backend;
constexpr b::PixelRepresentation float32{{b::SampleEncoding::ieee754_float,
    32, std::nullopt, b::ByteOrder::little_endian, b::BitAlignment::not_applicable}};
static_assert(b::image_layout(float32, 640, 480)->row_bytes == 2560);
```

This is **layout only**: no Float32 acquisition, normalization or MEL
publication. Packed samples, heterogeneous/subsampled components, multicomponent
publication, plane extraction and deinterleaving are not implemented.

## Native evidence and publication

Camera profiles decide which native identities, representations and acquisition
modes they admit. The adapters read actual feature and buffer evidence, map SDK
pixel types, check the native readable extent and own any native decoding.
`NativeFormatIdentity` distinguishes standard PFNC codes from codes scoped by a
vendor namespace. No vendor decoder is implemented. A PFNC code is not proof of
byte order, geometry, spectral meaning or actual detector range. The shared
monochrome profile requires symbolic/numeric `PixelFormat` agreement and
`DeviceStreamChannelEndianness=Little` for words. It never changes the selected
format. A previously opened product must be reopened if format identity or order
changes. Unknown identities and mismatched buffer representations are rejected.

| Convenience descriptor | Native PFNC | Significant / stored bits | MEL layout |
| --- | --- | --- | --- |
| `mono8` | `0x01080001` | 8 / 8 | `Mono`, one band, `width` bytes per row |
| `mono12` | `0x01100005` | 12 / 16 | `Mono`, one band, `width × 2`, little-endian, LSB aligned, unused high nibble zero |
| `mono16` | `0x01100007` | 16 / 16 | `Mono`, one band, `width × 2`, little-endian, all bit patterns allowed |

The common provider has no native format mapping. It admits only these three
normalized, one-band representations, checks MEL size fields, and copies rows
directly to a registered host buffer. It does not swap bytes, convert numbers
or inspect individual samples for unused-bit validity; the native monochrome
adapters check that for Mono12. The source lease is retired before callback
entry; the MEL buffer remains held until the consumer explicitly releases it.
MEL capability bit depth is the declared significant bit count; the frame
header gives storage bits per spatial pixel. `Mono` plus storage width does not
communicate signedness or float encoding. Future Float32 publication needs an
explicit consumer interpretation contract before admission.

Default synthetic remains Mono8. Use `SyntheticOptions::representation =
gige_mel::backend::mono16` for the full-range SDK-free fixture (virtual timing).
Pinned Aravis Fake and controlled Pleora SDK buffers exercise Mono16 source
leases; positive native-fixture MEL delivery uses only test clocks. Native
production timestamps remain unqualified. GenTL uses read-only feature
admission, not streaming. The characterized Cognex profile remains Mono8-only.

## Extending and rebuilding

Construct a descriptor for the samples, check storage geometry, qualify native
format identity, byte order and lifetime in the adapter, and admit it explicitly
in the camera profile. Publication is a separate decision: qualify consumer
interpretation, MEL bounds, ownership and rejection tests before broadening it.
No new format enumerator is needed just to size another representation.

This is a deliberate project C++ source/ABI change. The old `PixelFormat` and
`pixel_format` fields are removed, as are `CameraCapabilities::mono8` and
the duplicate `FrameDescriptor` fields `storage_bits_per_pixel`,
`significant_bits_per_pixel`, `bands`, and `byte_order`. Use the
`representation` member of `CameraCapabilities`, `ImageProductDescriptor`,
`FrameDescriptor` and `SyntheticOptions`; use `ImageLayout` for derived storage
geometry. `image_layout()` takes the descriptor, and `SyntheticOptions` can
declare a fixed source row pitch. Recompile any client of the installed backend
interface, including backend embedders and projects passing these values across
the provider boundary. There is no legacy enum or second authoritative field.

The matched-C++ profile interface additionally changes `validate_frame()` and
`NativeFrameFacts`; `IDeviceFeatures` gains numeric enum readback, and the
monochrome snapshot stores the selected code and availability. Independently
built profile modules must be rebuilt at this source revision with matched
toolchain and flags; the build identity closure rejects stale modules before
factory use. The upstream MEL declarations, standard factory signatures and
MEL-only consumer contract are unchanged. This is not a general ABI guarantee.

See the [design audit](tasks/GIGE-MEL-PIXEL-001-design.md) for the boundary and
ownership decisions.