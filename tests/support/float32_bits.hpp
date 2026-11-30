#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace float32_fixture {
inline constexpr std::array<std::uint32_t, 13> bits{
    0, 0x80000000, 0x3f800000, 0xbf800000, 0x3fc00000, 0xc0200000,
    1, 0x00800000, 0x7f7fffff, 0x7f800000, 0xff800000, 0x7fc00001, 0x7fc12345};

inline std::uint32_t load(const std::byte* bytes) noexcept {
    std::uint32_t result = 0;
    for (unsigned i = 0; i < 4; ++i) result |= std::to_integer<std::uint32_t>(bytes[i]) << (8 * i);
    return result;
}
}