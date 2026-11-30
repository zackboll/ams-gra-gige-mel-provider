#pragma once

#include <gige_mel/backend.hpp>

#include <iterator>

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

inline StreamTopology mixed_image_topology() {
    return {{{StreamId{0}}, {StreamId{1}}}, {
        {ImageProductId{100}, StreamId{0}, float32, CameraConfiguration{13, 3, 0, 0, 10}, 57, 166},
        {ImageProductId{300}, StreamId{1}, mono16, CameraConfiguration{9, 4, 0, 0, 7}, 22, 84},
    }};
}

inline std::uint64_t sample(PixelRepresentation format, std::uint32_t x, std::uint32_t y,
                            std::uint64_t frame_id) noexcept {
    if (format == float32) {
        constexpr std::uint32_t pattern[]{0x00000000, 0x80000000, 0x3f800000, 0xbf800000, 0x3fc00000,
            0xc0200000, 0x00000001, 0x00800000, 0x7f7fffff, 0x7f800000, 0xff800000, 0x7fc00001, 0x7fc12345};
        return pattern[(x + 3ull * y + frame_id) % std::size(pattern)];
    }
    if (format == mono16) {
        constexpr std::uint16_t pattern[]{0x0000, 0x0001, 0x00ff, 0x0100, 0x0fff,
                                          0x1000, 0x7fff, 0x8000, 0xfffe, 0xffff};
        return pattern[(x + 3 * y + frame_id) % 10];
    }
    return format == mono12 ? (17 * x + 31 * y + frame_id) & 0xfffU
                                         : (x + y + frame_id) & 0xffU;
}

} // namespace gige_mel::backend::synthetic