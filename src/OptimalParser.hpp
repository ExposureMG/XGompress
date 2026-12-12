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
#include "BtMatchFinder.hpp"
#include "LzxConstants.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace xgompress::detail {

    struct CostModel {
        static constexpr std::uint32_t kBitCostShift = 6;
        static constexpr std::uint32_t kBitCost = std::uint32_t{1} << kBitCostShift;

        std::size_t position_slots = 0;
        std::size_t main_symbols = 0;
        std::vector<std::uint32_t> main_cost;
        std::array<std::uint32_t, kNumLengthSymbols> len_cost{};
        std::array<std::uint32_t, kNumAlignedSymbols> aligned_cost{};
        std::vector<std::uint32_t> match_base_cost;

        explicit CostModel(std::uint32_t window_bits);

        void set_default_costs() noexcept;
        void set_from_plan(const BlockPlan& plan) noexcept;
        void rebuild_match_table() noexcept;
    };

    class OptimalParser {
    public:
        explicit OptimalParser(std::uint32_t max_frame_size);

        [[nodiscard]] RepeatOffsets parse_frame(const std::uint8_t* buf,
                                                std::size_t frame_start,
                                                std::size_t frame_end,
                                                std::uint32_t base_mono_pos,
                                                std::uint32_t min_valid_mono_pos,
                                                std::uint32_t max_dist,
                                                const MatchCache& cache,
                                                const CostModel& costs,
                                                RepeatOffsets initial_r,
                                                std::vector<Token>& tokens_out);

    private:
        struct DpNode {
            std::uint32_t cost = 0;
            std::uint32_t prev_pos = 0;
            std::uint32_t dist = 0;
            std::uint16_t length = 0;
            std::uint16_t gap_first_len = 0;
            RepeatOffsets r{};
        };

        std::vector<DpNode> nodes_;
    };

} // namespace xgompress::detail
