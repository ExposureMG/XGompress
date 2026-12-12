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
#include "xgompress/Encoder.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace xgompress::detail {

    struct Token {
        std::uint32_t dist_or_lit = 0;
        std::uint16_t length = 0;

        [[nodiscard]] static constexpr Token literal(std::uint8_t byte) noexcept {
            return Token{byte, 0};
        }

        [[nodiscard]] static constexpr Token match(std::uint32_t dist,
                                                   std::uint16_t len) noexcept {
            return Token{dist, len};
        }

        [[nodiscard]] constexpr bool is_literal() const noexcept {
            return length == 0;
        }
    };

    struct RepeatOffsets {
        std::array<std::uint32_t, kNumRepeatOffsets> r = {1, 1, 1};

        constexpr void reset() noexcept {
            r = {1, 1, 1};
        }

        [[nodiscard]] constexpr std::optional<std::uint32_t> find(
            std::uint32_t dist) const noexcept {
            for (std::uint32_t i = 0; i < kNumRepeatOffsets; ++i) {
                if (r[i] == dist) {
                    return i;
                }
            }
            return std::nullopt;
        }

        constexpr void apply_repeat(std::uint32_t idx) noexcept {
            if (idx == 1) {
                std::swap(r[0], r[1]);
            } else if (idx == 2) {
                std::swap(r[0], r[2]);
            }
        }

        constexpr void apply_new(std::uint32_t dist) noexcept {
            r[2] = r[1];
            r[1] = r[0];
            r[0] = dist;
        }
    };

    struct TreeState {
        std::vector<std::uint8_t> main_lens;
        std::array<std::uint8_t, kNumLengthSymbols> len_lens{};

        explicit TreeState(std::size_t main_symbols) : main_lens(main_symbols, 0) {}

        void reset() noexcept {
            std::fill(main_lens.begin(), main_lens.end(), std::uint8_t{0});
            len_lens.fill(0);
        }
    };

    struct BlockStats {
        std::vector<std::uint32_t> main_freqs;
        std::array<std::uint32_t, kNumLengthSymbols> len_freqs{};
        std::array<std::uint32_t, kNumAlignedSymbols> aligned_freqs{};
        std::uint64_t verbatim_extra_bits = 0;
        std::uint64_t aligned_extra_bits = 0;

        explicit BlockStats(std::size_t main_symbols) : main_freqs(main_symbols, 0) {}

        void clear() noexcept;
        void add_tokens(std::span<const Token> tokens, RepeatOffsets& r) noexcept;
        void merge_from(const BlockStats& other) noexcept;
    };

    struct BlockPlan {
        BlockType type = BlockType::Verbatim;
        std::uint64_t total_bits = 0;
        std::vector<std::uint8_t> main_lens;
        std::vector<std::uint32_t> main_codes;
        std::array<std::uint8_t, kNumLengthSymbols> len_lens{};
        std::array<std::uint32_t, kNumLengthSymbols> len_codes{};
        std::array<std::uint8_t, kNumAlignedSymbols> aligned_lens{};
        std::array<std::uint32_t, kNumAlignedSymbols> aligned_codes{};
    };

    [[nodiscard]] BlockPlan plan_compressed_block(const BlockStats& stats,
                                                    const TreeState& prev_trees);

    [[nodiscard]] constexpr std::uint64_t uncompressed_block_bits(
        std::uint32_t block_size) noexcept {
        return 3u + 24u + 16u + 96u + static_cast<std::uint64_t>(block_size) * 8u +
               ((block_size & 1u) ? 8u : 0u);
    }

    class FrameSink {
    public:
        void reset(std::uint32_t frame_size, std::uint32_t e8_file_size) noexcept;

        void emit_compressed_block(std::span<const Token> tokens,
                                   std::uint32_t block_size,
                                   const BlockPlan& plan,
                                   TreeState& trees,
                                   RepeatOffsets& r,
                                   const FrameCallback& on_frame);

        void emit_uncompressed_block(std::span<const std::uint8_t> raw_bytes,
                                     const RepeatOffsets& r,
                                     const FrameCallback& on_frame);

        void flush_final(const FrameCallback& on_frame);

    private:
        void ensure_stream_header();
        void clear_pending_uncompressed_pad();
        void flush_current_frame(const FrameCallback& on_frame, bool align_bits);

        BitWriter bw_;
        std::uint32_t frame_size_ = 0x8000;
        std::uint32_t e8_file_size_ = 0;
        bool header_written_ = false;
        bool odd_uncompressed_pad_pending_ = false;
        bool in_raw_mode_ = false;
        std::uint32_t frame_bytes_written_ = 0;
    };

} // namespace xgompress::detail
