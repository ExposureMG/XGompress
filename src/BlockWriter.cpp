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

#include "BlockWriter.hpp"

#include "Huffman.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace xgompress::detail {

    void BlockStats::clear() noexcept {
        std::fill(main_freqs.begin(), main_freqs.end(), std::uint32_t{0});
        len_freqs.fill(0);
        aligned_freqs.fill(0);
        verbatim_extra_bits = 0;
        aligned_extra_bits = 0;
    }

    void BlockStats::add_tokens(std::span<const Token> tokens, RepeatOffsets& r) noexcept {
        for (const Token& tok : tokens) {
            if (tok.is_literal()) {
                ++main_freqs[tok.dist_or_lit];
                continue;
            }

            std::uint32_t slot = 0;
            if (const auto rep = r.find(tok.dist_or_lit)) {
                slot = *rep;
                r.apply_repeat(slot);
            } else {
                slot = position_slot_for_distance(tok.dist_or_lit);
                r.apply_new(tok.dist_or_lit);
                const std::uint32_t extra_bits = kExtraOffsetBits[slot];
                verbatim_extra_bits += extra_bits;
                if (extra_bits >= 3u) {
                    aligned_extra_bits += extra_bits - 3u;
                    const std::uint32_t low3 = static_cast<std::uint32_t>(
                        static_cast<std::int32_t>(tok.dist_or_lit) - kPositionBase[slot]);
                    ++aligned_freqs[low3 & 7u];
                } else {
                    aligned_extra_bits += extra_bits;
                }
            }

            const std::uint32_t len_off = static_cast<std::uint32_t>(tok.length) - 2u;
            const std::uint32_t len_hdr =
                std::min<std::uint32_t>(len_off, static_cast<std::uint32_t>(kNumPrimaryLengths));
            ++main_freqs[kNumChars + slot * kNumLengthHeaders + len_hdr];
            if (len_off >= kNumPrimaryLengths) {
                ++len_freqs[len_off - kNumPrimaryLengths];
            }
        }
    }

    void BlockStats::merge_from(const BlockStats& other) noexcept {
        for (std::size_t i = 0; i < main_freqs.size(); ++i) {
            main_freqs[i] += other.main_freqs[i];
        }
        for (std::size_t i = 0; i < len_freqs.size(); ++i) {
            len_freqs[i] += other.len_freqs[i];
        }
        for (std::size_t i = 0; i < aligned_freqs.size(); ++i) {
            aligned_freqs[i] += other.aligned_freqs[i];
        }
        verbatim_extra_bits += other.verbatim_extra_bits;
        aligned_extra_bits += other.aligned_extra_bits;
    }

    BlockPlan plan_compressed_block(const BlockStats& stats, const TreeState& prev_trees) {
        const std::size_t main_syms = stats.main_freqs.size();

        BlockPlan plan;
        plan.main_lens.resize(main_syms);
        plan.main_codes.resize(main_syms);

        build_canonical_code(stats.main_freqs, kMaxCodewordBits, plan.main_lens, plan.main_codes);
        build_canonical_code(stats.len_freqs, kMaxCodewordBits, plan.len_lens, plan.len_codes);

        const std::uint64_t tree_bits =
            measure_code_lengths_bits(
                std::span<const std::uint8_t>(prev_trees.main_lens).first(kNumChars),
                std::span<const std::uint8_t>(plan.main_lens).first(kNumChars)) +
            measure_code_lengths_bits(
                std::span<const std::uint8_t>(prev_trees.main_lens).subspan(kNumChars),
                std::span<const std::uint8_t>(plan.main_lens).subspan(kNumChars)) +
            measure_code_lengths_bits(prev_trees.len_lens, plan.len_lens);

        std::uint64_t token_base_bits = 0;
        for (std::size_t i = 0; i < main_syms; ++i) {
            token_base_bits += static_cast<std::uint64_t>(stats.main_freqs[i]) * plan.main_lens[i];
        }
        for (std::size_t i = 0; i < kNumLengthSymbols; ++i) {
            token_base_bits += static_cast<std::uint64_t>(stats.len_freqs[i]) * plan.len_lens[i];
        }

        const std::uint64_t verbatim_bits =
            3u + 24u + tree_bits + token_base_bits + stats.verbatim_extra_bits;

        bool has_aligned = false;
        for (const std::uint32_t f : stats.aligned_freqs) {
            if (f > 0) {
                has_aligned = true;
                break;
            }
        }

        if (has_aligned) {
            build_canonical_code(stats.aligned_freqs, kMaxAlignedCodeBits, plan.aligned_lens,
                                 plan.aligned_codes);
            std::uint64_t aligned_sym_bits = 0;
            for (std::size_t i = 0; i < kNumAlignedSymbols; ++i) {
                aligned_sym_bits +=
                    static_cast<std::uint64_t>(stats.aligned_freqs[i]) * plan.aligned_lens[i];
            }
            const std::uint64_t aligned_bits = 3u + 24u + (kNumAlignedSymbols * 3u) + tree_bits +
                                               token_base_bits + aligned_sym_bits +
                                               stats.aligned_extra_bits;
            if (aligned_bits < verbatim_bits) {
                plan.type = BlockType::Aligned;
                plan.total_bits = aligned_bits;
                return plan;
            }
        }

        plan.type = BlockType::Verbatim;
        plan.total_bits = verbatim_bits;
        return plan;
    }

    void FrameSink::reset(std::uint32_t frame_size, std::uint32_t e8_file_size) noexcept {
        bw_.clear();
        frame_size_ = frame_size;
        e8_file_size_ = e8_file_size;
        header_written_ = false;
        odd_uncompressed_pad_pending_ = false;
        in_raw_mode_ = false;
        frame_bytes_written_ = 0;
    }

    void FrameSink::ensure_stream_header() {
        if (header_written_) {
            return;
        }
        header_written_ = true;
        if (e8_file_size_ == 0) {
            bw_.write_bits(0, 1);
        } else {
            bw_.write_bits(1, 1);
            bw_.write_bits((e8_file_size_ >> 16) & 0xFFFFu, 16);
            bw_.write_bits(e8_file_size_ & 0xFFFFu, 16);
        }
    }

    void FrameSink::clear_pending_uncompressed_pad() {
        if (odd_uncompressed_pad_pending_) {
            const std::array<std::uint8_t, 1> pad{0};
            bw_.write_raw_bytes(pad);
            odd_uncompressed_pad_pending_ = false;
        }
        in_raw_mode_ = false;
    }

    void FrameSink::flush_current_frame(const FrameCallback& on_frame, bool align_bits) {
        if (align_bits) {
            bw_.align_frame_word();
        }
        const std::vector<std::uint8_t> frame_bytes = bw_.take();
        on_frame(frame_bytes, frame_bytes_written_);
        frame_bytes_written_ = 0;
    }

    void FrameSink::emit_compressed_block(std::span<const Token> tokens,
                                          std::uint32_t block_size,
                                          const BlockPlan& plan,
                                          TreeState& trees,
                                          RepeatOffsets& r,
                                          const FrameCallback& on_frame) {
        ensure_stream_header();
        clear_pending_uncompressed_pad();

        bw_.write_bits(static_cast<std::uint32_t>(plan.type), 3);
        bw_.write_u24_be(block_size);

        if (plan.type == BlockType::Aligned) {
            for (const std::uint8_t len : plan.aligned_lens) {
                bw_.write_bits(len, 3);
            }
        }

        write_code_lengths(bw_, std::span<const std::uint8_t>(trees.main_lens).first(kNumChars),
                           std::span<const std::uint8_t>(plan.main_lens).first(kNumChars));
        write_code_lengths(bw_, std::span<const std::uint8_t>(trees.main_lens).subspan(kNumChars),
                           std::span<const std::uint8_t>(plan.main_lens).subspan(kNumChars));
        write_code_lengths(bw_, trees.len_lens, plan.len_lens);

        std::copy(plan.main_lens.begin(), plan.main_lens.end(), trees.main_lens.begin());
        trees.len_lens = plan.len_lens;

        for (const Token& tok : tokens) {
            if (tok.is_literal()) {
                const std::uint32_t sym = tok.dist_or_lit;
                bw_.write_bits(plan.main_codes[sym], plan.main_lens[sym]);
                ++frame_bytes_written_;
            } else {
                std::uint32_t slot = 0;
                bool is_new = false;
                if (const auto rep = r.find(tok.dist_or_lit)) {
                    slot = *rep;
                    r.apply_repeat(slot);
                } else {
                    slot = position_slot_for_distance(tok.dist_or_lit);
                    r.apply_new(tok.dist_or_lit);
                    is_new = true;
                }

                const std::uint32_t len_off = static_cast<std::uint32_t>(tok.length) - 2u;
                const std::uint32_t len_hdr =
                    std::min<std::uint32_t>(len_off, static_cast<std::uint32_t>(kNumPrimaryLengths));
                const std::uint32_t main_sym = kNumChars + slot * kNumLengthHeaders + len_hdr;
                bw_.write_bits(plan.main_codes[main_sym], plan.main_lens[main_sym]);

                if (len_off >= kNumPrimaryLengths) {
                    const std::uint32_t sec = len_off - kNumPrimaryLengths;
                    bw_.write_bits(plan.len_codes[sec], plan.len_lens[sec]);
                }

                if (is_new) {
                    const std::uint32_t extra_bits = kExtraOffsetBits[slot];
                    if (extra_bits > 0) {
                        const std::uint32_t extra = static_cast<std::uint32_t>(
                            static_cast<std::int32_t>(tok.dist_or_lit) - kPositionBase[slot]);
                        if (plan.type == BlockType::Aligned && extra_bits >= 3u) {
                            if (extra_bits > 3u) {
                                bw_.write_bits(extra >> 3, extra_bits - 3u);
                            }
                            const std::uint32_t low3 = extra & 7u;
                            bw_.write_bits(plan.aligned_codes[low3], plan.aligned_lens[low3]);
                        } else {
                            bw_.write_bits(extra, extra_bits);
                        }
                    }
                }

                frame_bytes_written_ += tok.length;
            }

            if (frame_bytes_written_ == frame_size_) {
                flush_current_frame(on_frame, true);
            }
        }
    }

    void FrameSink::emit_uncompressed_block(std::span<const std::uint8_t> raw_bytes,
                                            const RepeatOffsets& r,
                                            const FrameCallback& on_frame) {
        ensure_stream_header();
        clear_pending_uncompressed_pad();

        bw_.write_bits(static_cast<std::uint32_t>(BlockType::Uncompressed), 3);
        bw_.write_u24_be(static_cast<std::uint32_t>(raw_bytes.size()));
        bw_.align_uncompressed_header();
        for (const std::uint32_t recent : r.r) {
            bw_.write_raw_u32_le(recent);
        }

        odd_uncompressed_pad_pending_ = (raw_bytes.size() & 1u) != 0;
        in_raw_mode_ = true;

        std::size_t offset = 0;
        while (offset < raw_bytes.size()) {
            const std::size_t room = frame_size_ - frame_bytes_written_;
            const std::size_t chunk = std::min(room, raw_bytes.size() - offset);
            bw_.write_raw_bytes(raw_bytes.subspan(offset, chunk));
            offset += chunk;
            frame_bytes_written_ += static_cast<std::uint32_t>(chunk);
            if (frame_bytes_written_ == frame_size_) {
                flush_current_frame(on_frame, false);
            }
        }
    }

    void FrameSink::flush_final(const FrameCallback& on_frame) {
        if (frame_bytes_written_ > 0) {
            flush_current_frame(on_frame, !in_raw_mode_);
        }
    }

} // namespace xgompress::detail
