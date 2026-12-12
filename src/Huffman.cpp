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

#include "Huffman.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <vector>

namespace xgompress::detail {

    namespace {

        struct ActiveSymbol {
            std::uint64_t freq = 0;
            std::size_t sym = 0;
        };

        struct TreeNode {
            std::uint64_t freq = 0;
            std::int32_t left = -1;
            std::int32_t right = -1;
            std::uint32_t depth = 0;
            std::size_t sym = 0;
        };

    } // namespace

    void generate_canonical_codewords(std::span<const std::uint8_t> lengths,
                                      std::span<std::uint32_t> codewords_out) noexcept {
        std::array<std::uint32_t, kMaxCodewordBits + 1> count{};
        for (const std::uint8_t len : lengths) {
            if (len > 0 && len <= kMaxCodewordBits) {
                ++count[len];
            }
        }

        std::array<std::uint32_t, kMaxCodewordBits + 2> next_code{};
        for (std::uint32_t len = 1; len <= kMaxCodewordBits; ++len) {
            next_code[len + 1] = (next_code[len] + count[len]) << 1;
        }

        for (std::size_t sym = 0; sym < lengths.size(); ++sym) {
            const std::uint8_t len = lengths[sym];
            codewords_out[sym] = (len == 0) ? 0u : next_code[len]++;
        }
    }

    void build_canonical_code(std::span<const std::uint32_t> freqs,
                              std::uint32_t max_bits,
                              std::span<std::uint8_t> lengths_out,
                              std::span<std::uint32_t> codewords_out) {
        std::fill(lengths_out.begin(), lengths_out.end(), std::uint8_t{0});
        std::fill(codewords_out.begin(), codewords_out.end(), std::uint32_t{0});

        std::vector<ActiveSymbol> active;
        active.reserve(freqs.size());
        for (std::size_t i = 0; i < freqs.size(); ++i) {
            if (freqs[i] > 0) {
                active.push_back({freqs[i], i});
            }
        }

        if (active.empty()) {
            return;
        }

        if (active.size() == 1) {
            const std::size_t s = active[0].sym;
            lengths_out[s] = 1;
            if (lengths_out.size() >= 2) {
                lengths_out[(s == 0) ? 1 : 0] = 1;
            }
            generate_canonical_codewords(lengths_out, codewords_out);
            return;
        }

        std::sort(active.begin(), active.end(), [](const ActiveSymbol& a, const ActiveSymbol& b) {
            if (a.freq != b.freq) {
                return a.freq < b.freq;
            }
            return a.sym < b.sym;
        });

        const std::size_t m = active.size();
        std::vector<TreeNode> nodes;
        nodes.reserve(2 * m - 1);
        for (const auto& entry : active) {
            nodes.push_back({entry.freq, -1, -1, 0, entry.sym});
        }

        std::size_t leaf_idx = 0;
        std::size_t internal_idx = m;
        auto pop_smallest = [&]() -> std::int32_t {
            if (leaf_idx < m &&
                (internal_idx >= nodes.size() || nodes[leaf_idx].freq <= nodes[internal_idx].freq)) {
                return static_cast<std::int32_t>(leaf_idx++);
            }
            return static_cast<std::int32_t>(internal_idx++);
        };

        for (std::size_t merge = 0; merge + 1 < m; ++merge) {
            const std::int32_t left = pop_smallest();
            const std::int32_t right = pop_smallest();
            const std::uint64_t sum = nodes[static_cast<std::size_t>(left)].freq +
                                      nodes[static_cast<std::size_t>(right)].freq;
            nodes.push_back({sum, left, right, 0, 0});
        }

        const std::size_t root = nodes.size() - 1;
        nodes[root].depth = 0;
        for (std::size_t i = root + 1; i > 0; --i) {
            const TreeNode& node = nodes[i - 1];
            if (node.left >= 0) {
                nodes[static_cast<std::size_t>(node.left)].depth = node.depth + 1;
                nodes[static_cast<std::size_t>(node.right)].depth = node.depth + 1;
            }
        }

        std::array<std::uint32_t, kMaxCodewordBits + 1> bl_count{};
        for (std::size_t i = 0; i < m; ++i) {
            const std::uint32_t clamped = std::min(nodes[i].depth, max_bits);
            ++bl_count[clamped];
        }

        const std::uint32_t target = std::uint32_t{1} << max_bits;
        std::uint32_t kraft = 0;
        for (std::uint32_t len = 1; len <= max_bits; ++len) {
            kraft += bl_count[len] << (max_bits - len);
        }

        while (kraft > target) {
            std::uint32_t len = max_bits - 1;
            while (len >= 1 && bl_count[len] == 0) {
                --len;
            }
            --bl_count[len];
            ++bl_count[len + 1];
            kraft -= std::uint32_t{1} << (max_bits - len - 1);
        }

        while (kraft < target) {
            const std::uint32_t deficit = target - kraft;
            for (std::uint32_t len = 2; len <= max_bits; ++len) {
                const std::uint32_t gain = std::uint32_t{1} << (max_bits - len);
                if (bl_count[len] > 0 && gain <= deficit) {
                    --bl_count[len];
                    ++bl_count[len - 1];
                    kraft += gain;
                    break;
                }
            }
        }

        std::size_t active_pos = m;
        for (std::uint32_t len = 1; len <= max_bits; ++len) {
            for (std::uint32_t c = 0; c < bl_count[len]; ++c) {
                --active_pos;
                lengths_out[active[active_pos].sym] = static_cast<std::uint8_t>(len);
            }
        }

        generate_canonical_codewords(lengths_out, codewords_out);
    }

