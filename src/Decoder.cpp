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

#include "xgompress/Decoder.hpp"

#include "Bitstream.hpp"
#include "E8Filter.hpp"
#include "Huffman.hpp"
#include "LzxConstants.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <span>
#include <utility>
#include <vector>

namespace xgompress {

    struct Decoder::Impl {
        DecoderConfig config;
        std::uint32_t window_bits = 16;
        std::uint32_t window_mask = 0xFFFFu;
        std::size_t main_symbols = 0;

        std::vector<std::uint8_t> window;
        std::uint32_t window_pos = 0;
        std::uint64_t total_decoded = 0;
        std::uint32_t ref_data_size = 0;
        std::array<std::uint32_t, detail::kNumRepeatOffsets> r = {1, 1, 1};

        bool started = false;
        bool header_read = false;
        std::uint32_t e8_file_size = 0;
        std::uint32_t e8_pos = 0;
        std::uint32_t frame_count = 0;

        detail::BlockType block_type = detail::BlockType::None;
        std::uint32_t block_size = 0;
        std::uint32_t block_remaining = 0;

        std::array<std::uint8_t, detail::kMaxMainSymbols> main_lengths{};
        std::array<std::uint8_t, detail::kNumLengthSymbols> length_lengths{};
        std::array<std::uint8_t, detail::kNumAlignedSymbols> aligned_lengths{};

        detail::HuffmanDecodeTable<10, detail::kMaxMainSymbols, detail::kMaxCodewordBits> main_table;
        detail::HuffmanDecodeTable<8, detail::kNumLengthSymbols, detail::kMaxCodewordBits>
            length_table;
        detail::HuffmanDecodeTable<7, detail::kNumAlignedSymbols, detail::kMaxAlignedCodeBits>
            aligned_table;

        explicit Impl(DecoderConfig decoder_config)
            : config(decoder_config),
              window_bits(static_cast<std::uint32_t>(std::countr_zero(decoder_config.window_size))),
              window_mask(decoder_config.window_size - 1u),
              main_symbols(detail::main_symbols_for_window_bits(window_bits)),
              window(decoder_config.window_size, 0) {}

        void reset_state() noexcept {
            window_pos = 0;
            total_decoded = 0;
            ref_data_size = 0;
            r = {1, 1, 1};
            started = false;
            header_read = false;
            e8_file_size = 0;
            e8_pos = 0;
            frame_count = 0;
            block_type = detail::BlockType::None;
            block_size = 0;
            block_remaining = 0;
            main_lengths.fill(0);
            length_lengths.fill(0);
            aligned_lengths.fill(0);
            main_table.clear();
            length_table.clear();
            aligned_table.clear();
        }

