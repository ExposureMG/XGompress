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
#include <functional>
#include <memory>
#include <span>
#include <vector>

namespace xgompress {

    struct Frame {
        std::vector<std::uint8_t> data;
        std::uint32_t uncompressed_size = 0;
    };

    using FrameCallback = std::function<void(std::span<const std::uint8_t> compressed_frame,
                                             std::uint32_t uncompressed_size)>;

    class Encoder {
    public:
        Encoder(Encoder&&) noexcept;
        Encoder& operator=(Encoder&&) noexcept;
        Encoder(const Encoder&) = delete;
        Encoder& operator=(const Encoder&) = delete;
        ~Encoder();

        [[nodiscard]] static Result<Encoder> create(const EncoderConfig& config = {});

        [[nodiscard]] const ResolvedEncoderConfig& config() const noexcept;

        [[nodiscard]] Result<void> reset() noexcept;
        [[nodiscard]] Result<void> set_reference(std::span<const std::uint8_t> reference);

        [[nodiscard]] Result<std::vector<Frame>> encode_frames(
            std::span<const std::uint8_t> input,
            std::span<const std::uint8_t> reference = {});

        [[nodiscard]] Result<void> encode_frames(
            std::span<const std::uint8_t> input,
            const FrameCallback& on_frame,
            std::span<const std::uint8_t> reference = {});

        [[nodiscard]] Result<void> add_input(std::span<const std::uint8_t> input,
                                             const FrameCallback& on_frame);
        [[nodiscard]] Result<void> finish(const FrameCallback& on_frame);

    private:
        struct Impl;
        explicit Encoder(std::unique_ptr<Impl> impl) noexcept;

        std::unique_ptr<Impl> impl_;
    };

} // namespace xgompress
