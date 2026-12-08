#pragma once

#include <gige_mel/backend.hpp>

namespace gige_mel::backend::profiles {

/// Checked source pool sizes in bytes for one run (not a pool allocation).
struct PoolPlan {
    std::size_t buffer_bytes{0}; ///< Capacity per buffer, from PayloadSize.
    std::size_t buffers{0};      ///< Caller-selected number of buffers.
    std::size_t total_bytes{0};  ///< Checked product of capacity and count.
};

/// @brief Check source pool requirements without allocating buffers.
/// @param[in] payload_size Native PayloadSize readback: positive and at least
/// the packed image size (checked width × bytes per pixel × height).
/// @param[in] frozen Admitted geometry for this acquisition.
/// @param[in] buffers Caller-selected, nonzero count.
/// @param[in] frame_limit Maximum bytes per buffer, inclusive.
/// @param[in] pool_limit Maximum total bytes, inclusive.
/// @param[in] format Selected representation for image size calculation.
/// @return Plan, unsupported for unusable payload/image facts, invalid_argument
/// for zero buffers, or resource_exhausted for overflow or resource limits.
/// @note Capacity is not the actual receive length or proof of frame layout.
Result<PoolPlan> plan_pool(std::int64_t payload_size, const CameraConfiguration& frozen,
                           std::size_t buffers, std::size_t frame_limit,
                           std::size_t pool_limit, PixelRepresentation format);

/// Adapter classification of SDK completion; success does not admit the image.
enum class NativeStatus {
    success,    ///< SDK reports a completed buffer.
    incomplete, ///< SDK reports incomplete reception; image accessors may be unusable.
    other       ///< Other SDK outcomes, not completed images.
};

/// Native payload category, distinct from PFNC sample representation. The shared
/// monochrome policy admits only a plain, single 2-D image without chunks.
enum class NativePayload { image, chunk_or_extended, multipart, other };

/// A PFNC code, or a code in an explicitly identified vendor namespace.
/// A nonempty vendor namespace is borrowed for the native validation call only.
struct NativeFormatIdentity {
    std::uint64_t code{};
    std::string_view vendor_namespace{}; ///< Empty for standard PFNC.
    bool operator==(const NativeFormatIdentity&) const = default;
};

/// @brief Facts obtained from one SDK buffer, not a validated layout or lease.
/// Populate fields only from meaningful native observations: some SDK image
/// accessors require success status. Geometry is measured, not copied from the
/// profile's expected ROI. Preserve the native frame ID when available; it is
/// used in diagnostics and is not intrinsically an admission rule or sequence
/// guarantee. A particular profile may add policy (the teaching module tests parity).
/// @warning Presence, numeric offsets/lengths and a retained owner token do not
/// prove arbitrary C++ pointer provenance. The adapter must establish valid
/// storage from its SDK contract and keep it live through use.
struct NativeFrameFacts {
    NativeStatus status{NativeStatus::other};
    int raw_status{0};            ///< SDK enum value for diagnostics.
    NativePayload payload{NativePayload::other};
    int raw_payload{0};           ///< SDK payload enum value for diagnostics.
    bool has_chunks{false};
    unsigned parts{0};
    bool part_is_2d_image{false};
    NativeFormatIdentity native_format;
    std::int64_t width{0}, height{0}, offset_x{0}, offset_y{0};
    std::int64_t padding_x{0}, padding_y{0}; ///< Native padding; X is bytes per row.
    std::size_t image_bytes{0};    ///< SDK-reported valid bytes of image part 0.
    std::size_t part_offset{0};    ///< Byte offset of image part 0 from the buffer base.
    std::size_t received_bytes{0}; ///< Actual SDK-reported received payload length.
    bool data_present{false};      ///< Adapter observed image data; not pointer proof.
    std::size_t capacity_bytes{0}; ///< Allocated buffer capacity, not valid byte count.
    std::uint64_t frame_id{0};
    PixelRepresentation representation; ///< Adapter's observed unpacked representation, if known.
};

/// PFNC Mono8: one unpacked 8-bit sample per byte; no sample byte order.
inline constexpr std::uint32_t pfnc_mono8 = 0x01080001u;

/// PFNC Mono12 (not Mono12Packed/Mono12p): 12 significant bits in the low
/// bits of an unsigned 16-bit word (zero high nibble in the supported representation).
/// The shared policy requires independently established little-endian order;
/// neither this code nor host endianness proves it. Admission checks layout
/// facts, not individual sample bits.
inline constexpr std::uint32_t pfnc_mono12 = 0x01100005u;
inline constexpr std::uint32_t pfnc_mono16 = 0x01100007u;
/// EMVA Pixel Format Names and Values (2026-05-13); PFNC 2.5 binary floating point.
inline constexpr std::uint32_t pfnc_mono32f = 0x0120012fu;

inline constexpr std::uint32_t native_pfnc(PixelRepresentation p) noexcept {
    return p == mono8 ? pfnc_mono8 : p == mono12 ? pfnc_mono12 :
           p == mono16 ? pfnc_mono16 : p == float32 ? pfnc_mono32f : 0u;
}

/// Only these unpacked PFNC formats are implemented. Word order is independent evidence.
inline constexpr PixelRepresentation unpacked_pfnc(NativeFormatIdentity id, ByteOrder word_order) noexcept {
    if (!id.vendor_namespace.empty()) return {};
    if (id.code == pfnc_mono8) return mono8;
    auto p = id.code == pfnc_mono12 ? mono12 : id.code == pfnc_mono16 ? mono16 :
             id.code == pfnc_mono32f ? float32 : PixelRepresentation{};
    if (p.sample.encoding != SampleEncoding::unknown) p.sample.byte_order = word_order;
    return p;
}

inline constexpr std::size_t max_native_image_components = 4;

/// The plain image field is singleton by contract. For the qualified GVSP
/// multipart layout, it is the Data Purpose ID scoped to the receiver, not
/// the packet part index or Source ID. Zero is reserved for the plain field.
enum class ComponentIdentityKind { plain_image, data_purpose };
struct NativeComponentIdentity {
    ComponentIdentityKind kind{ComponentIdentityKind::plain_image};
    std::uint32_t value{};
    bool operator==(const NativeComponentIdentity&) const = default;
};

struct NativeImageComponent {
    ImageProductDescriptor image;
    NativeComponentIdentity identity{};
    /// Exact native part extent at this offset (can include final X padding).
    /// Required for this fixed multipart policy. All bytes outside these
    /// regions are reserved and never exposed through any image lease.
    std::size_t offset{}, length{};
};

/// One fixed receiver declaration. Every declared component is required.
struct NativeImageTransport {
    std::uint32_t channel;
    StreamId source;
    std::vector<NativeImageComponent> components;
    std::int64_t payload_bytes; ///< Allocated capacity, not received extent.
    NativePayload category{NativePayload::image};
    std::size_t received_bytes{}; ///< Exact received extent for multipart.
};

/// Validate a declaration before native selection; also run topology validation
/// on all projected products to catch cross-transport duplicate product IDs.
Status validate_native_transport(const NativeImageTransport&);

/// Borrowed candidate facts, not leases. The adapter must prove pointer
/// provenance and obtain lengths/offsets from native or recorded evidence.
struct NativeComponentFacts {
    NativeComponentIdentity identity;
    bool image_2d{};
    std::size_t offset{}, length{}, stride{};
    NativeFormatIdentity format;
    ByteOrder word_order{ByteOrder::unspecified};
    std::int64_t width{}, height{}, x{}, y{};
    FrameTimestamp integration_start; ///< Qualified per component, otherwise invalid.
};

struct NativePayloadFacts {
    NativePayload category{NativePayload::other};
    NativeStatus status{NativeStatus::other};
    bool has_chunks{};
    std::size_t capacity{}, received{};
    StreamId source;
    std::uint64_t frame_id{}, stream_generation{}, configuration_generation{};
    std::optional<std::uint64_t> sdk_timestamp, sdk_system_timestamp; ///< Observations, not integration start.
    std::span<const NativeComponentFacts> components;
};

struct ImageSlice {
    FrameDescriptor descriptor;
    std::size_t offset{}, length{};
};
struct ValidatedImages {
    std::array<ImageSlice, max_native_image_components> slices{};
    std::size_t count{};
};

/// All-or-nothing validation against a frozen, validated multipart transport.
/// Output order is declaration order. Does not access pixels or create leases.
Result<ValidatedImages> validate_native_payload(const NativeImageTransport&, const NativePayloadFacts&,
                                                std::uint64_t stream_generation, std::uint64_t configuration_generation);

/// Validate the unused high nibble only for qualified unpacked Mono12 words.
/// Call only after validating the source stride and readable span.
bool mono12_unused_bits_zero(std::span<const std::byte> bytes, std::size_t stride,
                             const CameraConfiguration& geometry) noexcept;

/// Only accept permits delivery. Incomplete native reception is not the same
/// as a completed buffer with malformed facts or an unsupported layout.
enum class FrameVerdict { accept, incomplete, reject };

/// @brief Frame disposition and, on acceptance, checked source stride/span.
/// In the shared monochrome policy the frozen ROI must match; packed row bytes
/// are width × storage bytes per pixel. Source
/// stride adds nonnegative X padding; Y padding is refused. The checked span
/// is `(height - 1) * stride + packed_row_bytes`, excluding final padding.
/// Require received bytes within capacity and the part within received bytes
/// (`image_bytes <= received_bytes - part_offset` after checking the offset).
/// A plain image starts at offset zero and uses the entire received length,
/// either span bytes or `height * stride` with final X padding. Neither spare
/// capacity nor unrelated prefix/trailer bytes are image data. The packed MEL
/// destination uses `height * packed_row_bytes`, dropping source row padding.
struct FrameDecision {
    FrameVerdict verdict{FrameVerdict::reject};
    ErrorCode code{ErrorCode::io_error}; ///< Rejection code (unsupported or inconsistent native facts).
    std::size_t row_stride{0};    ///< Accepted source bytes between row starts.
    std::size_t span_bytes{0};    ///< Accepted extent through the final image byte.
    std::string reason;           ///< Explanation for incomplete or rejected frames.
};
} // namespace gige_mel::backend::profiles