        [[nodiscard]] Result<void> read_block_header(detail::BitReader& bits) noexcept {
            if (!header_read) {
                header_read = true;
                auto has_e8 = bits.read_bits(1);
                if (!has_e8) {
                    return std::unexpected(has_e8.error());
                }
                if (*has_e8 != 0) {
                    auto hi = bits.read_bits(16);
                    auto lo = bits.read_bits(16);
                    if (!hi || !lo) {
                        return std::unexpected(Error::CorruptStream);
                    }
                    e8_file_size = (*hi << 16) | *lo;
                } else {
                    e8_file_size = 0;
                }
            }

            if (block_type == detail::BlockType::Uncompressed) {
                if ((block_size & 1u) != 0) {
                    auto skipped = bits.skip_raw_byte();
                    if (!skipped) {
                        return std::unexpected(skipped.error());
                    }
                }
                block_type = detail::BlockType::None;
                bits.resume_bit_mode();
            }

            auto raw_type = bits.read_bits(3);
            if (!raw_type) {
                return std::unexpected(raw_type.error());
            }
            if (*raw_type < 1u || *raw_type > 3u) {
                return std::unexpected(Error::CorruptStream);
            }

            auto size_hi = bits.read_bits(16);
            auto size_lo = bits.read_bits(8);
            if (!size_hi || !size_lo) {
                return std::unexpected(Error::CorruptStream);
            }

            block_size = (*size_hi << 8) | *size_lo;
            block_remaining = block_size;
            block_type = static_cast<detail::BlockType>(*raw_type);

            if (block_type == detail::BlockType::Uncompressed) {
                auto aligned = bits.align_uncompressed_header();
                if (!aligned) {
                    return std::unexpected(aligned.error());
                }
                for (std::uint32_t& recent : r) {
                    auto val = bits.read_raw_u32_le();
                    if (!val) {
                        return std::unexpected(val.error());
                    }
                    recent = *val;
                }
                return {};
            }

            if (block_type == detail::BlockType::Aligned) {
                for (std::uint8_t& len : aligned_lengths) {
                    auto val = bits.read_bits(3);
                    if (!val) {
                        return std::unexpected(val.error());
                    }
                    len = static_cast<std::uint8_t>(*val);
                }
                auto aligned_state = aligned_table.build(aligned_lengths);
                if (!aligned_state || *aligned_state != detail::TableState::Complete) {
                    return std::unexpected(Error::CorruptStream);
                }
            }

            std::array<std::uint8_t, detail::kMaxMainSymbols> prev_main{};
            std::copy_n(main_lengths.data(), main_symbols, prev_main.data());

            auto lit_res = detail::read_code_lengths(
                bits, std::span<const std::uint8_t>(prev_main.data(), detail::kNumChars),
                std::span<std::uint8_t>(main_lengths.data(), detail::kNumChars));
            if (!lit_res) {
                return std::unexpected(lit_res.error());
            }

            const std::size_t match_syms = main_symbols - detail::kNumChars;
            auto match_res = detail::read_code_lengths(
                bits,
                std::span<const std::uint8_t>(prev_main.data() + detail::kNumChars, match_syms),
                std::span<std::uint8_t>(main_lengths.data() + detail::kNumChars, match_syms));
            if (!match_res) {
                return std::unexpected(match_res.error());
            }

            auto main_state =
                main_table.build(std::span<const std::uint8_t>(main_lengths.data(), main_symbols));
            if (!main_state) {
                return std::unexpected(main_state.error());
            }
            if (block_size > 0 && *main_state != detail::TableState::Complete) {
                return std::unexpected(Error::CorruptStream);
            }

            std::array<std::uint8_t, detail::kNumLengthSymbols> prev_len = length_lengths;
            auto len_res = detail::read_code_lengths(bits, prev_len, length_lengths);
            if (!len_res) {
                return std::unexpected(len_res.error());
            }

            auto len_state = length_table.build(length_lengths);
            if (!len_state) {
                return std::unexpected(len_state.error());
            }

            return {};
        }

