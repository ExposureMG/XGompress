#pragma once

#include "xgompress/Error.hpp"

#include <cstdint>
#include <optional>

namespace xgompress {

    inline constexpr std::uint32_t kMinWindowBits = 15;
    inline constexpr std::uint32_t kMaxWindowBits = 21;
    inline constexpr std::uint32_t kMinWindowSize = 1u << kMinWindowBits;
    inline constexpr std::uint32_t kMaxWindowSize = 1u << kMaxWindowBits;
    inline constexpr std::uint32_t kDefaultWindowSize = 0x10000;
    inline constexpr std::uint32_t kDefaultFrameSize = 0x8000;
    inline constexpr std::uint32_t kMaxFrameSize = 0x8000;
    inline constexpr std::uint32_t kMinMatchLength = 2;
    inline constexpr std::uint32_t kMaxMatchLength = 257;
    inline constexpr std::uint32_t kMaxBlockSize = 0xFFFFFF;
    inline constexpr std::uint32_t kDefaultE8FileSize = 12000000;

    enum class Preset : std::uint8_t {
        Fast,
        Default,
        High,
        Ultra,
    };

    struct EncoderConfig {
        std::uint32_t window_size = kDefaultWindowSize;
        std::uint32_t frame_size = kDefaultFrameSize;
        Preset preset = Preset::Default;
        std::uint32_t e8_file_size = 0;

        std::optional<std::uint32_t> max_search_depth{};
        std::optional<std::uint32_t> nice_match_length{};
        std::optional<std::uint32_t> dp_passes{};
        std::optional<std::uint32_t> max_block_size{};
        std::optional<bool> span_frames{};
        std::optional<bool> allow_uncompressed_blocks{};
    };

    struct ResolvedEncoderConfig {
        std::uint32_t window_size = kDefaultWindowSize;
        std::uint32_t window_bits = 16;
        std::uint32_t frame_size = kDefaultFrameSize;
        Preset preset = Preset::Default;
        std::uint32_t e8_file_size = 0;
        std::uint32_t max_search_depth = 24;
        std::uint32_t nice_match_length = 48;
        std::uint32_t dp_passes = 2;
        std::uint32_t max_block_size = 0x40000;
        bool span_frames = true;
        bool allow_uncompressed_blocks = true;
    };

    struct DecoderConfig {
        std::uint32_t window_size = kDefaultWindowSize;
        std::uint32_t frame_size = kDefaultFrameSize;
    };

    [[nodiscard]] Result<ResolvedEncoderConfig> resolve_config(
        const EncoderConfig& config) noexcept;

    [[nodiscard]] Result<void> validate_config(const DecoderConfig& config) noexcept;

} // namespace xgompress
