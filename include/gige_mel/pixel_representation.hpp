#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>

namespace gige_mel::backend {

enum class SampleEncoding { unknown, unsigned_integer, signed_integer, ieee754_float };
enum class ByteOrder { unspecified, not_applicable, little_endian, big_endian };
enum class BitAlignment { not_applicable, least_significant, most_significant };
enum class ComponentLayout { single_component, pixel_interleaved, planar };

struct SampleRepresentation {
    SampleEncoding encoding{SampleEncoding::unknown};
    std::uint32_t storage_bits{};
    std::optional<std::uint32_t> significant_bits; ///< Integer sample range, not detector precision.
    ByteOrder byte_order{ByteOrder::unspecified};
    BitAlignment alignment{BitAlignment::not_applicable};
    bool operator==(const SampleRepresentation&) const = default;
};

/// Uniform, byte-addressable unpacked samples. Validate before using as a layout.
struct PixelRepresentation {
    SampleRepresentation sample;
    std::uint32_t components_per_pixel{1};
    ComponentLayout layout{ComponentLayout::single_component};
    bool operator==(const PixelRepresentation&) const = default;
};

inline constexpr PixelRepresentation mono8{{SampleEncoding::unsigned_integer, 8, 8,
                                               ByteOrder::not_applicable, BitAlignment::not_applicable}};
inline constexpr PixelRepresentation mono12{{SampleEncoding::unsigned_integer, 16, 12,
                                                ByteOrder::little_endian, BitAlignment::least_significant}};
inline constexpr PixelRepresentation mono16{{SampleEncoding::unsigned_integer, 16, 16,
                                                ByteOrder::little_endian, BitAlignment::not_applicable}};
inline constexpr PixelRepresentation float32{{SampleEncoding::ieee754_float, 32, std::nullopt,
                                                ByteOrder::little_endian, BitAlignment::not_applicable}};

inline constexpr bool valid_representation(const PixelRepresentation& p) noexcept {
    switch (p.layout) {
    case ComponentLayout::single_component: if (p.components_per_pixel != 1) return false; break;
    case ComponentLayout::pixel_interleaved:
    case ComponentLayout::planar: if (p.components_per_pixel < 2) return false; break;
    default: return false;
    }
    const auto& s = p.sample;
    if (s.storage_bits == 0 || s.storage_bits % 8 != 0) return false;
    if (s.storage_bits == 8 ? s.byte_order != ByteOrder::not_applicable :
        (s.byte_order != ByteOrder::little_endian && s.byte_order != ByteOrder::big_endian)) return false;
    switch (s.encoding) {
    case SampleEncoding::unsigned_integer:
    case SampleEncoding::signed_integer:
        if (s.significant_bits && (*s.significant_bits == 0 || *s.significant_bits > s.storage_bits)) return false;
        if (s.significant_bits && *s.significant_bits < s.storage_bits)
            return s.alignment == BitAlignment::least_significant || s.alignment == BitAlignment::most_significant;
        return s.alignment == BitAlignment::not_applicable;
    case SampleEncoding::ieee754_float:
        return (s.storage_bits == 16 || s.storage_bits == 32 || s.storage_bits == 64 || s.storage_bits == 128) &&
               !s.significant_bits && s.alignment == BitAlignment::not_applicable;
    default: return false;
    }
}

inline constexpr std::optional<std::size_t> checked_size_product(std::size_t a, std::size_t b) noexcept {
    if (b && a > std::numeric_limits<std::size_t>::max() / b) return std::nullopt;
    return a * b;
}

inline constexpr std::optional<std::size_t> checked_size_sum(std::size_t a, std::size_t b) noexcept {
    if (a > std::numeric_limits<std::size_t>::max() - b) return std::nullopt;
    return a + b;
}

/// Tightly packed storage, with equally sized full-resolution planes when planar.
struct ImageLayout {
    std::size_t row_bytes;   ///< One row of one plane (all components for interleaved).
    std::size_t image_bytes;
    std::size_t storage_bits_per_pixel; ///< Sum over components, independent of organization.
    std::size_t plane_bytes;
    std::uint32_t plane_count;

    constexpr std::optional<std::size_t> plane_offset(std::uint32_t plane) const noexcept {
        return plane < plane_count ? checked_size_product(plane, plane_bytes) : std::nullopt;
    }
};

inline constexpr std::optional<ImageLayout> image_layout(PixelRepresentation p, std::uint32_t width,
                                                         std::uint32_t height) noexcept {
    if (!width || !height || !valid_representation(p)) return std::nullopt;
    const auto bits = checked_size_product(p.sample.storage_bits, p.components_per_pixel);
    if (!bits) return std::nullopt;
    const auto planes = p.layout == ComponentLayout::planar ? p.components_per_pixel : 1u;
    const auto row = checked_size_product(width, *bits / 8 / planes);
    const auto plane = row ? checked_size_product(*row, height) : std::nullopt;
    const auto image = plane ? checked_size_product(*plane, planes) : std::nullopt;
    if (!image) return std::nullopt;
    return ImageLayout{*row, *image, *bits, *plane, planes};
}

/// Pitched rows in a single plane. A native multi-plane component requires its own
/// qualified offsets/strides; packed plane sizing alone does not describe it.
inline constexpr std::optional<std::size_t> minimum_source_span(const ImageLayout& layout,
        std::uint32_t height, std::size_t stride) noexcept {
    if (!height || !layout.row_bytes || layout.plane_count != 1 || stride < layout.row_bytes) return std::nullopt;
    const auto prefix = checked_size_product(height - 1, stride);
    return prefix ? checked_size_sum(*prefix, layout.row_bytes) : std::nullopt;
}

} // namespace gige_mel::backend