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

#include "Bitstream.hpp"
#include "LzxConstants.hpp"
#include "xgompress/Error.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace xgompress::detail {

    enum class TableState : std::uint8_t {
        Empty,
        Complete,
    };

    template <std::uint32_t TableBits, std::size_t MaxSymbols,
              std::uint32_t MaxCodeBits = kMaxCodewordBits>
    class HuffmanDecodeTable {
    public:
        static_assert(TableBits >= 1 && TableBits <= MaxCodeBits);
        static_assert(MaxCodeBits <= 16);

        [[nodiscard]] bool is_empty() const noexcept {
            return empty_;
        }

        void clear() noexcept {
            table_.fill(0);
            nodes_.fill({0, 0});
            empty_ = true;
        }

        [[nodiscard]] Result<TableState> build(std::span<const std::uint8_t> lengths) noexcept {
            if (lengths.size() > MaxSymbols) {
                return std::unexpected(Error::CorruptStream);
            }

            std::array<std::uint32_t, MaxCodeBits + 1> count{};
            for (const std::uint8_t len : lengths) {
                if (len > MaxCodeBits) {
                    return std::unexpected(Error::CorruptStream);
                }
                if (len != 0) {
                    ++count[len];
                }
            }

            std::uint32_t kraft_sum = 0;
            for (std::uint32_t len = 1; len <= MaxCodeBits; ++len) {
                kraft_sum += count[len] << (MaxCodeBits - len);
            }

            if (kraft_sum == 0) {
                table_.fill(0);
                empty_ = true;
                return TableState::Empty;
            }
            if (kraft_sum != (std::uint32_t{1} << MaxCodeBits)) {
                return std::unexpected(Error::CorruptStream);
            }

            std::array<std::uint32_t, MaxCodeBits + 2> next_code{};
            for (std::uint32_t len = 1; len <= MaxCodeBits; ++len) {
                next_code[len + 1] = (next_code[len] + count[len]) << 1;
            }

            table_.fill(0);
            std::size_t next_node = 0;

            for (std::size_t sym = 0; sym < lengths.size(); ++sym) {
                const std::uint32_t len = lengths[sym];
                if (len == 0) {
                    continue;
                }

                const std::uint32_t code = next_code[len]++;
                const std::int32_t leaf = static_cast<std::int32_t>((sym << 5) | len);

                if (len <= TableBits) {
                    const std::uint32_t shift = TableBits - len;
                    const std::uint32_t prefix = code << shift;
                    const std::uint32_t fill = std::uint32_t{1} << shift;
                    for (std::uint32_t i = 0; i < fill; ++i) {
                        table_[prefix + i] = leaf;
                    }
                    continue;
                }

                const std::uint32_t extra = len - TableBits;
                const std::uint32_t root_idx = code >> extra;
                std::int32_t slot_val = table_[root_idx];
                std::size_t cur_node = 0;

                if (slot_val == 0) {
                    if (next_node >= nodes_.size()) {
                        return std::unexpected(Error::CorruptStream);
                    }
                    nodes_[next_node] = {0, 0};
                    cur_node = next_node++;
                    table_[root_idx] = -static_cast<std::int32_t>(cur_node + 1);
                } else if (slot_val < 0) {
                    cur_node = static_cast<std::size_t>(-slot_val - 1);
                } else {
                    return std::unexpected(Error::CorruptStream);
                }

                for (std::uint32_t b = extra - 1; b > 0; --b) {
                    const std::uint32_t dir = (code >> b) & 1u;
                    const std::int32_t child = nodes_[cur_node][dir];
                    if (child == 0) {
                        if (next_node >= nodes_.size()) {
                            return std::unexpected(Error::CorruptStream);
                        }
                        nodes_[next_node] = {0, 0};
                        const std::size_t allocated = next_node++;
                        nodes_[cur_node][dir] = -static_cast<std::int32_t>(allocated + 1);
                        cur_node = allocated;
                    } else if (child < 0) {
                        cur_node = static_cast<std::size_t>(-child - 1);
                    } else {
                        return std::unexpected(Error::CorruptStream);
                    }
                }

                const std::uint32_t dir = code & 1u;
                nodes_[cur_node][dir] = leaf;
            }

            empty_ = false;
            return TableState::Complete;
        }

        [[nodiscard]] Result<std::uint16_t> decode(BitReader& bits) const noexcept {
            if (empty_) {
                return std::unexpected(Error::CorruptStream);
            }

            const std::uint32_t peek = bits.peek_bits(MaxCodeBits);
            std::int32_t entry = table_[peek >> (MaxCodeBits - TableBits)];

            if (entry < 0) {
                std::uint32_t shift = MaxCodeBits - TableBits;
                while (entry < 0 && shift > 0) {
                    --shift;
                    const std::size_t node_idx = static_cast<std::size_t>(-entry - 1);
                    if (node_idx >= nodes_.size()) {
                        return std::unexpected(Error::CorruptStream);
                    }
                    const std::uint32_t dir = (peek >> shift) & 1u;
                    entry = nodes_[node_idx][dir];
                }
            }

            if (entry <= 0) {
                return std::unexpected(Error::CorruptStream);
            }

            const std::uint32_t len = static_cast<std::uint32_t>(entry & 31);
            const std::uint16_t sym = static_cast<std::uint16_t>(entry >> 5);
            auto ok = bits.consume_bits(len);
            if (!ok) {
                return std::unexpected(ok.error());
            }
            return sym;
        }

    private:
        std::array<std::int32_t, std::size_t{1} << TableBits> table_{};
        std::array<std::array<std::int32_t, 2>, MaxSymbols> nodes_{};
        bool empty_ = true;
    };

    void generate_canonical_codewords(std::span<const std::uint8_t> lengths,
                                      std::span<std::uint32_t> codewords_out) noexcept;

    void build_canonical_code(std::span<const std::uint32_t> freqs,
                              std::uint32_t max_bits,
                              std::span<std::uint8_t> lengths_out,
                              std::span<std::uint32_t> codewords_out);

    [[nodiscard]] Result<void> read_code_lengths(BitReader& bits,
                                                 std::span<const std::uint8_t> prev,
                                                 std::span<std::uint8_t> out) noexcept;

    void write_code_lengths(BitWriter& bits,
                            std::span<const std::uint8_t> prev,
                            std::span<const std::uint8_t> cur);

    [[nodiscard]] std::uint32_t measure_code_lengths_bits(std::span<const std::uint8_t> prev,
                                                          std::span<const std::uint8_t> cur);

} // namespace xgompress::detail
