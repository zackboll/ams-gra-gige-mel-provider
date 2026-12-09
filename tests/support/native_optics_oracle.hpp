#pragma once

#include <gige_mel/image_field_of_view.hpp>
#include <cmath>

// Independent angle-between-vectors oracle, atan2(abs(cross), dot), for the
// exact controlled native ROIs. Do not include or call the model here.
namespace native_optics_oracle {
inline bool matches(unsigned product, double h, double v) {
    namespace b = gige_mel::backend;
    const auto expected = product == 100 ? b::ImageFieldOfView{0.03371091232258621, 0.01138811905751001} :
        product == 200 ? b::ImageFieldOfView{0.036176705951031014, 0.013528940012997743} :
                         b::ImageFieldOfView{0.016322184143879055, 0.00954624938287688};
    return std::abs(h - expected.horizontal_radians) < 1e-12 && std::abs(v - expected.vertical_radians) < 1e-12;
}
} // namespace native_optics_oracle