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

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

namespace {

    using namespace xgompress;

    std::vector<std::uint8_t> make_prng_bytes(std::size_t size, std::uint64_t seed) {
        std::vector<std::uint8_t> out(size);
        std::uint64_t state = seed;
        for (std::size_t i = 0; i < size; ++i) {
            state ^= state >> 12;
            state ^= state << 25;
            state ^= state >> 27;
            out[i] = static_cast<std::uint8_t>((state * 0x2545F4914F6CDD1DULL) >> 56);
        }
        return out;
    }

    std::vector<std::uint8_t> make_structured_bytes(std::size_t size, std::uint32_t seed) {
        std::vector<std::uint8_t> out(size);
        std::uint32_t s = seed;
        for (std::size_t i = 0; i < size; ++i) {
            if ((i & 0x3FFu) < 0x180u) {
                out[i] = static_cast<std::uint8_t>((i * 7u + seed) & 0xFFu);
            } else if ((i & 0x3Fu) == 0u) {
                out[i] = 0xE8u;
            } else {
                s = s * 1664525u + 1013904223u;
                out[i] = static_cast<std::uint8_t>((s >> 24) & 0x1Fu);
            }
        }
        return out;
    }

    std::vector<std::uint8_t> flatten_frames(const std::vector<Frame>& frames) {
        std::vector<std::uint8_t> out;
        for (const auto& f : frames) {
            out.insert(out.end(), f.data.begin(), f.data.end());
        }
        return out;
    }

    TEST(HardeningTest, DecoderHandlesRandomFuzzInputsSafely) {
        DecoderConfig dcfg{};
        dcfg.window_size = 0x10000u;
        dcfg.frame_size = kDefaultFrameSize;

        auto dec_res = Decoder::create(dcfg);
        ASSERT_TRUE(dec_res.has_value());
        auto& dec = *dec_res;

        std::vector<std::uint8_t> out(kDefaultFrameSize);
        for (std::size_t iter = 0; iter < 250u; ++iter) {
            const std::size_t len = (iter * 37u) % 1024u;
            const auto junk = make_prng_bytes(len, 0xA5A50000ULL + iter);
            const auto dec_frame = dec.decode_frame(junk, out);
            if (dec_frame.has_value()) {
                EXPECT_LE(*dec_frame, out.size());
            }
            ASSERT_TRUE(dec.reset().has_value());

            const auto dec_all = dec.decode(junk, out);
            if (dec_all.has_value()) {
                EXPECT_LE(*dec_all, out.size());
            }
            ASSERT_TRUE(dec.reset().has_value());
        }
    }

    TEST(HardeningTest, DecoderRejectsTruncatedAndBitFlippedStreamsSafely) {
        const auto input = make_structured_bytes(4096u, 0x12345u);
        EncoderConfig ecfg{};
        ecfg.window_size = 0x8000u;
        ecfg.preset = Preset::Default;
        auto enc_res = Encoder::create(ecfg);
        ASSERT_TRUE(enc_res.has_value());

        const auto frames_res = enc_res->encode_frames(input);
        ASSERT_TRUE(frames_res.has_value());
        ASSERT_EQ(frames_res->size(), 1u);
        const auto& frame_bytes = (*frames_res)[0].data;
        ASSERT_GT(frame_bytes.size(), 8u);

        DecoderConfig dcfg{};
        dcfg.window_size = 0x8000u;
        auto dec_res = Decoder::create(dcfg);
        ASSERT_TRUE(dec_res.has_value());
        auto& dec = *dec_res;

        std::vector<std::uint8_t> out(input.size());
        for (std::size_t trunc_len = 0; trunc_len < frame_bytes.size(); ++trunc_len) {
            ASSERT_TRUE(dec.reset().has_value());
            const std::span<const std::uint8_t> slice(frame_bytes.data(), trunc_len);
            const auto r = dec.decode_frame(slice, out);
            if (r.has_value()) {
                EXPECT_LE(*r, out.size());
            }
        }

        std::vector<std::uint8_t> mutated = frame_bytes;
        for (std::size_t byte_idx = 0; byte_idx < mutated.size(); ++byte_idx) {
            for (std::uint32_t bit = 0; bit < 8u; bit += 3u) {
                mutated[byte_idx] ^= static_cast<std::uint8_t>(1u << bit);
                ASSERT_TRUE(dec.reset().has_value());
                const auto r = dec.decode_frame(mutated, out);
                if (r.has_value()) {
                    EXPECT_LE(*r, out.size());
                }
                mutated[byte_idx] = frame_bytes[byte_idx];
            }
        }
    }

