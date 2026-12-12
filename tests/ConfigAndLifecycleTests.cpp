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

#include "xgompress/Xgompress.hpp"

#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

namespace {

    using namespace xgompress;

    TEST(ErrorTest, ToStringCoversAllValues) {
        EXPECT_EQ(to_string(Error::InvalidConfig), "invalid config");
        EXPECT_EQ(to_string(Error::InvalidState), "invalid state");
        EXPECT_EQ(to_string(Error::InvalidInput), "invalid input");
        EXPECT_EQ(to_string(Error::CorruptStream), "corrupt stream");
        EXPECT_EQ(to_string(Error::OutputBufferTooSmall), "output buffer too small");
    }

    TEST(ConfigTest, ResolveAllValidWindowSizes) {
        for (std::uint32_t bits = kMinWindowBits; bits <= kMaxWindowBits; ++bits) {
            EncoderConfig cfg{};
            cfg.window_size = 1u << bits;
            const auto resolved = resolve_config(cfg);
            ASSERT_TRUE(resolved.has_value());
            EXPECT_EQ(resolved->window_size, cfg.window_size);
            EXPECT_EQ(resolved->window_bits, bits);
            EXPECT_EQ(resolved->frame_size, kDefaultFrameSize);
            EXPECT_EQ(resolved->e8_file_size, 0u);
        }
    }

    TEST(ConfigTest, ResolveAllPresetsAndOverrides) {
        {
            EncoderConfig cfg{};
            cfg.preset = Preset::Fast;
            const auto resolved = resolve_config(cfg);
            ASSERT_TRUE(resolved.has_value());
            EXPECT_EQ(resolved->dp_passes, 0u);
            EXPECT_EQ(resolved->max_search_depth, 60u);
            EXPECT_EQ(resolved->nice_match_length, 80u);
        }
        {
            EncoderConfig cfg{};
            cfg.preset = Preset::Default;
            const auto resolved = resolve_config(cfg);
            ASSERT_TRUE(resolved.has_value());
            EXPECT_EQ(resolved->dp_passes, 2u);
            EXPECT_EQ(resolved->max_search_depth, 24u);
            EXPECT_EQ(resolved->nice_match_length, 48u);
        }
        {
            EncoderConfig cfg{};
            cfg.preset = Preset::High;
            const auto resolved = resolve_config(cfg);
            ASSERT_TRUE(resolved.has_value());
            EXPECT_EQ(resolved->dp_passes, 3u);
            EXPECT_EQ(resolved->max_search_depth, 48u);
            EXPECT_EQ(resolved->nice_match_length, 96u);
        }
        {
            EncoderConfig cfg{};
            cfg.preset = Preset::Ultra;
            cfg.e8_file_size = kDefaultE8FileSize;
            cfg.max_search_depth = 200;
            cfg.nice_match_length = 200;
            cfg.dp_passes = 6;
            cfg.max_block_size = 0x200000;
            cfg.span_frames = false;
            cfg.allow_uncompressed_blocks = false;

            const auto resolved = resolve_config(cfg);
            ASSERT_TRUE(resolved.has_value());
            EXPECT_EQ(resolved->e8_file_size, kDefaultE8FileSize);
            EXPECT_EQ(resolved->max_search_depth, 200u);
            EXPECT_EQ(resolved->nice_match_length, 200u);
            EXPECT_EQ(resolved->dp_passes, 6u);
            EXPECT_EQ(resolved->max_block_size, 0x200000u);
            EXPECT_FALSE(resolved->span_frames);
            EXPECT_FALSE(resolved->allow_uncompressed_blocks);
        }
    }

    TEST(ConfigTest, RejectInvalidEncoderConfigs) {
        auto expect_invalid = [](const EncoderConfig& cfg) {
            const auto resolved = resolve_config(cfg);
            ASSERT_FALSE(resolved.has_value());
            EXPECT_EQ(resolved.error(), Error::InvalidConfig);
        };

        {
            EncoderConfig cfg{};
            cfg.window_size = 0x18000;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.window_size = 0x4000;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.window_size = 0x400000;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.frame_size = 0;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.frame_size = kMaxFrameSize + 1;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.e8_file_size = 0x80000000u;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.max_search_depth = 0;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.nice_match_length = kMinMatchLength - 1;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.nice_match_length = kMaxMatchLength + 1;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.dp_passes = 0;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.max_block_size = 0;
            expect_invalid(cfg);
        }
        {
            EncoderConfig cfg{};
            cfg.max_block_size = kMaxBlockSize + 1;
            expect_invalid(cfg);
        }
    }