    Result<void> read_code_lengths(BitReader& bits,
                                   std::span<const std::uint8_t> prev,
                                   std::span<std::uint8_t> out) noexcept {
        if (prev.size() != out.size()) {
            return std::unexpected(Error::InvalidInput);
        }

        std::array<std::uint8_t, kNumPretreeSymbols> pre_lens{};
        for (std::uint8_t& len : pre_lens) {
            auto r = bits.read_bits(4);
            if (!r) {
                return std::unexpected(r.error());
            }
            len = static_cast<std::uint8_t>(*r);
        }

        HuffmanDecodeTable<8, kNumPretreeSymbols, kMaxPretreeCodeBits> pretree;
        auto state = pretree.build(pre_lens);
        if (!state || *state != TableState::Complete) {
            return std::unexpected(Error::CorruptStream);
        }

        std::size_t idx = 0;
        while (idx < out.size()) {
            auto sym = pretree.decode(bits);
            if (!sym) {
                return std::unexpected(sym.error());
            }

            if (*sym == 17) {
                auto extra = bits.read_bits(4);
                if (!extra) {
                    return std::unexpected(extra.error());
                }
                const std::size_t run = 4u + *extra;
                if (run > out.size() - idx) {
                    return std::unexpected(Error::CorruptStream);
                }
                std::fill_n(out.data() + idx, run, std::uint8_t{0});
                idx += run;
            } else if (*sym == 18) {
                auto extra = bits.read_bits(5);
                if (!extra) {
                    return std::unexpected(extra.error());
                }
                const std::size_t run = 20u + *extra;
                if (run > out.size() - idx) {
                    return std::unexpected(Error::CorruptStream);
                }
                std::fill_n(out.data() + idx, run, std::uint8_t{0});
                idx += run;
            } else if (*sym == 19) {
                auto extra = bits.read_bits(1);
                if (!extra) {
                    return std::unexpected(extra.error());
                }
                const std::size_t run = 4u + *extra;
                if (run > out.size() - idx) {
                    return std::unexpected(Error::CorruptStream);
                }
                auto diff = pretree.decode(bits);
                if (!diff || *diff > 16) {
                    return std::unexpected(Error::CorruptStream);
                }
                const int val = (static_cast<int>(prev[idx]) - static_cast<int>(*diff) + 17) % 17;
                std::fill_n(out.data() + idx, run, static_cast<std::uint8_t>(val));
                idx += run;
            } else if (*sym <= 16) {
                const int val = (static_cast<int>(prev[idx]) - static_cast<int>(*sym) + 17) % 17;
                out[idx] = static_cast<std::uint8_t>(val);
                ++idx;
            } else {
                return std::unexpected(Error::CorruptStream);
            }
        }

        return {};
    }

