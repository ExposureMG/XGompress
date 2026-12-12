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

#include "BlockWriter.hpp"
#include "xgompress/Config.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xgompress::detail {

    struct Match {
        std::uint32_t length = 0;
        std::uint32_t dist = 0;
        std::int32_t score = 0;
    };

    class HcMatchFinder {
    public:
        static constexpr std::uint32_t kHash2Bits = 12;
        static constexpr std::uint32_t kHash3Bits = 15;
        static constexpr std::uint32_t kHash4Bits = 16;

        explicit HcMatchFinder(std::uint32_t window_size);

        void reset() noexcept;
        void rebase(std::uint32_t delta) noexcept;

        void insert_position(const std::uint8_t* buf,
                             std::size_t pos,
                             std::size_t hash_end,
                             std::uint32_t mono_pos) noexcept;

        [[nodiscard]] Match find_best_match(const std::uint8_t* buf,
                                            std::size_t pos,
                                            std::size_t frame_end,
                                            std::size_t hash_end,
                                            std::uint32_t mono_pos,
                                            std::uint32_t min_valid_mono_pos,
                                            std::uint32_t max_dist,
                                            std::uint32_t nice_len,
                                            std::uint32_t max_depth,
                                            const RepeatOffsets& r,
                                            bool insert_pos) noexcept;

    private:
        std::uint32_t window_mask_ = 0;
        std::array<std::uint32_t, std::size_t{1} << kHash2Bits> hash2_head_{};
        std::array<std::uint32_t, std::size_t{1} << kHash3Bits> hash3_head_{};
        std::array<std::uint32_t, std::size_t{1} << kHash4Bits> hash4_head_{};
        std::vector<std::uint32_t> prev_chain_;
    };

    void parse_frame_lazy(const std::uint8_t* buf,
                          std::size_t frame_start,
                          std::size_t frame_end,
                          std::size_t hash_end,
                          std::uint32_t base_mono_pos,
                          std::uint32_t min_valid_mono_pos,
                          HcMatchFinder& mf,
                          const ResolvedEncoderConfig& cfg,
                          RepeatOffsets& r,
                          std::vector<Token>& tokens_out);

} // namespace xgompress::detail
