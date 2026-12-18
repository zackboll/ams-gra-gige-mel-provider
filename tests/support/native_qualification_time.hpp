#pragma once

#include <gige_mel/backend.hpp>

namespace native_qualification {

enum class Mode : unsigned { absent, nominal, invalid, wrong_domain, reception };

Mode select_for_profile(std::string_view profile) noexcept;
gige_mel::backend::FrameTimestamp stamp(Mode mode, std::uint64_t generation, std::uint64_t occurrence) noexcept;

} // namespace native_qualification

// Test driver private to the build-tree qualification DSO and its consumer.
extern "C" bool gige_mel_select_qualification_time(unsigned mode) noexcept;