    TEST(ConfigTest, ValidateDecoderConfig) {
        EXPECT_TRUE(validate_config(DecoderConfig{}).has_value());
        EXPECT_TRUE(validate_config(DecoderConfig{kMinWindowSize, 1}).has_value());
        EXPECT_TRUE(validate_config(DecoderConfig{kMaxWindowSize, kMaxFrameSize}).has_value());

        EXPECT_EQ(validate_config(DecoderConfig{0x12000, kDefaultFrameSize}).error(),
                  Error::InvalidConfig);
        EXPECT_EQ(validate_config(DecoderConfig{kMinWindowSize - 1, kDefaultFrameSize}).error(),
                  Error::InvalidConfig);
        EXPECT_EQ(validate_config(DecoderConfig{kMaxWindowSize * 2, kDefaultFrameSize}).error(),
                  Error::InvalidConfig);
        EXPECT_EQ(validate_config(DecoderConfig{kDefaultWindowSize, 0}).error(),
                  Error::InvalidConfig);
        EXPECT_EQ(validate_config(DecoderConfig{kDefaultWindowSize, kMaxFrameSize + 1}).error(),
                  Error::InvalidConfig);
    }

    TEST(EncoderLifecycleTest, CreateMoveResetReferenceAndStubs) {
        auto invalid = Encoder::create(EncoderConfig{.window_size = 12345});
        ASSERT_FALSE(invalid.has_value());
        EXPECT_EQ(invalid.error(), Error::InvalidConfig);

        auto created = Encoder::create(EncoderConfig{.window_size = kMinWindowSize});
        ASSERT_TRUE(created.has_value());
        Encoder encoder = std::move(*created);
        EXPECT_EQ(encoder.config().window_size, kMinWindowSize);

        std::vector<std::uint8_t> valid_ref(kMinWindowSize, 0xAA);
        EXPECT_TRUE(encoder.set_reference(valid_ref).has_value());

        std::vector<std::uint8_t> oversize_ref(kMinWindowSize + 1, 0xBB);
        EXPECT_EQ(encoder.set_reference(oversize_ref).error(), Error::InvalidInput);

        EXPECT_TRUE(encoder.reset().has_value());

        std::array<std::uint8_t, 16> sample{};
        EXPECT_TRUE(encoder.encode_frames(sample).has_value());
        EXPECT_EQ(encoder.encode_frames(sample, oversize_ref).error(), Error::InvalidInput);

        FrameCallback noop = [](std::span<const std::uint8_t>, std::uint32_t) {};
        EXPECT_EQ(encoder.encode_frames(sample, FrameCallback{}).error(), Error::InvalidInput);
        EXPECT_TRUE(encoder.encode_frames(sample, noop).has_value());
        EXPECT_EQ(encoder.add_input(sample, FrameCallback{}).error(), Error::InvalidInput);
        EXPECT_TRUE(encoder.add_input(sample, noop).has_value());
        EXPECT_EQ(encoder.set_reference(valid_ref).error(), Error::InvalidState);
        EXPECT_EQ(encoder.finish(FrameCallback{}).error(), Error::InvalidInput);
        EXPECT_TRUE(encoder.finish(noop).has_value());
        EXPECT_EQ(encoder.add_input(sample, noop).error(), Error::InvalidState);
        EXPECT_EQ(encoder.finish(noop).error(), Error::InvalidState);

        Encoder moved = std::move(encoder);
        EXPECT_EQ(moved.config().window_size, kMinWindowSize);
        EXPECT_EQ(encoder.reset().error(), Error::InvalidState);
    }

    TEST(DecoderLifecycleTest, CreateMoveResetReferenceAndStubs) {
        auto invalid = Decoder::create(DecoderConfig{.window_size = 0});
        ASSERT_FALSE(invalid.has_value());
        EXPECT_EQ(invalid.error(), Error::InvalidConfig);

        auto created = Decoder::create(DecoderConfig{.window_size = kMinWindowSize});
        ASSERT_TRUE(created.has_value());
        Decoder decoder = std::move(*created);
        EXPECT_EQ(decoder.config().window_size, kMinWindowSize);

        std::vector<std::uint8_t> valid_ref(kMinWindowSize, 0x55);
        EXPECT_TRUE(decoder.set_reference(valid_ref).has_value());
        EXPECT_TRUE(decoder.set_reference({}).has_value());

        std::vector<std::uint8_t> oversize_ref(kMinWindowSize + 1, 0x66);
        EXPECT_EQ(decoder.set_reference(oversize_ref).error(), Error::InvalidInput);

        EXPECT_TRUE(decoder.reset().has_value());

        std::array<std::uint8_t, 16> in{};
        std::array<std::uint8_t, 16> out{};
        EXPECT_EQ(decoder.decode_frame(in, out).error(), Error::CorruptStream);
        EXPECT_EQ(decoder.decode(in, out).error(), Error::CorruptStream);
        EXPECT_EQ(decoder.decode(in, {}).value(), 0u);
        EXPECT_EQ(decoder.decode(in, out, oversize_ref).error(), Error::InvalidInput);

        Decoder moved = std::move(decoder);
        EXPECT_EQ(moved.config().window_size, kMinWindowSize);
        EXPECT_EQ(decoder.reset().error(), Error::InvalidState);
    }

} // namespace
