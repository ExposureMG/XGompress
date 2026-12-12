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

#include "BtMatchFinder.hpp"

#include <algorithm>
#include <cstring>

namespace xgompress::detail {

    namespace {

        [[nodiscard]] std::uint16_t load_le16(const std::uint8_t* p) noexcept {
            std::uint16_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            return v;
        }

        [[nodiscard]] std::uint32_t load_le24(const std::uint8_t* p) noexcept {
            return static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                   (static_cast<std::uint32_t>(p[2]) << 16);
        }

        [[nodiscard]] std::uint32_t load_le32(const std::uint8_t* p) noexcept {
            std::uint32_t v = 0;
            std::memcpy(&v, p, sizeof(v));
            return v;
        }

        [[nodiscard]] std::uint32_t bt_hash2(std::uint16_t v) noexcept {
            return (static_cast<std::uint32_t>(v) * 2654435761u) >>
                   (32u - BtMatchFinder::kHash2Bits);
        }

        [[nodiscard]] std::uint32_t bt_hash3(std::uint32_t v) noexcept {
            return (v * 2654435761u) >> (32u - BtMatchFinder::kHash3Bits);
        }

        [[nodiscard]] std::uint32_t bt_hash4(std::uint32_t v) noexcept {
            return (v * 2654435761u) >> (32u - BtMatchFinder::kHash4Bits);
        }

