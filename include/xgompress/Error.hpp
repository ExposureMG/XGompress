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
