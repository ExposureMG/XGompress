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

#include "xgompress/Error.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace xgompress::detail {

    class BitReader {
    public:
        explicit BitReader(std::span<const std::uint8_t> data) noexcept : data_(data) {}

        [[nodiscard]] bool in_raw_mode() const noexcept {
            return raw_mode_;
        }

        [[nodiscard]] std::size_t raw_position() const noexcept {
            return pos_;
        }

        [[nodiscard]] std::size_t input_size() const noexcept {
            return data_.size();
        }

        void enter_raw_mode_at(std::size_t offset) noexcept {
            pos_ = offset;
            bit_run_start_ = offset;
            bitbuf_ = 0;
            bitcount_ = 0;
            pad_bits_ = 0;
            bits_consumed_ = 0;
            raw_mode_ = true;
        }

        void resume_bit_mode() noexcept {
            bit_run_start_ = pos_;
            bitbuf_ = 0;
            bitcount_ = 0;
            pad_bits_ = 0;
            bits_consumed_ = 0;
            raw_mode_ = false;
        }

        [[nodiscard]] std::uint32_t peek_bits(std::uint32_t n) noexcept {
            ensure_bits(n);
            return static_cast<std::uint32_t>(bitbuf_ >> (64u - n));
        }

        [[nodiscard]] Result<void> consume_bits(std::uint32_t n) noexcept {
            if (n == 0) {
                return {};
            }
            if (n > bitcount_ - pad_bits_) {
                return std::unexpected(Error::CorruptStream);
            }
            if (n == 64) {
                bitbuf_ = 0;
            } else {
                bitbuf_ <<= n;
            }
            bitcount_ -= n;
            bits_consumed_ += n;
            return {};
        }

        [[nodiscard]] Result<std::uint32_t> read_bits(std::uint32_t n) noexcept {
            if (n == 0) {
                return 0u;
            }
            const std::uint32_t value = peek_bits(n);
            auto ok = consume_bits(n);
            if (!ok) {
                return std::unexpected(ok.error());
            }
            return value;
        }

        [[nodiscard]] Result<void> align_uncompressed_header() noexcept {
            const std::size_t raw_pos = bit_run_start_ + ((bits_consumed_ / 16) + 1) * 2;
            if (raw_pos > data_.size()) {
                return std::unexpected(Error::CorruptStream);
            }
            pos_ = raw_pos;
            bitbuf_ = 0;
            bitcount_ = 0;
            pad_bits_ = 0;
            bits_consumed_ = 0;
            raw_mode_ = true;
            return {};
        }

        [[nodiscard]] Result<void> align_frame_word() noexcept {
            if (raw_mode_) {
                return {};
            }
            const std::size_t rem = bits_consumed_ % 16;
            if (rem != 0) {
                ensure_bits(static_cast<std::uint32_t>(16 - rem));
                return consume_bits(static_cast<std::uint32_t>(16 - rem));
            }
            return {};
        }

        [[nodiscard]] Result<std::uint32_t> read_raw_u32_le() noexcept {
            if (!raw_mode_ || pos_ + 4 > data_.size()) {
                return std::unexpected(Error::CorruptStream);
            }
            const std::uint32_t value = static_cast<std::uint32_t>(data_[pos_]) |
                                        (static_cast<std::uint32_t>(data_[pos_ + 1]) << 8) |
                                        (static_cast<std::uint32_t>(data_[pos_ + 2]) << 16) |
                                        (static_cast<std::uint32_t>(data_[pos_ + 3]) << 24);
            pos_ += 4;
            return value;
        }

        [[nodiscard]] Result<void> read_raw_bytes(std::span<std::uint8_t> dst) noexcept {
            if (!raw_mode_ || dst.size() > data_.size() - pos_) {
                return std::unexpected(Error::CorruptStream);
            }
            std::copy_n(data_.data() + pos_, dst.size(), dst.data());
            pos_ += dst.size();
            return {};
        }

        [[nodiscard]] Result<void> skip_raw_byte() noexcept {
            if (!raw_mode_ || pos_ >= data_.size()) {
                return std::unexpected(Error::CorruptStream);
            }
            pos_ += 1;
            return {};
        }

    private:
        void ensure_bits(std::uint32_t n) noexcept {
            while (bitcount_ < n) {
                if (pos_ + 2 <= data_.size()) {
                    const std::uint64_t word =
                        static_cast<std::uint64_t>(data_[pos_]) |
                        (static_cast<std::uint64_t>(data_[pos_ + 1]) << 8);
                    pos_ += 2;
                    bitbuf_ |= word << (48u - bitcount_);
                    bitcount_ += 16;
                } else {
                    pos_ = data_.size();
                    bitcount_ += 16;
                    pad_bits_ += 16;
                }
            }
        }

        std::span<const std::uint8_t> data_;
        std::uint64_t bitbuf_ = 0;
        std::uint32_t bitcount_ = 0;
        std::uint32_t pad_bits_ = 0;
        std::size_t pos_ = 0;
        std::size_t bit_run_start_ = 0;
        std::size_t bits_consumed_ = 0;
        bool raw_mode_ = false;
    };

    class BitWriter {
    public:
        void write_bits(std::uint32_t value, std::uint32_t num_bits) {
            if (num_bits == 0) {
                return;
            }
            if (bitcount_ + num_bits > 64) {
                drain_words();
            }
            const std::uint64_t mask =
                (num_bits == 32) ? 0xFFFFFFFFull : ((std::uint64_t{1} << num_bits) - 1u);
            const std::uint32_t shift = 64u - bitcount_ - num_bits;
            bitbuf_ |= (static_cast<std::uint64_t>(value) & mask) << shift;
            bitcount_ += num_bits;
            if (bitcount_ >= 16) {
                drain_words();
            }
        }

        void write_u24_be(std::uint32_t value) {
            write_bits((value >> 8) & 0xFFFFu, 16);
            write_bits(value & 0xFFu, 8);
        }

        void align_uncompressed_header() {
            if (bitcount_ == 0) {
                out_.push_back(0);
                out_.push_back(0);
            } else {
                const std::uint32_t pad = 16u - (bitcount_ % 16u);
                bitcount_ += pad;
                drain_words();
            }
        }

        void align_frame_word() {
            if (bitcount_ != 0) {
                const std::uint32_t pad = 16u - (bitcount_ % 16u);
                bitcount_ += pad;
                drain_words();
            }
        }

        void write_raw_u32_le(std::uint32_t value) {
            out_.push_back(static_cast<std::uint8_t>(value & 0xFFu));
            out_.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
            out_.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
            out_.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
        }

        void write_raw_bytes(std::span<const std::uint8_t> bytes) {
            out_.insert(out_.end(), bytes.begin(), bytes.end());
        }

        [[nodiscard]] std::size_t bit_length() const noexcept {
            return out_.size() * 8 + bitcount_;
        }

        [[nodiscard]] std::span<const std::uint8_t> data() const noexcept {
            return out_;
        }

        [[nodiscard]] std::vector<std::uint8_t> take() {
            align_frame_word();
            std::vector<std::uint8_t> result = std::move(out_);
            out_.clear();
            bitbuf_ = 0;
            bitcount_ = 0;
            return result;
        }

        void clear() noexcept {
            out_.clear();
            bitbuf_ = 0;
            bitcount_ = 0;
        }

    private:
        void drain_words() {
            while (bitcount_ >= 16) {
                const std::uint16_t word = static_cast<std::uint16_t>(bitbuf_ >> 48);
                out_.push_back(static_cast<std::uint8_t>(word & 0xFFu));
                out_.push_back(static_cast<std::uint8_t>(word >> 8));
                bitbuf_ <<= 16;
                bitcount_ -= 16;
            }
        }

        std::uint64_t bitbuf_ = 0;
        std::uint32_t bitcount_ = 0;
        std::vector<std::uint8_t> out_;
    };

} // namespace xgompress::detail