    namespace {

        struct PretreeToken {
            std::uint8_t sym = 0;
            std::uint8_t extra_bits = 0;
            std::uint8_t extra_val = 0;
            bool has_diff = false;
            std::uint8_t diff = 0;
        };

        struct EncodedPretree {
            std::vector<PretreeToken> tokens;
            std::array<std::uint32_t, kNumPretreeSymbols> pre_freqs{};
            std::array<std::uint8_t, kNumPretreeSymbols> pre_lens{};
            std::array<std::uint32_t, kNumPretreeSymbols> pre_codes{};
        };

        [[nodiscard]] EncodedPretree encode_pretree(std::span<const std::uint8_t> prev,
                                                    std::span<const std::uint8_t> cur) {
            EncodedPretree encoded;
            encoded.tokens.reserve(cur.size());

            std::size_t i = 0;
            while (i < cur.size()) {
                if (cur[i] == 0) {
                    std::size_t run = 1;
                    while (i + run < cur.size() && cur[i + run] == 0 && run < 51) {
                        ++run;
                    }
                    if (run >= 20) {
                        encoded.tokens.push_back(
                            {18, 5, static_cast<std::uint8_t>(run - 20), false, 0});
                        ++encoded.pre_freqs[18];
                        i += run;
                        continue;
                    }
                    if (run >= 4) {
                        encoded.tokens.push_back(
                            {17, 4, static_cast<std::uint8_t>(run - 4), false, 0});
                        ++encoded.pre_freqs[17];
                        i += run;
                        continue;
                    }
                } else {
                    std::size_t run = 1;
                    while (i + run < cur.size() && cur[i + run] == cur[i] && run < 5) {
                        ++run;
                    }
                    if (run >= 4) {
                        const std::uint8_t diff = static_cast<std::uint8_t>(
                            (static_cast<int>(prev[i]) - static_cast<int>(cur[i]) + 17) % 17);
                        encoded.tokens.push_back(
                            {19, 1, static_cast<std::uint8_t>(run - 4), true, diff});
                        ++encoded.pre_freqs[19];
                        ++encoded.pre_freqs[diff];
                        i += run;
                        continue;
                    }
                }

                const std::uint8_t diff = static_cast<std::uint8_t>(
                    (static_cast<int>(prev[i]) - static_cast<int>(cur[i]) + 17) % 17);
                encoded.tokens.push_back({diff, 0, 0, false, 0});
                ++encoded.pre_freqs[diff];
                ++i;
            }

            build_canonical_code(encoded.pre_freqs, kMaxPretreeCodeBits, encoded.pre_lens,
                                 encoded.pre_codes);
            return encoded;
        }

    } // namespace

    void write_code_lengths(BitWriter& bits,
                            std::span<const std::uint8_t> prev,
                            std::span<const std::uint8_t> cur) {
        const EncodedPretree encoded = encode_pretree(prev, cur);

        for (const std::uint8_t len : encoded.pre_lens) {
            bits.write_bits(len, 4);
        }

        for (const PretreeToken& tok : encoded.tokens) {
            bits.write_bits(encoded.pre_codes[tok.sym], encoded.pre_lens[tok.sym]);
            if (tok.extra_bits > 0) {
                bits.write_bits(tok.extra_val, tok.extra_bits);
            }
            if (tok.has_diff) {
                bits.write_bits(encoded.pre_codes[tok.diff], encoded.pre_lens[tok.diff]);
            }
        }
    }

    std::uint32_t measure_code_lengths_bits(std::span<const std::uint8_t> prev,
                                            std::span<const std::uint8_t> cur) {
        const EncodedPretree encoded = encode_pretree(prev, cur);
        std::uint32_t total = static_cast<std::uint32_t>(kNumPretreeSymbols * 4u);
        for (std::size_t sym = 0; sym < kNumPretreeSymbols; ++sym) {
            total += encoded.pre_freqs[sym] * encoded.pre_lens[sym];
        }
        for (const PretreeToken& tok : encoded.tokens) {
            total += tok.extra_bits;
        }
        return total;
    }

} // namespace xgompress::detail
