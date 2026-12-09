#pragma once

#include <gige_mel/image_field_of_view.hpp>
#include <cmath>

// Fictional deployment data. Pixel edges increase right/down from the top
// left; focal lengths and principal point are expressed in these same pixels.
namespace virtual_optics_model {
namespace b = gige_mel::backend;
struct Lens {
    std::uint32_t sensor_width, sensor_height;
    double fx, fy, cx, cy;
};
inline constexpr Lens fixture{384, 256, 140.0, 95.0, 192.0, 128.0};

inline b::Result<b::ImageFieldOfView> resolve(const Lens& lens, const b::CameraConfiguration& c) {
    if (!c.width || !c.height || c.width > lens.sensor_width || c.height > lens.sensor_height ||
        c.offset_x > lens.sensor_width - c.width || c.offset_y > lens.sensor_height - c.height)
        return b::Error{b::ErrorCode::invalid_argument, "ROI is outside the virtual optics sensor"};
    const auto extent = [](double start, double size, double center, double focal) {
        return std::atan2(start + size - center, focal) - std::atan2(start - center, focal);
    };
    return b::ImageFieldOfView{extent(c.offset_x, c.width, lens.cx, lens.fx),
                              extent(c.offset_y, c.height, lens.cy, lens.fy)};
}

struct Products {
    const Lens primary{fixture};
    const Lens separate{384, 256, 105., 120., 170., 112.};
    const Lens auxiliary{384, 256, 230., 160., 135., 90.};

    b::Result<std::optional<b::ImageFieldOfView>> resolve(
        b::ImageProductId product, const b::CameraConfiguration& c) const {
        const Lens* lens;
        switch (product.value) {
        case 0: // Explicit singleton model for the controlled deployment.
        case 100: lens = &primary; break;
        case 200: lens = &separate; break;
        case 300: lens = &auxiliary; break;
        case 400: return std::optional<b::ImageFieldOfView>{};
        case 500: return b::Error{b::ErrorCode::unsupported, "Required virtual optical model missing"};
        default: return b::Error{b::ErrorCode::not_found, "Unknown virtual optics product"};
        }
        auto angles = virtual_optics_model::resolve(*lens, c);
        if (!angles) return angles.error();
        return std::optional{angles.value()};
    }
};
} // namespace virtual_optics_model