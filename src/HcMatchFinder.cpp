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

#include "HcMatchFinder.hpp"
#include "LzxConstants.hpp"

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

        [[nodiscard]] std::uint32_t hash2(std::uint16_t v) noexcept {
            return (static_cast<std::uint32_t>(v) * 2654435761u) >>
                   (32u - HcMatchFinder::kHash2Bits);
        }

        [[nodiscard]] std::uint32_t hash3(std::uint32_t v) noexcept {
            return (v * 2654435761u) >> (32u - HcMatchFinder::kHash3Bits);
        }

        [[nodiscard]] std::uint32_t hash4(std::uint32_t v) noexcept {
            return (v * 2654435761u) >> (32u - HcMatchFinder::kHash4Bits);
        }

        [[nodiscard]] std::uint32_t match_length(const std::uint8_t* a,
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

        [[nodiscard]] std::int32_t score_explicit_match(std::uint32_t len,
                                                        std::uint32_t dist) noexcept {
            const std::uint32_t slot = position_slot_for_distance(dist);
            const std::uint32_t extra = kExtraOffsetBits[slot];
            return static_cast<std::int32_t>(len) * 8 -
                   static_cast<std::int32_t>(5u + extra + (len >= 9u ? 4u : 0u));
        }

        [[nodiscard]] std::int32_t score_repeat_match(std::uint32_t len,
                                                      std::uint32_t rep_idx) noexcept {
            return static_cast<std::int32_t>(len) * 8 -
                   static_cast<std::int32_t>(4u + rep_idx + (len >= 9u ? 4u : 0u));
        }

    } // namespace

    HcMatchFinder::HcMatchFinder(std::uint32_t window_size)
        : window_mask_(window_size - 1u), prev_chain_(window_size, 0) {}

    void HcMatchFinder::reset() noexcept {
        hash2_head_.fill(0);
        hash3_head_.fill(0);
        hash4_head_.fill(0);
        std::fill(prev_chain_.begin(), prev_chain_.end(), std::uint32_t{0});
    }

    void HcMatchFinder::rebase(std::uint32_t delta) noexcept {
        auto adjust = [delta](std::uint32_t& v) noexcept {
            v = (v <= delta) ? 0u : (v - delta);
        };
        for (std::uint32_t& v : hash2_head_) {
            adjust(v);
        }
        for (std::uint32_t& v : hash3_head_) {
            adjust(v);
        }
        for (std::uint32_t& v : hash4_head_) {
            adjust(v);
        }
        for (std::uint32_t& v : prev_chain_) {
            adjust(v);
        }
    }

    void HcMatchFinder::insert_position(const std::uint8_t* buf,
                                        std::size_t pos,
                                        std::size_t hash_end,
                                        std::uint32_t mono_pos) noexcept {
        const std::size_t rem = hash_end - pos;
        if (rem >= 2u) {
            hash2_head_[hash2(load_le16(buf + pos))] = mono_pos;
        }
        if (rem >= 3u) {
            hash3_head_[hash3(load_le24(buf + pos))] = mono_pos;
        }
        if (rem >= 4u) {
            const std::uint32_t h4 = hash4(load_le32(buf + pos));
            prev_chain_[(mono_pos - 1u) & window_mask_] = hash4_head_[h4];
            hash4_head_[h4] = mono_pos;
        }
    }

    Match HcMatchFinder::find_best_match(const std::uint8_t* buf,
                                         std::size_t pos,
                                         std::size_t frame_end,
                                         std::size_t hash_end,
                                         std::uint32_t mono_pos,
                                         std::uint32_t min_valid_mono_pos,
                                         std::uint32_t max_dist,
                                         std::uint32_t nice_len,
                                         std::uint32_t max_depth,
                                         const RepeatOffsets& r,
                                         bool insert_pos) noexcept {
        const std::uint32_t max_len = static_cast<std::uint32_t>(
            std::min<std::size_t>(kMaxMatchLength, frame_end - pos));
        const std::uint32_t avail_history =
            (mono_pos > min_valid_mono_pos) ? (mono_pos - min_valid_mono_pos) : 0u;
        const std::uint32_t eff_max_dist = std::min(max_dist, avail_history);

        Match best{};
        if (max_len < kMinMatchLength || eff_max_dist == 0u) {
            if (insert_pos) {
                insert_position(buf, pos, hash_end, mono_pos);
            }
            return best;
        }

        const std::uint8_t* const cur = buf + pos;

        for (std::uint32_t idx = 0; idx < kNumRepeatOffsets; ++idx) {
            const std::uint32_t d = r.r[idx];
            if (d == 0u || d > eff_max_dist) {
                continue;
            }
            const std::uint8_t* cand = cur - d;
            if (cand[0] == cur[0] && cand[1] == cur[1]) {
                const std::uint32_t len = match_length(cur, cand, 2u, max_len);
                const std::int32_t sc = score_repeat_match(len, idx);
                if (sc > best.score) {
                    best = Match{len, d, sc};
                }
            }
        }

        const std::size_t hash_rem = hash_end - pos;

        if (hash_rem >= 2u) {
            const std::uint32_t h2 = hash2(load_le16(cur));
            const std::uint32_t cand_mono = hash2_head_[h2];
            if (insert_pos) {
                hash2_head_[h2] = mono_pos;
            }
            if (cand_mono >= min_valid_mono_pos && cand_mono < mono_pos) {
                const std::uint32_t dist = mono_pos - cand_mono;
                if (dist <= eff_max_dist && cur[0] == cur[-static_cast<std::ptrdiff_t>(dist)] &&
                    cur[1] == cur[1 - static_cast<std::ptrdiff_t>(dist)]) {
                    const std::int32_t sc = score_explicit_match(2u, dist);
                    if (sc > 0 && sc > best.score) {
                        best = Match{2u, dist, sc};
                    }
                }
            }
        }

        if (max_len >= 3u && hash_rem >= 3u) {
            const std::uint32_t h3 = hash3(load_le24(cur));
            const std::uint32_t cand_mono = hash3_head_[h3];
            if (insert_pos) {
                hash3_head_[h3] = mono_pos;
            }
            if (cand_mono >= min_valid_mono_pos && cand_mono < mono_pos) {
                const std::uint32_t dist = mono_pos - cand_mono;
                if (dist <= eff_max_dist) {
                    const std::uint8_t* cand = cur - dist;
                    if (cand[0] == cur[0] && cand[1] == cur[1] && cand[2] == cur[2]) {
                        const std::uint32_t len = match_length(cur, cand, 3u, max_len);
                        const std::int32_t sc = score_explicit_match(len, dist);
                        if (sc > best.score) {
                            best = Match{len, dist, sc};
                        }
                    }
                }
            }
        }

        if (max_len >= 4u && hash_rem >= 4u && best.length < nice_len) {
            const std::uint32_t h4 = hash4(load_le32(cur));
            std::uint32_t cand_mono = hash4_head_[h4];
            if (insert_pos) {
                prev_chain_[(mono_pos - 1u) & window_mask_] = cand_mono;
                hash4_head_[h4] = mono_pos;
            }

            const std::uint32_t target_len = std::min(nice_len, max_len);
            std::uint32_t depth = max_depth;
            while (depth > 0u && cand_mono >= min_valid_mono_pos && cand_mono < mono_pos) {
                const std::uint32_t dist = mono_pos - cand_mono;
                if (dist > eff_max_dist) {
                    break;
                }
                const std::uint8_t* cand = cur - dist;
                if ((best.length < 4u || cand[best.length - 1u] == cur[best.length - 1u]) &&
                    load_le32(cand) == load_le32(cur)) {
                    const std::uint32_t len = match_length(cur, cand, 4u, max_len);
                    const std::int32_t sc = score_explicit_match(len, dist);
                    if (sc > best.score) {
                        best = Match{len, dist, sc};
                        if (len >= target_len) {
                            break;
                        }
                    }
                }
                cand_mono = prev_chain_[(cand_mono - 1u) & window_mask_];
                --depth;
            }
        } else if (insert_pos && hash_rem >= 4u) {
            const std::uint32_t h4 = hash4(load_le32(cur));
            prev_chain_[(mono_pos - 1u) & window_mask_] = hash4_head_[h4];
            hash4_head_[h4] = mono_pos;
        }

        return best;
    }

    void parse_frame_lazy(const std::uint8_t* buf,
                          std::size_t frame_start,
                          std::size_t frame_end,
                          std::size_t hash_end,
                          std::uint32_t base_mono_pos,
                          std::uint32_t min_valid_mono_pos,
                          HcMatchFinder& mf,
                          const ResolvedEncoderConfig& cfg,
                          RepeatOffsets& r,
                          std::vector<Token>& tokens_out) {
        tokens_out.clear();
        const std::uint32_t max_dist = cfg.window_size - 3u;
        const std::uint32_t nice_len = std::min<std::uint32_t>(cfg.nice_match_length, kMaxMatchLength);
        const std::uint32_t lazy_depth = std::max<std::uint32_t>(1u, cfg.max_search_depth / 2u);

        std::size_t pos = frame_start;
        std::uint32_t mono_pos = base_mono_pos;

        while (pos < frame_end) {
            if (frame_end - pos < kMinMatchLength) {
                tokens_out.push_back(Token::literal(buf[pos]));
                mf.insert_position(buf, pos, hash_end, mono_pos);
                ++pos;
                ++mono_pos;
                continue;
            }

            Match cur = mf.find_best_match(buf, pos, frame_end, hash_end, mono_pos,
                                           min_valid_mono_pos, max_dist, nice_len,
                                           cfg.max_search_depth, r, true);
            if (cur.length < kMinMatchLength) {
                tokens_out.push_back(Token::literal(buf[pos]));
                ++pos;
                ++mono_pos;
                continue;
            }

            while (cur.length >= 3u && cur.length < nice_len && pos + 1u < frame_end) {
                const Match next = mf.find_best_match(buf, pos + 1u, frame_end, hash_end,
                                                      mono_pos + 1u, min_valid_mono_pos, max_dist,
                                                      nice_len, lazy_depth, r, false);
                if (next.score > cur.score) {
                    tokens_out.push_back(Token::literal(buf[pos]));
                    ++pos;
                    ++mono_pos;
                    mf.insert_position(buf, pos, hash_end, mono_pos);
                    cur = next;
                } else {
                    break;
                }
            }

            tokens_out.push_back(
                Token::match(cur.dist, static_cast<std::uint16_t>(cur.length)));
            if (const auto rep = r.find(cur.dist)) {
                r.apply_repeat(*rep);
            } else {
                r.apply_new(cur.dist);
            }

            for (std::uint32_t k = 1u; k < cur.length; ++k) {
                mf.insert_position(buf, pos + k, hash_end, mono_pos + k);
            }
            pos += cur.length;
            mono_pos += cur.length;
        }
    }

} // namespace xgompress::detail
