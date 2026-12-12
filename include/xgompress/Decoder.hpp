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
