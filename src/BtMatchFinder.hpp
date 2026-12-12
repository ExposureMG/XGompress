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

#include "LzxConstants.hpp"
#include "xgompress/Config.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace xgompress::detail {

    struct LzMatch {
        std::uint32_t length = 0;
        std::uint32_t dist = 0;
    };

    struct MatchCache {
        std::vector<LzMatch> matches;
        std::vector<std::uint32_t> pos_offset;

        void clear() noexcept {
            matches.clear();
            pos_offset.clear();
        }

        [[nodiscard]] std::span<const LzMatch> at(std::size_t frame_pos) const noexcept {
            const std::uint32_t begin = pos_offset[frame_pos];
            const std::uint32_t end = pos_offset[frame_pos + 1u];
            return std::span<const LzMatch>(matches.data() + begin, end - begin);
        }
    };

    class BtMatchFinder {
    public:
        static constexpr std::uint32_t kHash2Bits = 12;
        static constexpr std::uint32_t kHash3Bits = 15;
        static constexpr std::uint32_t kHash4Bits = 16;

        explicit BtMatchFinder(std::uint32_t window_size);

        void reset() noexcept;
        void rebase(std::uint32_t delta) noexcept;

        void skip_position(const std::uint8_t* buf,
                           std::size_t pos,
                           std::size_t hash_end,
                           std::uint32_t mono_pos,
                           std::uint32_t min_valid_mono_pos,
                           std::uint32_t max_dist,
                           std::uint32_t nice_len,
                           std::uint32_t max_depth) noexcept;

        void collect_frame_matches(const std::uint8_t* buf,
                                   std::size_t frame_start,
                                   std::size_t frame_end,
                                   std::size_t hash_end,
                                   std::uint32_t base_mono_pos,
                                   std::uint32_t min_valid_mono_pos,
                                   std::uint32_t max_dist,
                                   std::uint32_t nice_len,
                                   std::uint32_t max_depth,
                                   MatchCache& cache_out);

    private:
        template <bool RecordMatches>
        std::uint32_t advance_one_byte(const std::uint8_t* buf,
                                       std::size_t pos,
                                       std::size_t frame_end,
                                       std::size_t hash_end,
                                       std::uint32_t mono_pos,
                                       std::uint32_t min_valid_mono_pos,
                                       std::uint32_t max_dist,
                                       std::uint32_t nice_len,
                                       std::uint32_t max_depth,
                                       std::vector<LzMatch>* out) noexcept;

        [[nodiscard]] std::uint32_t* left_child(std::uint32_t mono_pos) noexcept {
            return &child_tab_[static_cast<std::size_t>((mono_pos - 1u) & window_mask_) * 2u];
        }

        [[nodiscard]] std::uint32_t* right_child(std::uint32_t mono_pos) noexcept {
            return &child_tab_[static_cast<std::size_t>((mono_pos - 1u) & window_mask_) * 2u + 1u];
        }

        std::uint32_t window_mask_ = 0;
        std::array<std::uint32_t, std::size_t{1} << kHash2Bits> hash2_head_{};
        std::array<std::array<std::uint32_t, 2>, std::size_t{1} << kHash3Bits> hash3_head_{};
        std::array<std::uint32_t, std::size_t{1} << kHash4Bits> hash4_head_{};
        std::vector<std::uint32_t> child_tab_;
    };

} // namespace xgompress::detail