        [[nodiscard]] std::uint32_t extend_match(const std::uint8_t* a,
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

    BtMatchFinder::BtMatchFinder(std::uint32_t window_size)
        : window_mask_(window_size - 1u), child_tab_(static_cast<std::size_t>(window_size) * 2u, 0) {
    }

    void BtMatchFinder::reset() noexcept {
        hash2_head_.fill(0);
        for (auto& pair : hash3_head_) {
            pair[0] = 0;
            pair[1] = 0;
        }
        hash4_head_.fill(0);
        std::fill(child_tab_.begin(), child_tab_.end(), std::uint32_t{0});
    }

    void BtMatchFinder::rebase(std::uint32_t delta) noexcept {
        auto adjust = [delta](std::uint32_t& v) noexcept {
            v = (v <= delta) ? 0u : (v - delta);
        };
        for (std::uint32_t& v : hash2_head_) {
            adjust(v);
        }
        for (auto& pair : hash3_head_) {
            adjust(pair[0]);
            adjust(pair[1]);
        }
        for (std::uint32_t& v : hash4_head_) {
            adjust(v);
        }
        for (std::uint32_t& v : child_tab_) {
            adjust(v);
        }
    }

    template <bool RecordMatches>
    std::uint32_t BtMatchFinder::advance_one_byte(const std::uint8_t* buf,
                                                  std::size_t pos,
                                                  std::size_t frame_end,
                                                  std::size_t hash_end,
                                                  std::uint32_t mono_pos,
                                                  std::uint32_t min_valid_mono_pos,
                                                  std::uint32_t max_dist,
                                                  std::uint32_t nice_len,
                                                  std::uint32_t max_depth,
                                                  std::vector<LzMatch>* out) noexcept {
        const std::size_t hash_rem = hash_end - pos;
        const std::uint32_t max_produce_len = static_cast<std::uint32_t>(
            std::min<std::size_t>(kMaxMatchLength, frame_end - pos));
        const std::uint32_t avail_history =
            (mono_pos > min_valid_mono_pos) ? (mono_pos - min_valid_mono_pos) : 0u;
        const std::uint32_t eff_max_dist = std::min(max_dist, avail_history);

        auto is_valid = [&](std::uint32_t cand_mono) noexcept -> bool {
            return cand_mono >= min_valid_mono_pos && cand_mono < mono_pos &&
                   (mono_pos - cand_mono) <= eff_max_dist;
        };

        const std::uint8_t* const cur = buf + pos;
        std::uint32_t last_recorded_len = 0;

        if (hash_rem >= 2u) {
            const std::uint16_t seq2 = load_le16(cur);
            const std::uint32_t h2 = bt_hash2(seq2);
            const std::uint32_t cand = hash2_head_[h2];
            hash2_head_[h2] = mono_pos;
            if constexpr (RecordMatches) {
                if (max_produce_len >= 2u && is_valid(cand)) {
                    const std::uint32_t dist = mono_pos - cand;
                    if (load_le16(cur - dist) == seq2) {
                        out->push_back({2u, dist});
                        last_recorded_len = 2u;
                    }
                }
            }
        }

        if (hash_rem >= 3u) {
            const std::uint32_t seq3 = load_le24(cur);
            const std::uint32_t h3 = bt_hash3(seq3);
            const std::uint32_t c0 = hash3_head_[h3][0];
            const std::uint32_t c1 = hash3_head_[h3][1];
            hash3_head_[h3][0] = mono_pos;
            hash3_head_[h3][1] = c0;
            if constexpr (RecordMatches) {
                if (max_produce_len >= 3u) {
                    if (is_valid(c0) && load_le24(cur - (mono_pos - c0)) == seq3) {
                        out->push_back({3u, mono_pos - c0});
                        last_recorded_len = 3u;
                    } else if (is_valid(c1) && load_le24(cur - (mono_pos - c1)) == seq3) {
                        out->push_back({3u, mono_pos - c1});
                        last_recorded_len = 3u;
                    }
                }
            }
        }

        if (hash_rem < 4u) {
            return last_recorded_len;
        }

        const std::uint32_t h4 = bt_hash4(load_le32(cur));
        std::uint32_t cur_node = hash4_head_[h4];
        hash4_head_[h4] = mono_pos;

        std::uint32_t* pending_lt = left_child(mono_pos);
        std::uint32_t* pending_gt = right_child(mono_pos);

        if (!is_valid(cur_node) || max_depth == 0u) {
            *pending_lt = 0u;
            *pending_gt = 0u;
            return last_recorded_len;
        }

        const std::uint32_t max_find_len =
            static_cast<std::uint32_t>(std::min<std::size_t>(kMaxMatchLength, hash_rem));
        const std::uint32_t target_len = std::min(nice_len, max_find_len);

        std::uint32_t best_len = 3u;
        std::uint32_t best_lt_len = 0u;
        std::uint32_t best_gt_len = 0u;
        std::uint32_t len = 0u;
        std::uint32_t depth_rem = max_depth;

        for (;;) {
            const std::uint32_t dist = mono_pos - cur_node;
            const std::uint8_t* const matchptr = cur - dist;

            if (matchptr[len] == cur[len]) {
                len = extend_match(cur, matchptr, len + 1u, max_find_len);
                if (!RecordMatches || len > best_len) {
                    if constexpr (RecordMatches) {
                        best_len = len;
                        const std::uint32_t rec_len = std::min(len, max_produce_len);
                        if (rec_len > last_recorded_len && rec_len >= 4u) {
                            out->push_back({rec_len, dist});
                            last_recorded_len = rec_len;
                        }
                    }
                    if (len >= target_len) {
                        *pending_lt = *left_child(cur_node);
                        *pending_gt = *right_child(cur_node);
                        return RecordMatches ? last_recorded_len : len;
                    }
                }
            }

            if (matchptr[len] < cur[len]) {
                *pending_lt = cur_node;
                pending_lt = right_child(cur_node);
                cur_node = *pending_lt;
                best_lt_len = len;
                if (best_gt_len < len) {
                    len = best_gt_len;
                }
            } else {
                *pending_gt = cur_node;
                pending_gt = left_child(cur_node);
                cur_node = *pending_gt;
                best_gt_len = len;
                if (best_lt_len < len) {
                    len = best_lt_len;
                }
            }

            if (!is_valid(cur_node) || --depth_rem == 0u) {
                *pending_lt = 0u;
                *pending_gt = 0u;
                return last_recorded_len;
            }
        }
    }

    void BtMatchFinder::skip_position(const std::uint8_t* buf,
                                      std::size_t pos,
                                      std::size_t hash_end,
                                      std::uint32_t mono_pos,
                                      std::uint32_t min_valid_mono_pos,
                                      std::uint32_t max_dist,
                                      std::uint32_t nice_len,
                                      std::uint32_t max_depth) noexcept {
        (void)advance_one_byte<false>(buf, pos, hash_end, hash_end, mono_pos, min_valid_mono_pos,
                                      max_dist, nice_len, max_depth, nullptr);
    }

    void BtMatchFinder::collect_frame_matches(const std::uint8_t* buf,
                                              std::size_t frame_start,
                                              std::size_t frame_end,
                                              std::size_t hash_end,
                                              std::uint32_t base_mono_pos,
                                              std::uint32_t min_valid_mono_pos,
                                              std::uint32_t max_dist,
                                              std::uint32_t nice_len,
                                              std::uint32_t max_depth,
                                              MatchCache& cache_out) {
        const std::size_t frame_len = frame_end - frame_start;
        cache_out.matches.clear();
        cache_out.pos_offset.resize(frame_len + 1u);

        std::size_t skip_until = frame_start;
        for (std::size_t i = 0; i < frame_len; ++i) {
            const std::size_t pos = frame_start + i;
            const std::uint32_t mono = base_mono_pos + static_cast<std::uint32_t>(i);
            cache_out.pos_offset[i] = static_cast<std::uint32_t>(cache_out.matches.size());

            if (pos < skip_until) {
                skip_position(buf, pos, hash_end, mono, min_valid_mono_pos, max_dist, nice_len,
                              max_depth);
                continue;
            }

            const std::uint32_t best_len = advance_one_byte<true>(
                buf, pos, frame_end, hash_end, mono, min_valid_mono_pos, max_dist, nice_len,
                max_depth, &cache_out.matches);
            if (best_len >= nice_len) {
                skip_until = pos + best_len;
            }
        }
        cache_out.pos_offset[frame_len] = static_cast<std::uint32_t>(cache_out.matches.size());
    }

} // namespace xgompress::detail