    TEST(HardeningTest, BoundaryBuffersAndZeroSizedStreamingChunks) {
        const auto input = make_structured_bytes(40000u, 0xBEEFu);
        EncoderConfig ecfg{};
        ecfg.window_size = 0x10000u;
        ecfg.preset = Preset::Default;

        auto enc_res = Encoder::create(ecfg);
        ASSERT_TRUE(enc_res.has_value());
        auto& enc = *enc_res;

        std::vector<Frame> streamed_frames;
        const FrameCallback collect = [&](std::span<const std::uint8_t> data,
                                          std::uint32_t uncompressed_size) {
            streamed_frames.push_back(
                Frame{std::vector<std::uint8_t>(data.begin(), data.end()), uncompressed_size});
        };

        ASSERT_TRUE(enc.add_input({}, collect).has_value());
        std::size_t pos = 0;
        const std::array<std::size_t, 5> step_sizes{0u, 1u, 17u, 1024u, 7777u};
        std::size_t step_idx = 0;
        while (pos < input.size()) {
            const std::size_t chunk_len =
                std::min(step_sizes[step_idx % step_sizes.size()], input.size() - pos);
            ASSERT_TRUE(
                enc.add_input(std::span<const std::uint8_t>(input.data() + pos, chunk_len), collect)
                    .has_value());
            pos += chunk_len;
            ++step_idx;
        }
        ASSERT_TRUE(enc.add_input({}, collect).has_value());
        ASSERT_TRUE(enc.finish(collect).has_value());

        const auto compressed = flatten_frames(streamed_frames);

        DecoderConfig dcfg{};
        dcfg.window_size = ecfg.window_size;
        auto dec_res = Decoder::create(dcfg);
        ASSERT_TRUE(dec_res.has_value());
        auto& dec = *dec_res;

        std::vector<std::uint8_t> too_small(input.size() - 1u);
        const auto small_res = dec.decode(compressed, too_small);
        EXPECT_FALSE(small_res.has_value());
        EXPECT_EQ(small_res.error(), Error::CorruptStream);

        ASSERT_TRUE(dec.reset().has_value());
        std::vector<std::uint8_t> non_empty_out(16u);
        const auto truncated_empty = dec.decode({}, non_empty_out);
        EXPECT_FALSE(truncated_empty.has_value());
        EXPECT_EQ(truncated_empty.error(), Error::CorruptStream);

        ASSERT_TRUE(dec.reset().has_value());
        const auto zero_res = dec.decode({}, {});
        ASSERT_TRUE(zero_res.has_value());
        EXPECT_EQ(*zero_res, 0u);

        ASSERT_TRUE(dec.reset().has_value());
        std::vector<std::uint8_t> ref_and_out = make_prng_bytes(input.size(), 0x7777ULL);
        const auto overlap_res = dec.decode(compressed, ref_and_out, ref_and_out);
        ASSERT_TRUE(overlap_res.has_value());
        EXPECT_EQ(*overlap_res, input.size());
        EXPECT_EQ(ref_and_out, input);
    }

    TEST(HardeningTest, ExtremePatternsRoundtripAcrossPresets) {
        const std::vector<std::vector<std::uint8_t>> patterns{
            {0x42u},
            {0xAAu, 0x55u},
            std::vector<std::uint8_t>(256u * 1024u, 0x00u),
            []() {
                std::vector<std::uint8_t> alt(256u * 1024u);
                for (std::size_t i = 0; i < alt.size(); ++i) {
                    alt[i] = static_cast<std::uint8_t>((i % 3u) * 85u);
                }
                return alt;
            }(),
            make_prng_bytes(128u * 1024u, 0x9988776655443322ULL),
        };

        const std::array<Preset, 4> presets{
            Preset::Fast,
            Preset::Default,
            Preset::High,
            Preset::Ultra,
        };

        for (Preset preset : presets) {
            EncoderConfig ecfg{};
            ecfg.window_size = 0x10000u;
            ecfg.preset = preset;
            ecfg.e8_file_size = kDefaultE8FileSize;

            auto enc_res = Encoder::create(ecfg);
            ASSERT_TRUE(enc_res.has_value());
            DecoderConfig dcfg{};
            dcfg.window_size = ecfg.window_size;
            auto dec_res = Decoder::create(dcfg);
            ASSERT_TRUE(dec_res.has_value());

            for (const auto& pat : patterns) {
                ASSERT_TRUE(enc_res->reset().has_value());
                ASSERT_TRUE(dec_res->reset().has_value());

                const auto frames = enc_res->encode_frames(pat);
                ASSERT_TRUE(frames.has_value());
                const auto compressed = flatten_frames(*frames);

                std::vector<std::uint8_t> decoded(pat.size());
                const auto dec_sz = dec_res->decode(compressed, decoded);
                ASSERT_TRUE(dec_sz.has_value());
                EXPECT_EQ(*dec_sz, pat.size());
                EXPECT_EQ(decoded, pat);
            }
        }
    }