        [[nodiscard]] Result<void> decode_frame_internal(
            detail::BitReader& bits,
            std::span<std::uint8_t> out_slice) noexcept {
            const std::uint32_t frame_len = static_cast<std::uint32_t>(out_slice.size());
            const std::uint32_t frame_start_pos = window_pos;
            std::uint32_t frame_remaining = frame_len;

            while (frame_remaining > 0) {
                if (block_remaining == 0) {
                    auto hdr = read_block_header(bits);
                    if (!hdr) {
                        return std::unexpected(hdr.error());
                    }
                }

                const std::uint32_t this_run = std::min(block_remaining, frame_remaining);
                if (this_run == 0) {
                    continue;
                }

                if (block_type == detail::BlockType::Uncompressed) {
                    const std::uint32_t first =
                        std::min(this_run, config.window_size - window_pos);
                    auto r1 = bits.read_raw_bytes(
                        std::span<std::uint8_t>(window.data() + window_pos, first));
                    if (!r1) {
                        return std::unexpected(r1.error());
                    }
                    if (this_run > first) {
                        auto r2 = bits.read_raw_bytes(
                            std::span<std::uint8_t>(window.data(), this_run - first));
                        if (!r2) {
                            return std::unexpected(r2.error());
                        }
                    }
                    window_pos = (window_pos + this_run) & window_mask;
                    total_decoded += this_run;
                    block_remaining -= this_run;
                    frame_remaining -= this_run;
                    continue;
                }

                std::uint32_t decoded = 0;
                while (decoded < this_run) {
                    auto sym = main_table.decode(bits);
                    if (!sym) {
                        return std::unexpected(sym.error());
                    }

                    if (*sym < detail::kNumChars) {
                        window[window_pos] = static_cast<std::uint8_t>(*sym);
                        window_pos = (window_pos + 1u) & window_mask;
                        ++decoded;
                        continue;
                    }

                    const std::uint32_t hdr = static_cast<std::uint32_t>(*sym) - detail::kNumChars;
                    const std::uint32_t slot = hdr >> 3;
                    std::uint32_t match_len = hdr & 7u;
                    if (match_len == 7u) {
                        auto sec = length_table.decode(bits);
                        if (!sec) {
                            return std::unexpected(sec.error());
                        }
                        match_len += *sec;
                    }
                    match_len += kMinMatchLength;

                    std::uint32_t dist = 0;
                    if (slot == 0) {
                        dist = r[0];
                    } else if (slot == 1) {
                        std::swap(r[0], r[1]);
                        dist = r[0];
                    } else if (slot == 2) {
                        std::swap(r[0], r[2]);
                        dist = r[0];
                    } else {
                        const std::uint32_t extra_bits = detail::kExtraOffsetBits[slot];
                        std::uint32_t extra = 0;
                        if (block_type == detail::BlockType::Aligned && extra_bits >= 3u) {
                            if (extra_bits > 3u) {
                                auto verb = bits.read_bits(extra_bits - 3u);
                                if (!verb) {
                                    return std::unexpected(verb.error());
                                }
                                extra = (*verb) << 3;
                            }
                            auto al = aligned_table.decode(bits);
                            if (!al) {
                                return std::unexpected(al.error());
                            }
                            extra |= *al;
                        } else if (extra_bits > 0u) {
                            auto verb = bits.read_bits(extra_bits);
                            if (!verb) {
                                return std::unexpected(verb.error());
                            }
                            extra = *verb;
                        }
                        dist = static_cast<std::uint32_t>(detail::kPositionBase[slot]) + extra;
                        r[2] = r[1];
                        r[1] = r[0];
                        r[0] = dist;
                    }

                    if (dist == 0 || dist > config.window_size) {
                        return std::unexpected(Error::CorruptStream);
                    }

                    const std::uint64_t decoded_so_far = total_decoded + decoded;
                    if (static_cast<std::uint64_t>(dist) > decoded_so_far) {
                        if (dist - window_pos > ref_data_size) {
                            return std::unexpected(Error::CorruptStream);
                        }
                    }

                    if (match_len > this_run - decoded) {
                        return std::unexpected(Error::CorruptStream);
                    }

                    const std::uint32_t src_pos = (window_pos - dist) & window_mask;
                    const std::uint32_t abs_diff =
                        (window_pos >= src_pos) ? (window_pos - src_pos) : (src_pos - window_pos);
                    if (abs_diff >= match_len && src_pos + match_len <= config.window_size &&
                        window_pos + match_len <= config.window_size) {
                        std::memcpy(window.data() + window_pos, window.data() + src_pos,
                                    match_len);
                        window_pos = (window_pos + match_len) & window_mask;
                    } else {
                        for (std::uint32_t k = 0; k < match_len; ++k) {
                            const std::uint32_t from = (window_pos - dist) & window_mask;
                            window[window_pos] = window[from];
                            window_pos = (window_pos + 1u) & window_mask;
                        }
                    }

                    decoded += match_len;
                }

                total_decoded += decoded;
                block_remaining -= decoded;
                frame_remaining -= decoded;
            }

            const std::uint32_t first_out =
                std::min(frame_len, config.window_size - frame_start_pos);
            std::copy_n(window.data() + frame_start_pos, first_out, out_slice.data());
            if (frame_len > first_out) {
                std::copy_n(window.data(), frame_len - first_out, out_slice.data() + first_out);
            }

            if (e8_file_size != 0) {
                if (frame_count < detail::kE8FrameLimit) {
                    detail::e8_postprocess(out_slice, e8_pos, e8_file_size);
                }
                e8_pos += frame_len;
            }
            ++frame_count;

            return {};
        }
    };

