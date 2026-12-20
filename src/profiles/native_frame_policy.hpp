#pragma once

#include <gige_mel/profile/frame_policy.hpp>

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

} // namespace gige_mel::backend::profiles
