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

#include "OptimalParser.hpp"

#include <algorithm>
#include <cstring>
#include <limits>

namespace xgompress::detail {

    namespace {

        constexpr std::uint32_t kInfCost = std::numeric_limits<std::uint32_t>::max() / 2u;

        [[nodiscard]] std::uint32_t extend_match_dp(const std::uint8_t* a,
                                                    const std::uint8_t* b,
                                                    std::uint32_t len,
                                                    std::uint32_t max_len) noexcept {
            while (len + 8u <= max_len) {
                std::uint64_t va = 0;
                std::uint64_t vb = 0;
                std::memcpy(&va, a + len, sizeof(va));
                std::memcpy(&vb, b + len, sizeof(vb));
                if (va != vb) {
                    break;
                }
                len += 8u;
            }
            while (len < max_len && a[len] == b[len]) {
                ++len;
            }
            return len;
        }

    } // namespace

    CostModel::CostModel(std::uint32_t window_bits)
        : position_slots(position_slots_for_window_bits(window_bits)),
          main_symbols(main_symbols_for_window_bits(window_bits)),
          main_cost(main_symbols, 8u * kBitCost),
          match_base_cost(position_slots * 256u, 0u) {
        set_default_costs();
    }

    void CostModel::set_default_costs() noexcept {
        for (std::size_t sym = 0; sym < kNumChars; ++sym) {
            main_cost[sym] = 8u * kBitCost;
        }

        for (std::size_t slot = 0; slot < position_slots; ++slot) {
            std::uint32_t base = 7u * kBitCost;
            if (slot == 0) {
                base = 6u * kBitCost - 8u;
            } else if (slot == 1) {
                base = 6u * kBitCost;
            } else if (slot == 2) {
                base = 6u * kBitCost + 4u;
            }
            for (std::size_t len_hdr = 0; len_hdr < kNumLengthHeaders; ++len_hdr) {
                const std::uint32_t adj = (len_hdr == 7u) ? 0u : static_cast<std::uint32_t>(len_hdr);
                main_cost[kNumChars + slot * kNumLengthHeaders + len_hdr] = base + adj * 4u;
            }
        }

        for (std::size_t i = 0; i < kNumLengthSymbols; ++i) {
            if (i < 8u) {
                len_cost[i] = 5u * kBitCost;
            } else if (i < 32u) {
                len_cost[i] = 7u * kBitCost;
            } else {
                len_cost[i] = 9u * kBitCost;
            }
        }

        aligned_cost.fill(3u * kBitCost);
        rebuild_match_table();
    }

    void CostModel::set_from_plan(const BlockPlan& plan) noexcept {
        for (std::size_t sym = 0; sym < main_symbols; ++sym) {
            const std::uint32_t len = plan.main_lens[sym];
            main_cost[sym] = (len != 0u ? len : 15u) * kBitCost;
        }
        for (std::size_t i = 0; i < kNumLengthSymbols; ++i) {
            const std::uint32_t len = plan.len_lens[i];
            len_cost[i] = (len != 0u ? len : 12u) * kBitCost;
        }
        if (plan.type == BlockType::Aligned) {
            for (std::size_t i = 0; i < kNumAlignedSymbols; ++i) {
                const std::uint32_t len = plan.aligned_lens[i];
                aligned_cost[i] = (len != 0u ? len : 7u) * kBitCost;
            }
        } else {
            aligned_cost.fill(3u * kBitCost);
        }
        rebuild_match_table();
    }

    void CostModel::rebuild_match_table() noexcept {
        for (std::size_t slot = 0; slot < position_slots; ++slot) {
            const std::uint32_t extra_bits = (slot >= 3u) ? kExtraOffsetBits[slot] : 0u;
            const std::uint32_t verbatim_part =
                (extra_bits >= 3u) ? (extra_bits - 3u) : extra_bits;
            const std::uint32_t extra_cost = verbatim_part * kBitCost;

            std::uint32_t* const dst = &match_base_cost[slot * 256u];
            const std::uint32_t* const m_ptr = &main_cost[kNumChars + slot * kNumLengthHeaders];

            for (std::size_t len_idx = 0; len_idx < 256u; ++len_idx) {
                const std::size_t len_hdr = std::min<std::size_t>(len_idx, kNumPrimaryLengths);
                std::uint32_t cost = m_ptr[len_hdr] + extra_cost;
                if (len_idx >= kNumPrimaryLengths) {
                    cost += len_cost[len_idx - kNumPrimaryLengths];
                }
                dst[len_idx] = cost;
            }
        }
    }