    Decoder::Decoder(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

    Decoder::Decoder(Decoder&&) noexcept = default;

    Decoder& Decoder::operator=(Decoder&&) noexcept = default;

    Decoder::~Decoder() = default;

    Result<Decoder> Decoder::create(const DecoderConfig& config) {
        auto valid = validate_config(config);
        if (!valid) {
            return std::unexpected(valid.error());
        }
        return Decoder(std::make_unique<Impl>(config));
    }

    const DecoderConfig& Decoder::config() const noexcept {
        static const DecoderConfig kEmptyConfig{};
        return impl_ ? impl_->config : kEmptyConfig;
    }

    Result<void> Decoder::reset() noexcept {
        if (!impl_) {
            return std::unexpected(Error::InvalidState);
        }
        impl_->reset_state();
        return {};
    }

    Result<void> Decoder::set_reference(std::span<const std::uint8_t> reference) {
        if (!impl_ || impl_->started) {
            return std::unexpected(Error::InvalidState);
        }
        if (reference.size() > impl_->config.window_size) {
            return std::unexpected(Error::InvalidInput);
        }

        const std::size_t pad = impl_->config.window_size - reference.size();
        std::fill_n(impl_->window.begin(), pad, std::uint8_t{0});
        std::copy(reference.begin(), reference.end(),
                  impl_->window.begin() + static_cast<std::ptrdiff_t>(pad));
        impl_->ref_data_size = reference.empty() ? 0u : impl_->config.window_size;
        return {};
    }

    Result<std::size_t> Decoder::decode_frame(std::span<const std::uint8_t> compressed_frame,
                                              std::span<std::uint8_t> output_frame) {
        if (!impl_) {
            return std::unexpected(Error::InvalidState);
        }
        if (output_frame.size() > impl_->config.frame_size) {
            return std::unexpected(Error::InvalidInput);
        }
        if (output_frame.empty()) {
            return std::size_t{0};
        }

        impl_->started = true;
        detail::BitReader bits(compressed_frame);
        if (impl_->block_type == detail::BlockType::Uncompressed) {
            bits.enter_raw_mode_at(0);
        }

        auto res = impl_->decode_frame_internal(bits, output_frame);
        if (!res) {
            return std::unexpected(res.error());
        }
        return output_frame.size();
    }

    Result<std::size_t> Decoder::decode(std::span<const std::uint8_t> compressed,
                                        std::span<std::uint8_t> output,
                                        std::span<const std::uint8_t> reference) {
        if (!impl_) {
            return std::unexpected(Error::InvalidState);
        }
        if (reference.size() > impl_->config.window_size) {
            return std::unexpected(Error::InvalidInput);
        }

        impl_->reset_state();
        if (!reference.empty()) {
            auto ref_res = set_reference(reference);
            if (!ref_res) {
                return std::unexpected(ref_res.error());
            }
        }

        if (output.empty()) {
            return std::size_t{0};
        }

        impl_->started = true;
        detail::BitReader bits(compressed);

        std::size_t offset = 0;
        while (offset < output.size()) {
            const std::size_t chunk =
                std::min<std::size_t>(impl_->config.frame_size, output.size() - offset);
            auto res = impl_->decode_frame_internal(bits, output.subspan(offset, chunk));
            if (!res) {
                return std::unexpected(res.error());
            }
            offset += chunk;
            if (offset < output.size()) {
                auto aligned = bits.align_frame_word();
                if (!aligned) {
                    return std::unexpected(aligned.error());
                }
            }
        }

        return output.size();
    }

} // namespace xgompress
