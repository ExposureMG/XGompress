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

#include "xgompress/Config.hpp"
#include "xgompress/Error.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

namespace xgompress {

    class Decoder {
    public:
        Decoder(Decoder&&) noexcept;
        Decoder& operator=(Decoder&&) noexcept;
        Decoder(const Decoder&) = delete;
        Decoder& operator=(const Decoder&) = delete;
        ~Decoder();

        [[nodiscard]] static Result<Decoder> create(const DecoderConfig& config = {});

        [[nodiscard]] const DecoderConfig& config() const noexcept;

        [[nodiscard]] Result<void> reset() noexcept;
        [[nodiscard]] Result<void> set_reference(std::span<const std::uint8_t> reference);

        [[nodiscard]] Result<std::size_t> decode_frame(
            std::span<const std::uint8_t> compressed_frame,
            std::span<std::uint8_t> output_frame);

        [[nodiscard]] Result<std::size_t> decode(
            std::span<const std::uint8_t> compressed,
            std::span<std::uint8_t> output,
            std::span<const std::uint8_t> reference = {});

    private:
        struct Impl;
        explicit Decoder(std::unique_ptr<Impl> impl) noexcept;

        std::unique_ptr<Impl> impl_;
    };

} // namespace xgompress
