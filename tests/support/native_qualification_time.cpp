#include "native_qualification_time.hpp"

#include <atomic>
#include <limits>

namespace {
using native_qualification::Mode;
std::atomic<Mode> selected{Mode::absent};
}

extern "C" bool gige_mel_select_qualification_time(unsigned mode) noexcept {
    if (mode > static_cast<unsigned>(Mode::reception)) return false;
    selected.store(static_cast<Mode>(mode));
    return true;
}

namespace native_qualification {
namespace b = gige_mel::backend;
using namespace std::chrono_literals;

Mode select_for_profile(std::string_view profile) noexcept {
    return profile == "controlled_two_gvsp_v1" || profile == "controlled_mono16_gvsp_v1"
        ? selected.load() : Mode::absent;
}

b::FrameTimestamp stamp(Mode mode, std::uint64_t generation, std::uint64_t occurrence) noexcept {
    using Ns = std::chrono::nanoseconds;
    constexpr Ns epoch = 1000s, step = 7ms;
    constexpr auto limit = (std::numeric_limits<Ns::rep>::max() - epoch.count()) / step.count();
    if (mode == Mode::absent || !generation || !occurrence || occurrence > static_cast<std::uint64_t>(limit)) return {};
    return {epoch + step * static_cast<Ns::rep>(occurrence),
            mode == Mode::wrong_domain ? b::ClockDomain::host_monotonic : b::ClockDomain::device,
            mode == Mode::reception ? b::TimestampEvent::reception : b::TimestampEvent::integration_start,
            mode != Mode::invalid, generation};
}
} // namespace native_qualification