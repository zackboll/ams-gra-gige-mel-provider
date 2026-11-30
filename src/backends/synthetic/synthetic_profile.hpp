#pragma once

#include <gige_mel/backend.hpp>

namespace gige_mel::backend::synthetic {

// SDK-free profile policy. The legacy fixture's packed layout varies with ROI;
// the explicitly selected two-stream profile has fixed native image properties.
inline StreamTopology multi_stream_topology() {
    return {{{StreamId{0}}, {StreamId{1}}}, {
        {ImageProductId{100}, StreamId{0}, mono8,
         CameraConfiguration{64, 48, 0, 0, 10}, 64, 64 * 48},
        {ImageProductId{200}, StreamId{1}, mono12,
         CameraConfiguration{80, 60, 0, 0, 5}, 168, 59 * 168 + 160},
    }};
}

inline std::uint64_t sample(PixelRepresentation format, std::uint32_t x, std::uint32_t y,
                            std::uint64_t frame_id) noexcept {
    if (format == mono16) {
        constexpr std::uint16_t pattern[]{0x0000, 0x0001, 0x00ff, 0x0100, 0x0fff,
                                          0x1000, 0x7fff, 0x8000, 0xfffe, 0xffff};
        return pattern[(x + 3 * y + frame_id) % 10];
    }
    return format == mono12 ? (17 * x + 31 * y + frame_id) & 0xfffU
                                         : (x + y + frame_id) & 0xffU;
}

} // namespace gige_mel::backend::synthetic