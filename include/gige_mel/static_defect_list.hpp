#pragma once

#include <gige_mel/backend.hpp>

namespace gige_mel::backend {

/// Absence/unknown is not evidence of a defect-free raster.
enum class StaticDefectListState { unknown, known_empty, populated };

/// Reason for a defect, not confidence in whether this pixel is defective.
enum class StaticDefectReason : std::uint32_t { unknown };

/// Zero-based row (down) and column (right) in the admitted published raster.
struct StaticDefectPixel {
    std::uint32_t row{}, column{};
    StaticDefectReason reason{StaticDefectReason::unknown};
};

/// Per-product limit; a known-empty declaration must contain no entries.
inline constexpr std::size_t max_static_defect_pixels = 65536;

/// Calibrated facts for exactly one fixed, zero-offset logical Image product.
/// The complete configuration and representation must match admission. The
/// profile attests that the raster mapping and the list do not change for the
/// opened device lifetime. No sensor-to-raster transformation is supplied.
struct StaticDefectList {
    ImageProductId product;
    CameraConfiguration configuration;
    PixelRepresentation representation{mono8};
    StaticDefectListState state{StaticDefectListState::unknown};
    std::span<const StaticDefectPixel> pixels; ///< Ordered, unique coordinates; borrowed from the opened device.
};

/// Optional device companion for a fixed topology of at most 32 Image
/// products, with no timing-configuration companion. The legacy singleton
/// uses only CameraCapabilities::known_empty_defect_map; it never queries this.
class IStaticDefectListSource {
public:
    virtual ~IStaticDefectListSource() = default;
    /// Called once per eligible product at initialization, under the operation
    /// lock. Return immutable profile facts (including a view valid for the
    /// opened device lifetime), or a declaration with state unknown. No device
    /// I/O, temporary storage, provider reentry, callbacks or unbounded work.
    /// The provider validates and copies, and does not retain the view.
    virtual StaticDefectList static_defect_list(ImageProductId product) const noexcept = 0;
};

} // namespace gige_mel::backend