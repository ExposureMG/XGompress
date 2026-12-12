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

#include "xgompress/Config.hpp"

#include <bit>

namespace xgompress {

    namespace {

        [[nodiscard]] constexpr bool is_valid_window_size(std::uint32_t window_size) noexcept {
            return std::has_single_bit(window_size) && window_size >= kMinWindowSize &&
                   window_size <= kMaxWindowSize;
        }

        [[nodiscard]] constexpr bool is_valid_frame_size(std::uint32_t frame_size) noexcept {
            return frame_size >= 1 && frame_size <= kMaxFrameSize;
        }

    } // namespace

    Result<ResolvedEncoderConfig> resolve_config(const EncoderConfig& config) noexcept {
        if (!is_valid_window_size(config.window_size) || !is_valid_frame_size(config.frame_size) ||
            config.e8_file_size > 0x7FFFFFFFu) {
            return std::unexpected(Error::InvalidConfig);
        }

        ResolvedEncoderConfig resolved{};
        resolved.window_size = config.window_size;
        resolved.window_bits = static_cast<std::uint32_t>(std::countr_zero(config.window_size));
        resolved.frame_size = config.frame_size;
        resolved.preset = config.preset;
        resolved.e8_file_size = config.e8_file_size;

        switch (config.preset) {
            case Preset::Fast:
                resolved.max_search_depth = 60;
                resolved.nice_match_length = 80;
                resolved.dp_passes = 0;
                resolved.max_block_size = 0x20000;
                resolved.span_frames = true;
                resolved.allow_uncompressed_blocks = true;
                break;
            case Preset::Default:
                resolved.max_search_depth = 24;
                resolved.nice_match_length = 48;
                resolved.dp_passes = 2;
                resolved.max_block_size = 0x40000;
                resolved.span_frames = true;
                resolved.allow_uncompressed_blocks = true;
                break;
            case Preset::High:
                resolved.max_search_depth = 48;
                resolved.nice_match_length = 96;
                resolved.dp_passes = 3;
                resolved.max_block_size = 0x80000;
                resolved.span_frames = true;
                resolved.allow_uncompressed_blocks = true;
                break;
            case Preset::Ultra:
                resolved.max_search_depth = 128;
                resolved.nice_match_length = 257;
                resolved.dp_passes = 5;
                resolved.max_block_size = 0x100000;
                resolved.span_frames = true;
                resolved.allow_uncompressed_blocks = true;
                break;
            default:
                return std::unexpected(Error::InvalidConfig);
        }

        if (config.max_search_depth) {
            if (*config.max_search_depth == 0) {
                return std::unexpected(Error::InvalidConfig);
            }
            resolved.max_search_depth = *config.max_search_depth;
        }

        if (config.nice_match_length) {
            if (*config.nice_match_length < kMinMatchLength ||
                *config.nice_match_length > kMaxMatchLength) {
                return std::unexpected(Error::InvalidConfig);
            }
            resolved.nice_match_length = *config.nice_match_length;
        }

        if (config.dp_passes) {
            if (*config.dp_passes == 0) {
                return std::unexpected(Error::InvalidConfig);
            }
            resolved.dp_passes = *config.dp_passes;
        }

        if (config.max_block_size) {
            if (*config.max_block_size == 0 || *config.max_block_size > kMaxBlockSize) {
                return std::unexpected(Error::InvalidConfig);
            }
            resolved.max_block_size = *config.max_block_size;
        }

        if (config.span_frames) {
            resolved.span_frames = *config.span_frames;
        }

        if (config.allow_uncompressed_blocks) {
            resolved.allow_uncompressed_blocks = *config.allow_uncompressed_blocks;
        }

        return resolved;
    }

    Result<void> validate_config(const DecoderConfig& config) noexcept {
        if (!is_valid_window_size(config.window_size) || !is_valid_frame_size(config.frame_size)) {
            return std::unexpected(Error::InvalidConfig);
        }
        return {};
    }

} // namespace xgompress
