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

For example, a 640×480 little-endian Float32 scalar layout has 2560-byte rows:

```cpp
#include <gige_mel/pixel_representation.hpp>
namespace b = gige_mel::backend;
static_assert(b::image_layout(b::float32, 640, 480)->row_bytes == 2560);
```

This descriptor is IEEE-754 binary32, not UInt32: both use four bytes, but
UInt32 does not encode a sign, floating exponent, fractions, infinities or NaN
payloads. Float32 has neither integer significant bits nor bit alignment.
Float64, arbitrary 32-bit integers, packed samples, multicomponent publication,
plane extraction and deinterleaving are out of scope.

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
| `float32` | `Mono32f`, `0x0120012F` | — / 32 | `Mono`, one band, `width × 4`, little-endian, explicit per-product agreement |

`Mono32`, `Data32f`, and PFNC coordinate formats are not `Mono32f`. The shared
profile does not reinterpret those identities. The common provider has no
native format mapping. It admits only the above
normalized, one-band representations, checks MEL size fields, and copies rows
directly to a registered host buffer. It does not swap bytes, convert numbers
or inspect individual samples for unused-bit validity; the native monochrome
adapters check that for Mono12. The source lease is retired before callback
entry; the MEL buffer remains held until the consumer explicitly releases it.
Float32 bytes are opaque in this path: signed zeros, finite values, subnormals,
infinities and distinct NaN payloads are preserved without normalization.
The frame header describes storage bits per spatial pixel. MEL capability bit
depth retains the declared integer significant-bit semantics for integer
products. Under the Float32 agreement, 32 describes the width of the image value
encoding, not 32-bit detector dynamic range or significand precision. See the
[pinned contract audit](tasks/GIGE-MEL-PIXEL-002-design.md#pinned-mel-contract).

## Explicit Float32 MEL agreement

Float32 is off by default. Compose the session with the three-argument
`make_api_manager(settings, backend, agreements)` and one
`ImageRepresentationAgreement{product_id, b::float32}` for **each** Float32
product (ID 0 for a legacy singleton). Unknown, duplicate, wrong-encoding,
wrong-order, and missing entries fail the whole `Control::init()` before
discovery; no integer product is silently published on its own. The agreement
does not override source admission, and ordinary integer products need no entry.

Through the standard factories, supply the same list as a
[version 3 deployment row](deployment-configuration.md#schema-version-3)
`image_agreements` member; each `ieee754_binary32_le` entry is exactly
`ImageRepresentationAgreement{product_id, b::float32}`. The file authorizes
publication of an existing representation; it never commands the camera.

Provision the consumer with the same deployment mapping of session and MEL
channel identity to expected representation. `Mono` and 32 bits alone cannot
establish the encoding. Verify identities and layout before attachment, then
use [ordinary MEL Image reception](consumer-integration.md#capture-float32-and-mono16-under-one-control).
Unaware consumers must not attach to agreed Float32 products.

Default synthetic remains Mono8. Use `SyntheticOptions::representation =
gige_mel::backend::float32` for a binary32 singleton or select the mixed
synthetic fixture explicitly. The SDK-free recording also routes two distinct
Float32 products and one Mono16 product over two receivers. Pinned Aravis
loopback qualifies numeric Mono32f, contiguous rows and real receive extent;
pinned Pleora qualifies numeric storage and padded SDK-memory copy, not live
Float32 reception. Positive native-fixture MEL delivery uses test clocks only.
GenTL has controlled read-only feature admission, not streaming. Cognex remains
Mono8-only. See the [native qualification boundaries](tasks/GIGE-MEL-PIXEL-002-validation.md#native-fixtures).

## Extending and rebuilding

Construct a descriptor for the samples, check storage geometry, qualify native
format identity, byte order and lifetime in the adapter, and admit it explicitly
in the camera profile. Publication is a separate decision: qualify consumer
interpretation, MEL bounds, ownership and rejection tests before broadening it.
No new format enumerator is needed just to size another representation.

PIXEL-001 was a deliberate project C++ source/ABI change. The old `PixelFormat` and
`pixel_format` fields are removed, as are `CameraCapabilities::mono8` and
the duplicate `FrameDescriptor` fields `storage_bits_per_pixel`,
`significant_bits_per_pixel`, `bands`, and `byte_order`. Use the
`representation` member of `CameraCapabilities`, `ImageProductDescriptor`,
`FrameDescriptor` and `SyntheticOptions`; use `ImageLayout` for derived storage
geometry. `image_layout()` takes the descriptor, and `SyntheticOptions` can
declare a fixed source row pitch. Recompile any client of the installed backend
interface, including backend embedders and projects passing these values across
the provider boundary. There is no legacy enum or second authoritative field.

PIXEL-001 also changed the matched-C++ profile `validate_frame()` and
`NativeFrameFacts`; `IDeviceFeatures` gains numeric enum readback, and the
monochrome snapshot stores the selected code and availability. Independently
built profile modules must be rebuilt at this source revision with matched
toolchain and flags; the build identity closure rejects stale modules before
factory use. The upstream MEL declarations, standard factory signatures and
MEL-only consumer contract are unchanged. PIXEL-002 adds a named descriptor,
the mixed synthetic fixture factory, and an additive composition overload and
agreement type. It does not change `ProviderSettings`, descriptor layouts,
existing function signatures, or backend/profile virtual interfaces. A C++
caller taking an untyped address of `make_api_manager` must now disambiguate the
overload. The hashed profile closure still changes and requires a matched rebuild.
This is not a general ABI guarantee.

See the [design audit](tasks/GIGE-MEL-PIXEL-001-design.md) for the boundary and
ownership decisions.