    OptimalParser::OptimalParser(std::uint32_t max_frame_size)
        : nodes_(static_cast<std::size_t>(max_frame_size) + 1u) {}

    RepeatOffsets OptimalParser::parse_frame(const std::uint8_t* buf,
                                             std::size_t frame_start,
                                             std::size_t frame_end,
                                             std::uint32_t base_mono_pos,
                                             std::uint32_t min_valid_mono_pos,
                                             std::uint32_t max_dist,
                                             const MatchCache& cache,
                                             const CostModel& costs,
                                             RepeatOffsets initial_r,
                                             std::vector<Token>& tokens_out) {
        const std::size_t n = frame_end - frame_start;
        if (nodes_.size() < n + 1u) {
            nodes_.resize(n + 1u);
        }

        nodes_[0] = DpNode{0u, 0u, 0u, 0u, 0u, initial_r};
        for (std::size_t i = 1u; i <= n; ++i) {
            nodes_[i].cost = kInfCost;
        }

        constexpr std::uint32_t kNiceJumpLen = 128u;
        std::size_t farthest_end = 0u;

        for (std::size_t i = 0; i < n; ++i) {
            const std::uint32_t cur_cost = nodes_[i].cost;
            if (cur_cost >= kInfCost) {
                continue;
            }

            const bool is_cut_vertex = (i == farthest_end);
            const RepeatOffsets cur_r = nodes_[i].r;
            const std::uint8_t* const cur_ptr = buf + frame_start + i;
            const std::uint32_t max_len = static_cast<std::uint32_t>(
                std::min<std::size_t>(kMaxMatchLength, n - i));
            const std::uint32_t mono = base_mono_pos + static_cast<std::uint32_t>(i);
            const std::uint32_t avail_hist =
                (mono > min_valid_mono_pos) ? (mono - min_valid_mono_pos) : 0u;
            const std::uint32_t eff_max_dist = std::min(max_dist, avail_hist);

            const std::uint32_t lit_byte = cur_ptr[0];
            const std::uint32_t lit_cost = cur_cost + costs.main_cost[lit_byte];
            if (lit_cost < nodes_[i + 1u].cost) {
                nodes_[i + 1u] = DpNode{lit_cost, static_cast<std::uint32_t>(i), lit_byte, 0u, 0u,
                                        cur_r};
            }
            farthest_end = std::max(farthest_end, i + 1u);

            if (max_len < kMinMatchLength || eff_max_dist == 0u) {
                continue;
            }

            std::uint32_t best_rep_len = 0u;
            for (std::uint32_t rep_idx = 0u; rep_idx < kNumRepeatOffsets; ++rep_idx) {
                const std::uint32_t d = cur_r.r[rep_idx];
                if (d == 0u || d > eff_max_dist) {
                    continue;
                }
                const std::uint8_t* const cand = cur_ptr - d;
                if (cand[0] != cur_ptr[0] || cand[1] != cur_ptr[1]) {
                    continue;
                }
                const std::uint32_t rlen = extend_match_dp(cur_ptr, cand, 2u, max_len);
                best_rep_len = std::max(best_rep_len, rlen);
                RepeatOffsets next_r = cur_r;
                next_r.apply_repeat(rep_idx);
                const std::uint32_t* const base_ptr = &costs.match_base_cost[rep_idx * 256u];

                for (std::uint32_t len = 2u; len <= rlen; ++len) {
                    const std::uint32_t c = cur_cost + base_ptr[len - 2u];
                    if (c < nodes_[i + len].cost) {
                        nodes_[i + len] = DpNode{c,
                                                 static_cast<std::uint32_t>(i),
                                                 d,
                                                 static_cast<std::uint16_t>(len),
                                                 0u,
                                                 next_r};
                    }
                }
                farthest_end = std::max(farthest_end, i + rlen);
            }

            std::uint32_t prev_len = 1u;
            std::uint32_t best_exp_len = 0u;
            std::uint32_t best_exp_dist = 0u;
            std::uint32_t best_exp_cost = 0u;

            for (const LzMatch& m : cache.at(i)) {
                if (m.length > max_len || m.length <= prev_len) {
                    continue;
                }
                const std::uint32_t slot = position_slot_for_distance(m.dist);
                const std::uint32_t extra_bits = kExtraOffsetBits[slot];
                const std::uint32_t align_c =
                    (extra_bits >= 3u)
                        ? costs.aligned_cost[static_cast<std::uint32_t>(
                                                 static_cast<std::int32_t>(m.dist) -
                                                 kPositionBase[slot]) &
                                             7u]
                        : 0u;

                RepeatOffsets next_r = cur_r;
                next_r.apply_new(m.dist);
                const std::uint32_t* const base_ptr = &costs.match_base_cost[slot * 256u];

                if (!cur_r.find(m.dist)) {
                    for (std::uint32_t len = prev_len + 1u; len <= m.length; ++len) {
                        const std::uint32_t c = cur_cost + base_ptr[len - 2u] + align_c;
                        if (c < nodes_[i + len].cost) {
                            nodes_[i + len] = DpNode{c,
                                                     static_cast<std::uint32_t>(i),
                                                     m.dist,
                                                     static_cast<std::uint16_t>(len),
                                                     0u,
                                                     next_r};
                        }
                    }
                    farthest_end = std::max(farthest_end, i + m.length);
                }

                prev_len = m.length;
                best_exp_len = m.length;
                best_exp_dist = m.dist;
                best_exp_cost = cur_cost + base_ptr[m.length - 2u] + align_c;
            }

            const std::uint32_t longest_at_i = std::max(best_rep_len, best_exp_len);
            if (is_cut_vertex && longest_at_i >= kNiceJumpLen) {
                i += longest_at_i - 1u;
                continue;
            }

            if (best_exp_len >= 2u && i + best_exp_len + 3u <= n && !cur_r.find(best_exp_dist)) {
                const std::size_t gap_pos = i + best_exp_len + 1u;
                const std::uint8_t* const gap_cur = buf + frame_start + gap_pos;
                const std::uint8_t* const gap_cand = gap_cur - best_exp_dist;
                if (gap_cand[0] == gap_cur[0] && gap_cand[1] == gap_cur[1]) {
                    const std::uint32_t gap_max = static_cast<std::uint32_t>(
                        std::min<std::size_t>(kMaxMatchLength, n - gap_pos));
                    const std::uint32_t gap_len =
                        extend_match_dp(gap_cur, gap_cand, 2u, gap_max);
                    const std::uint32_t gap_lit_cost =
                        costs.main_cost[buf[frame_start + i + best_exp_len]];
                    RepeatOffsets after_gap_r = cur_r;
                    after_gap_r.apply_new(best_exp_dist);
                    const std::uint32_t* const r0_base = &costs.match_base_cost[0];

                    const std::uint32_t total_c =
                        best_exp_cost + gap_lit_cost + r0_base[gap_len - 2u];
                    const std::size_t dest = gap_pos + gap_len;
                    if (total_c < nodes_[dest].cost) {
                        nodes_[dest] = DpNode{total_c,
                                              static_cast<std::uint32_t>(i),
                                              best_exp_dist,
                                              static_cast<std::uint16_t>(gap_len),
                                              static_cast<std::uint16_t>(best_exp_len),
                                              after_gap_r};
                    }
                    farthest_end = std::max(farthest_end, dest);
                }
            }
        }

        tokens_out.clear();
        std::size_t cur = n;
        while (cur > 0u) {
            const DpNode& node = nodes_[cur];
            if (node.gap_first_len > 0u) {
                tokens_out.push_back(Token::match(node.dist, node.length));
                tokens_out.push_back(
                    Token::literal(buf[frame_start + node.prev_pos + node.gap_first_len]));
                tokens_out.push_back(Token::match(node.dist, node.gap_first_len));
            } else if (node.length == 0u) {
                tokens_out.push_back(Token::literal(static_cast<std::uint8_t>(node.dist)));
            } else {
                tokens_out.push_back(Token::match(node.dist, node.length));
            }
            cur = node.prev_pos;
        }
        std::reverse(tokens_out.begin(), tokens_out.end());
        return nodes_[n].r;
    }

} // namespace xgompress::detail
