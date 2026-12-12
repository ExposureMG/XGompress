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

#include <cstdint>
#include <expected>
#include <string_view>

namespace xgompress {

    enum class Error : std::uint8_t {
        InvalidConfig,
        InvalidState,
        InvalidInput,
        CorruptStream,
        OutputBufferTooSmall,
    };

    [[nodiscard]] constexpr std::string_view to_string(Error error) noexcept {
        switch (error) {
            case Error::InvalidConfig:
                return "invalid config";
            case Error::InvalidState:
                return "invalid state";
            case Error::InvalidInput:
                return "invalid input";
            case Error::CorruptStream:
                return "corrupt stream";
            case Error::OutputBufferTooSmall:
                return "output buffer too small";
        }
        return "unknown error";
    }

    template <class T = void> using Result = std::expected<T, Error>;

} // namespace xgompress
