// XGompress C++23 CAB LZX / LZX Delta Library
// Copyright (C) 2026 ExposureMG
//
// This library is free software; you can redistribute it and/or modify it under the terms of the
// GNU Lesser General Public License as published by the Free Software Foundation; either version
// 2.1 of the License, or (at your option) any later version.
//
// This library is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without
// even the implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU
// Lesser General Public License for more details.
//
// You should have received a copy of the GNU Lesser General Public License along with this library;
// if not, write to the Free Software Foundation, Inc., 51 Franklin Street, Fifth Floor, Boston, MA
// 02110-1301 USA

#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>

namespace xgompress::detail {

    inline constexpr std::size_t kNumChars = 256;
    inline constexpr std::size_t kNumPrimaryLengths = 7;
    inline constexpr std::size_t kNumLengthHeaders = 8;
    inline constexpr std::size_t kNumLengthSymbols = 249;
    inline constexpr std::size_t kNumPretreeSymbols = 20;
    inline constexpr std::size_t kNumAlignedSymbols = 8;
    inline constexpr std::size_t kMaxPositionSlots = 50;
    inline constexpr std::size_t kMaxMainSymbols = kNumChars + kMaxPositionSlots * kNumLengthHeaders;

    inline constexpr std::uint32_t kMaxCodewordBits = 16;
    inline constexpr std::uint32_t kMaxPretreeCodeBits = 15;
    inline constexpr std::uint32_t kMaxAlignedCodeBits = 7;
    inline constexpr std::size_t kNumRepeatOffsets = 3;
    inline constexpr std::size_t kE8TailSize = 10;
    inline constexpr std::uint32_t kE8FrameLimit = 32768;

    enum class BlockType : std::uint8_t {
        None = 0,
        Verbatim = 1,
        Aligned = 2,
        Uncompressed = 3,
    };

    inline constexpr std::array<std::uint32_t, 7> kPositionSlotsByWindowBits = {
        30, 32, 34, 36, 38, 42, 50,
    };

    [[nodiscard]] constexpr std::size_t position_slots_for_window_bits(
        std::uint32_t window_bits) noexcept {
        return kPositionSlotsByWindowBits[window_bits - 15];
    }

    [[nodiscard]] constexpr std::size_t main_symbols_for_window_bits(
        std::uint32_t window_bits) noexcept {
        return kNumChars + position_slots_for_window_bits(window_bits) * kNumLengthHeaders;
    }

    inline constexpr std::array<std::uint8_t, kMaxPositionSlots> kExtraOffsetBits = {
        0,  0,  0,  0,  1,  1,  2,  2,  3,  3,  4,  4,  5,  5,  6,  6,  7,
        7,  8,  8,  9,  9,  10, 10, 11, 11, 12, 12, 13, 13, 14, 14, 15, 15,
        16, 16, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17,
    };

    inline constexpr std::array<std::int32_t, kMaxPositionSlots + 1> kPositionBase = {
        -2,     -1,     0,      1,      2,      4,       6,       10,      14,      22,     30,
        46,     62,     94,     126,    190,    254,     382,     510,     766,     1022,   1534,
        2046,   3070,   4094,   6142,   8190,   12286,   16382,   24574,   32766,   49150,  65534,
        98302,  131070, 196606, 262142, 393214, 524286,  655358,  786430,  917502,  1048574, 1179646,
        1310718, 1441790, 1572862, 1703934, 1835006, 1966078, 2097150,
    };

    [[nodiscard]] constexpr std::uint32_t position_slot_for_distance(
        std::uint32_t distance) noexcept {
        const std::uint32_t formatted = distance + 2;
        if (formatted < 4) {
            return formatted;
        }
        const std::uint32_t msb = 31u - static_cast<std::uint32_t>(std::countl_zero(formatted));
        if (msb < 18) {
            return 2u * msb + ((formatted >> (msb - 1)) & 1u);
        }
        return 36u + ((formatted - 262144u) >> 17);
    }

} // namespace xgompress::detail