    TEST(HardeningTest, EightXWindowWraparoundStreamingMatchesWholeBufferAndRoundtrips) {
        constexpr std::size_t kWin = kMinWindowSize;
        constexpr std::size_t kSize = kWin * 8u + 1337u;
        const auto input = make_structured_bytes(kSize, 0xCAFEBABEu);

        EncoderConfig ecfg{};
        ecfg.window_size = kWin;
        ecfg.preset = Preset::Default;
        ecfg.e8_file_size = kDefaultE8FileSize;

        auto enc_res = Encoder::create(ecfg);
        ASSERT_TRUE(enc_res.has_value());
        const auto whole_frames = enc_res->encode_frames(input);
        ASSERT_TRUE(whole_frames.has_value());

        ASSERT_TRUE(enc_res->reset().has_value());
        std::vector<Frame> stream_frames;
        const FrameCallback sink = [&](std::span<const std::uint8_t> data,
                                       std::uint32_t uncompressed_size) {
            stream_frames.push_back(
                Frame{std::vector<std::uint8_t>(data.begin(), data.end()), uncompressed_size});
        };
        for (std::size_t off = 0; off < input.size(); off += 11111u) {
            const std::size_t n = std::min<std::size_t>(11111u, input.size() - off);
            ASSERT_TRUE(
                enc_res->add_input(std::span<const std::uint8_t>(input.data() + off, n), sink)
                    .has_value());
        }
        ASSERT_TRUE(enc_res->finish(sink).has_value());
        ASSERT_EQ(stream_frames.size(), whole_frames->size());

        DecoderConfig dcfg{};
        dcfg.window_size = kWin;
        auto dec_res = Decoder::create(dcfg);
        ASSERT_TRUE(dec_res.has_value());

        const std::array<const std::vector<Frame>*, 2> sources{
            &(*whole_frames),
            &stream_frames,
        };
        for (const auto* frames_ptr : sources) {
            ASSERT_TRUE(dec_res->reset().has_value());
            const auto compressed = flatten_frames(*frames_ptr);
            std::vector<std::uint8_t> decoded(input.size());
            const auto dec_sz = dec_res->decode(compressed, decoded);
            ASSERT_TRUE(dec_sz.has_value());
            EXPECT_EQ(*dec_sz, input.size());
            EXPECT_EQ(decoded, input);
        }
    }

    TEST(HardeningTest, CustomFrameSizesIncludingOddRoundtrip) {
        const auto input = make_structured_bytes(90000u, 0x556677u);
        const std::array<std::uint32_t, 3> frame_sizes{4096u, 32767u, 32768u};

        for (std::uint32_t fs : frame_sizes) {
            EncoderConfig ecfg{};
            ecfg.window_size = 0x10000u;
            ecfg.frame_size = fs;
            ecfg.preset = Preset::Default;
            ecfg.e8_file_size = kDefaultE8FileSize;

            auto enc_res = Encoder::create(ecfg);
            ASSERT_TRUE(enc_res.has_value());
            const auto frames = enc_res->encode_frames(input);
            ASSERT_TRUE(frames.has_value());

            DecoderConfig dcfg{};
            dcfg.window_size = ecfg.window_size;
            dcfg.frame_size = fs;
            auto dec_res = Decoder::create(dcfg);
            ASSERT_TRUE(dec_res.has_value());

            const auto compressed = flatten_frames(*frames);
            std::vector<std::uint8_t> decoded(input.size());
            const auto dec_sz = dec_res->decode(compressed, decoded);
            ASSERT_TRUE(dec_sz.has_value());
            EXPECT_EQ(*dec_sz, input.size());
            EXPECT_EQ(decoded, input);
        }
    }

    TEST(HardeningTest, FortyIterationResetReuseWithAndWithoutDeltaReference) {
        EncoderConfig ecfg{};
        ecfg.window_size = 0x10000u;
        ecfg.preset = Preset::Default;
        ecfg.e8_file_size = 0u;
        auto enc_res = Encoder::create(ecfg);
        ASSERT_TRUE(enc_res.has_value());

        DecoderConfig dcfg{};
        dcfg.window_size = 0x10000u;
        auto dec_res = Decoder::create(dcfg);
        ASSERT_TRUE(dec_res.has_value());

        for (std::size_t iter = 0; iter < 40u; ++iter) {
            const std::size_t size = 128u + (iter * 1319u) % 50000u;
            const auto data = (iter % 2u == 0u)
                                  ? make_structured_bytes(size, static_cast<std::uint32_t>(iter))
                                  : make_prng_bytes(size, 0x1000ULL + iter);
            std::vector<std::uint8_t> ref;
            if ((iter % 3u) == 0u) {
                ref = make_structured_bytes(32768u, static_cast<std::uint32_t>(iter + 99u));
            }

            ASSERT_TRUE(enc_res->reset().has_value());
            ASSERT_TRUE(dec_res->reset().has_value());

            const auto frames = enc_res->encode_frames(data, ref);
            ASSERT_TRUE(frames.has_value());
            const auto compressed = flatten_frames(*frames);

            std::vector<std::uint8_t> decoded(data.size());
            const auto dec_sz = dec_res->decode(compressed, decoded, ref);
            ASSERT_TRUE(dec_sz.has_value());
            EXPECT_EQ(*dec_sz, data.size());
            EXPECT_EQ(decoded, data);
        }
    }

} // namespace
