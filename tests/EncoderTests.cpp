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

#include "BtMatchFinder.hpp"
#include "xgompress/Xgompress.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <span>
#include <vector>

namespace {

    using namespace xgompress;

    [[nodiscard]] std::uint16_t read_be16(const std::uint8_t* p) noexcept {
        return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
    }

    [[nodiscard]] std::uint32_t read_be32(const std::uint8_t* p) noexcept {
        return (static_cast<std::uint32_t>(p[0]) << 24) |
               (static_cast<std::uint32_t>(p[1]) << 16) |
               (static_cast<std::uint32_t>(p[2]) << 8) | static_cast<std::uint32_t>(p[3]);
    }

    [[nodiscard]] std::uint64_t fnv1a_64(std::span<const std::uint8_t> data) noexcept {
        std::uint64_t h = 14695981039346656037ull;
        for (const std::uint8_t b : data) {
            h ^= b;
            h *= 1099511628211ull;
        }
        return h;
    }

    [[nodiscard]] std::vector<std::uint8_t> read_file_bytes(const std::filesystem::path& path) {
        std::ifstream f(path, std::ios::binary | std::ios::ate);
        if (!f) {
            return {};
        }
        const auto sz = f.tellg();
        if (sz <= 0) {
            return {};
        }
        std::vector<std::uint8_t> buf(static_cast<std::size_t>(sz));
        f.seekg(0);
        f.read(reinterpret_cast<char*>(buf.data()), sz);
        return buf;
    }

    [[nodiscard]] std::vector<std::uint8_t> make_pattern(std::size_t len) {
        static constexpr std::array<char, 50> kPhrase = {
            "the quick brown fox jumps over the lazy dog \xe8\x10\x00\x00\x00"};
        std::vector<std::uint8_t> out(len);
        for (std::size_t i = 0; i < len; ++i) {
            out[i] = static_cast<std::uint8_t>(kPhrase[i % (kPhrase.size() - 1u)]);
        }
        return out;
    }

    [[nodiscard]] std::vector<std::uint8_t> make_prng(std::size_t len, std::uint32_t seed) {
        std::vector<std::uint8_t> out(len);
        std::uint32_t rng = seed;
        for (std::size_t i = 0; i < len; ++i) {
            rng = rng * 1664525u + 1013904223u;
            out[i] = static_cast<std::uint8_t>(rng >> 24);
        }
        return out;
    }

    void verify_frames_roundtrip(const EncoderConfig& enc_cfg,
                                 std::span<const std::uint8_t> plain,
                                 std::span<const std::uint8_t> reference,
                                 std::span<const Frame> frames) {
        if (plain.empty()) {
            EXPECT_TRUE(frames.empty());
            return;
        }

        auto dec_framed = Decoder::create(
            DecoderConfig{.window_size = enc_cfg.window_size, .frame_size = enc_cfg.frame_size});
        ASSERT_TRUE(dec_framed.has_value());
        if (!reference.empty()) {
            ASSERT_TRUE(dec_framed->set_reference(reference).has_value());
        }

        std::vector<std::uint8_t> out_framed(plain.size(), 0);
        std::vector<std::uint8_t> raw_stream;
        std::size_t out_off = 0;
        for (const Frame& f : frames) {
            ASSERT_GT(f.uncompressed_size, 0u);
            ASSERT_LE(f.uncompressed_size, enc_cfg.frame_size);
            ASSERT_LE(out_off + f.uncompressed_size, plain.size());

            const auto res = dec_framed->decode_frame(
                f.data, std::span<std::uint8_t>(out_framed.data() + out_off, f.uncompressed_size));
            ASSERT_TRUE(res.has_value()) << to_string(res.error());
            EXPECT_EQ(*res, f.uncompressed_size);

            out_off += f.uncompressed_size;
            raw_stream.insert(raw_stream.end(), f.data.begin(), f.data.end());
        }
        EXPECT_EQ(out_off, plain.size());
        EXPECT_EQ(std::memcmp(out_framed.data(), plain.data(), plain.size()), 0);

        auto dec_raw = Decoder::create(
            DecoderConfig{.window_size = enc_cfg.window_size, .frame_size = enc_cfg.frame_size});
        ASSERT_TRUE(dec_raw.has_value());
        std::vector<std::uint8_t> out_raw(plain.size(), 0);
        const auto raw_res = dec_raw->decode(raw_stream, out_raw, reference);
        ASSERT_TRUE(raw_res.has_value()) << to_string(raw_res.error());
        EXPECT_EQ(*raw_res, plain.size());
        EXPECT_EQ(std::memcmp(out_raw.data(), plain.data(), plain.size()), 0);
    }

    TEST(EncoderTest, EdgeSizesWholeBufferAndStreamingRoundTrip) {
        constexpr std::array<std::size_t, 13> kSizes = {
            0, 1, 2, 3, 4, 5, 16, 100, 32767, 32768, 32769, 65536, 100000,
        };

        const EncoderConfig cfg{
            .window_size = 0x20000,
            .frame_size = 0x8000,
            .preset = Preset::Fast,
            .e8_file_size = kDefaultE8FileSize,
        };
        auto enc = Encoder::create(cfg);
        ASSERT_TRUE(enc.has_value());

        for (const std::size_t sz : kSizes) {
            const std::vector<std::uint8_t> plain = make_pattern(sz);

            const auto frames = enc->encode_frames(plain);
            ASSERT_TRUE(frames.has_value()) << "sz=" << sz;
            verify_frames_roundtrip(cfg, plain, {}, *frames);

            ASSERT_TRUE(enc->reset().has_value());
            std::vector<Frame> stream_frames;
            FrameCallback cb = [&stream_frames](std::span<const std::uint8_t> data,
                                                std::uint32_t uncomp_sz) {
                Frame f;
                f.data.assign(data.begin(), data.end());
                f.uncompressed_size = uncomp_sz;
                stream_frames.push_back(std::move(f));
            };
            std::size_t off = 0;
            std::size_t step = 7;
            while (off < plain.size()) {
                const std::size_t take = std::min(step, plain.size() - off);
                ASSERT_TRUE(
                    enc->add_input(std::span<const std::uint8_t>(plain.data() + off, take), cb)
                        .has_value());
                off += take;
                step = (step == 7u) ? 1000u : 7u;
            }
            ASSERT_TRUE(enc->finish(cb).has_value());
            verify_frames_roundtrip(cfg, plain, {}, stream_frames);
        }
    }

    TEST(EncoderTest, AllWindowSizesAndPresetsRoundTrip) {
        const std::vector<std::uint8_t> plain = make_pattern(80000);
        for (std::uint32_t bits = kMinWindowBits; bits <= kMaxWindowBits; ++bits) {
            const EncoderConfig cfg{
                .window_size = 1u << bits,
                .frame_size = 0x8000,
                .preset = Preset::Fast,
                .e8_file_size = 0,
            };
            auto enc = Encoder::create(cfg);
            ASSERT_TRUE(enc.has_value());
            const auto frames = enc->encode_frames(plain);
            ASSERT_TRUE(frames.has_value());
            verify_frames_roundtrip(cfg, plain, {}, *frames);
        }

        for (const Preset p : {Preset::Fast, Preset::Default, Preset::High, Preset::Ultra}) {
            const EncoderConfig cfg{
                .window_size = 0x10000,
                .frame_size = 0x8000,
                .preset = p,
                .e8_file_size = 0,
            };
            auto enc = Encoder::create(cfg);
            ASSERT_TRUE(enc.has_value());
            const auto frames = enc->encode_frames(plain);
            ASSERT_TRUE(frames.has_value());
            verify_frames_roundtrip(cfg, plain, {}, *frames);
        }
    }

    TEST(EncoderTest, IncompressibleDataUsesUncompressedFallbackAndBoundedGrowth) {
        const std::vector<std::uint8_t> rnd = make_prng(102400, 0x12345678u);

        {
            const EncoderConfig cfg{
                .window_size = 0x20000,
                .frame_size = 0x8000,
                .preset = Preset::Default,
                .e8_file_size = kDefaultE8FileSize,
                .allow_uncompressed_blocks = true,
            };
            auto enc = Encoder::create(cfg);
            ASSERT_TRUE(enc.has_value());
            const auto frames = enc->encode_frames(rnd);
            ASSERT_TRUE(frames.has_value());

            std::size_t total_comp = 0;
            for (const Frame& f : *frames) {
                total_comp += f.data.size();
            }
            EXPECT_LT(total_comp, rnd.size() + 64u);
            verify_frames_roundtrip(cfg, rnd, {}, *frames);
        }

        {
            const EncoderConfig cfg{
                .window_size = 0x20000,
                .frame_size = 0x8000,
                .preset = Preset::Default,
                .e8_file_size = kDefaultE8FileSize,
                .allow_uncompressed_blocks = false,
            };
            auto enc = Encoder::create(cfg);
            ASSERT_TRUE(enc.has_value());
            const auto frames = enc->encode_frames(rnd);
            ASSERT_TRUE(frames.has_value());
            verify_frames_roundtrip(cfg, rnd, {}, *frames);
        }
    }

    TEST(EncoderTest, SpanFramesReducesHeaderOverheadAcrossFrames) {
        const std::vector<std::uint8_t> plain = make_pattern(160000);

        auto measure_total = [&](bool span_frames) -> std::size_t {
            const EncoderConfig cfg{
                .window_size = 0x20000,
                .frame_size = 0x8000,
                .preset = Preset::Default,
                .e8_file_size = 0,
                .span_frames = span_frames,
            };
            auto enc = Encoder::create(cfg);
            EXPECT_TRUE(enc.has_value());
            const auto frames = enc->encode_frames(plain);
            EXPECT_TRUE(frames.has_value());
            verify_frames_roundtrip(cfg, plain, {}, *frames);

            std::size_t total = 0;
            for (const Frame& f : *frames) {
                total += f.data.size();
            }
            return total;
        };

        const std::size_t spanned_size = measure_total(true);
        const std::size_t unspanned_size = measure_total(false);
        EXPECT_LT(spanned_size, unspanned_size);
    }

    TEST(EncoderTest, MixedCompressibleAndIncompressibleFramesRoundTrip) {
        std::vector<std::uint8_t> mixed;
        const auto comp1 = make_pattern(0x8000);
        const auto rnd = make_prng(0x8000, 0xCAFEBABEu);
        const auto comp2 = make_pattern(0x8000);
        mixed.insert(mixed.end(), comp1.begin(), comp1.end());
        mixed.insert(mixed.end(), rnd.begin(), rnd.end());
        mixed.insert(mixed.end(), comp2.begin(), comp2.end());

        const EncoderConfig cfg{
            .window_size = 0x20000,
            .frame_size = 0x8000,
            .preset = Preset::Default,
            .e8_file_size = kDefaultE8FileSize,
        };
        auto enc = Encoder::create(cfg);
        ASSERT_TRUE(enc.has_value());
        const auto frames = enc->encode_frames(mixed);
        ASSERT_TRUE(frames.has_value());
        verify_frames_roundtrip(cfg, mixed, {}, *frames);
    }

    TEST(EncoderTest, LzxDeltaReferenceWholeBufferAndStreaming) {
        const std::vector<std::uint8_t> dict = make_pattern(0x8000);
        std::vector<std::uint8_t> patched = dict;
        std::memcpy(patched.data() + 0x1234, "PATCHED!", 8);

        const EncoderConfig cfg{
            .window_size = 0x8000,
            .frame_size = 0x8000,
            .preset = Preset::Default,
            .e8_file_size = 0,
        };
        auto enc = Encoder::create(cfg);
        ASSERT_TRUE(enc.has_value());

        const auto frames = enc->encode_frames(patched, dict);
        ASSERT_TRUE(frames.has_value());
        ASSERT_EQ(frames->size(), 1u);
        EXPECT_LT(frames->front().data.size(), 256u);
        verify_frames_roundtrip(cfg, patched, dict, *frames);

        const std::vector<std::uint8_t> half_dict(dict.begin(), dict.begin() + 0x4000);
        std::vector<std::uint8_t> multi = make_pattern(0x20000);
        std::memcpy(multi.data() + 0x100, "STREAM_DELTA_TEST", 17);

        ASSERT_TRUE(enc->reset().has_value());
        ASSERT_TRUE(enc->set_reference(half_dict).has_value());
        std::vector<Frame> stream_frames;
        FrameCallback cb = [&stream_frames](std::span<const std::uint8_t> data,
                                            std::uint32_t uncomp_sz) {
            Frame f;
            f.data.assign(data.begin(), data.end());
            f.uncompressed_size = uncomp_sz;
            stream_frames.push_back(std::move(f));
        };
        ASSERT_TRUE(enc->add_input(multi, cb).has_value());
        ASSERT_TRUE(enc->finish(cb).has_value());
        verify_frames_roundtrip(cfg, multi, half_dict, stream_frames);
    }

    TEST(EncoderRetailTest, RoundTripCe1888) {
        const std::filesystem::path ce_path =
            std::filesystem::path(XGOMPRESS_DEFAULT_JTAG_DIR) / "ce_1888.bin";
        const std::vector<std::uint8_t> ce = read_file_bytes(ce_path);
        if (ce.size() < 0x34) {
            GTEST_SKIP() << "Retail ce_1888.bin not found at " << ce_path;
        }

        const std::uint32_t uncomp_size = read_be32(ce.data() + 0x28);
        std::vector<std::uint8_t> raw_ce;
        for (std::size_t pos = 0x30; pos + 4 <= ce.size();) {
            const std::uint16_t csz = read_be16(ce.data() + pos);
            if (csz == 0) {
                break;
            }
            ASSERT_LE(pos + 4 + csz, ce.size());
            raw_ce.insert(raw_ce.end(), ce.data() + pos + 4, ce.data() + pos + 4 + csz);
            pos += 4 + csz;
        }

        auto dec = Decoder::create(DecoderConfig{.window_size = 0x20000, .frame_size = 0x8000});
        ASSERT_TRUE(dec.has_value());
        std::vector<std::uint8_t> kernel(uncomp_size, 0);
        ASSERT_TRUE(dec->decode(raw_ce, kernel).has_value());
        ASSERT_EQ(fnv1a_64(kernel), 0xb4e7a88245b2a3b6ull);

        auto total_bytes = [](std::span<const Frame> fs) {
            std::size_t sum = 0;
            for (const Frame& f : fs) {
                sum += f.data.size();
            }
            return sum;
        };

        std::size_t fast_bytes = 0;
        std::size_t default_bytes = 0;
        std::size_t ultra_bytes = 0;
        for (const Preset p : {Preset::Fast, Preset::Default, Preset::High, Preset::Ultra}) {
            const EncoderConfig cfg{
                .window_size = 0x20000,
                .frame_size = 0x8000,
                .preset = p,
                .e8_file_size = kDefaultE8FileSize,
            };
            auto enc = Encoder::create(cfg);
            ASSERT_TRUE(enc.has_value());
            const auto frames = enc->encode_frames(kernel);
            ASSERT_TRUE(frames.has_value());
            verify_frames_roundtrip(cfg, kernel, {}, *frames);

            const std::size_t sz = total_bytes(*frames);
            if (p == Preset::Fast) {
                fast_bytes = sz;
            } else if (p == Preset::Default) {
                default_bytes = sz;
            } else if (p == Preset::Ultra) {
                ultra_bytes = sz;
            }
        }
        EXPECT_LT(default_bytes, fast_bytes);
        EXPECT_LE(ultra_bytes, default_bytes);
        EXPECT_LT(default_bytes, 350498u);

        {
            const EncoderConfig cfg{
                .window_size = 0x20000,
                .frame_size = 0x8000,
                .preset = Preset::Default,
                .e8_file_size = 0,
            };
            auto enc = Encoder::create(cfg);
            ASSERT_TRUE(enc.has_value());
            const auto frames = enc->encode_frames(kernel);
            ASSERT_TRUE(frames.has_value());
            verify_frames_roundtrip(cfg, kernel, {}, *frames);
        }
    }

    TEST(BtMatchFinderTest, FindsIncreasingMatchesRespectsBoundsAndRebase) {
        std::vector<std::uint8_t> buf;
        const std::string_view a = "ABCDEFGH";
        const std::string_view b = "ABCDEFGH1234";
        const std::string_view c = "ABCDEFGH1234WXYZ";
        buf.insert(buf.end(), a.begin(), a.end());
        buf.insert(buf.end(), b.begin(), b.end());
        buf.insert(buf.end(), c.begin(), c.end());

        detail::BtMatchFinder mf(0x8000);
        detail::MatchCache cache;
        mf.collect_frame_matches(buf.data(), 0, buf.size(), buf.size(), 1u, 1u, 0x8000u - 3u, 257u,
                                 64u, cache);

        const std::size_t probe_off = a.size() + b.size();
        const auto mspan = cache.at(probe_off);
        ASSERT_FALSE(mspan.empty());
        for (std::size_t i = 1; i < mspan.size(); ++i) {
            EXPECT_GT(mspan[i].length, mspan[i - 1].length);
        }
        EXPECT_EQ(mspan.back().length, 12u);
        EXPECT_EQ(mspan.back().dist, 12u);

        mf.rebase(10u);
        mf.reset();
        mf.collect_frame_matches(buf.data(), 0, buf.size(), buf.size(), 1u, 1u, 0x8000u - 3u, 257u,
                                 64u, cache);
        EXPECT_EQ(cache.at(probe_off).back().length, 12u);
    }

    TEST(EncoderTest, OptimalPresetsAreDeterministicAndBeatFast) {
        std::vector<std::uint8_t> structured;
        structured.reserve(160000);
        std::uint32_t rng = 0x24681357u;
        for (std::uint32_t rec = 0; rec < 5000u; ++rec) {
            // 32-byte structured records with repeating opcodes, offsets, and varying fields
            rng = rng * 1664525u + 1013904223u;
            const std::uint32_t tag = (rec % 17u) * 0x04010080u;
            const std::uint32_t val = ((rec / 17u) & 0x3Fu) * 0x00020101u;
            const std::array<std::uint32_t, 8> words = {
                0x48000001u | (rec & 0xFFu),
                0x7C0802A6u,
                tag,
                val,
                (rec % 5u == 0u) ? (rng & 0x00FFFFFFu) : 0x38600000u,
                0x4E800020u,
                tag ^ 0x00100020u,
                (rec % 13u) * 0x11111111u,
            };
            for (const std::uint32_t w : words) {
                structured.push_back(static_cast<std::uint8_t>(w));
                structured.push_back(static_cast<std::uint8_t>(w >> 8));
                structured.push_back(static_cast<std::uint8_t>(w >> 16));
                structured.push_back(static_cast<std::uint8_t>(w >> 24));
            }
        }

        auto run_preset = [&](Preset p) {
            const EncoderConfig cfg{
                .window_size = 0x20000,
                .frame_size = 0x8000,
                .preset = p,
                .e8_file_size = 0,
            };
            auto enc = Encoder::create(cfg);
            EXPECT_TRUE(enc.has_value());
            auto f1 = enc->encode_frames(structured);
            auto f2 = enc->encode_frames(structured);
            EXPECT_TRUE(f1.has_value());
            EXPECT_TRUE(f2.has_value());
            EXPECT_EQ(f1->size(), f2->size());
            std::size_t total = 0;
            for (std::size_t i = 0; i < f1->size(); ++i) {
                EXPECT_EQ((*f1)[i].data, (*f2)[i].data);
                total += (*f1)[i].data.size();
            }
            verify_frames_roundtrip(cfg, structured, {}, *f1);
            return total;
        };

        const std::size_t fast_sz = run_preset(Preset::Fast);
        const std::size_t default_sz = run_preset(Preset::Default);
        const std::size_t high_sz = run_preset(Preset::High);
        EXPECT_LT(default_sz, fast_sz);
        EXPECT_LT(high_sz, fast_sz);
    }

    TEST(EncoderTest, OptimalStreamingMultiFrameAndReference) {
        const std::vector<std::uint8_t> dict = make_pattern(0x8000);
        std::vector<std::uint8_t> input = make_pattern(0x28000);
        std::memcpy(input.data() + 0x400, "OPT_STREAM_DELTA", 16);

        const EncoderConfig cfg{
            .window_size = 0x8000,
            .frame_size = 0x8000,
            .preset = Preset::Default,
            .e8_file_size = 0,
        };
        auto enc = Encoder::create(cfg);
        ASSERT_TRUE(enc.has_value());
        ASSERT_TRUE(enc->set_reference(dict).has_value());

        std::vector<Frame> frames;
        FrameCallback cb = [&frames](std::span<const std::uint8_t> data, std::uint32_t usz) {
            Frame f;
            f.data.assign(data.begin(), data.end());
            f.uncompressed_size = usz;
            frames.push_back(std::move(f));
        };

        std::size_t off = 0;
        while (off < input.size()) {
            const std::size_t take = std::min<std::size_t>(4096u, input.size() - off);
            ASSERT_TRUE(
                enc->add_input(std::span<const std::uint8_t>(input.data() + off, take), cb)
                    .has_value());
            off += take;
        }
        ASSERT_TRUE(enc->finish(cb).has_value());
        verify_frames_roundtrip(cfg, input, dict, frames);
    }

    TEST(EncoderRetailTest, ReencodeCg4532DeltaRecordsMatchesCe4532) {
        const std::filesystem::path jtag_dir(XGOMPRESS_DEFAULT_JTAG_DIR);
        const std::vector<std::uint8_t> ce1888 = read_file_bytes(jtag_dir / "ce_1888.bin");
        const std::vector<std::uint8_t> cg4532 = read_file_bytes(jtag_dir / "cg_4532.bin");
        const std::vector<std::uint8_t> ce4532 = read_file_bytes(jtag_dir / "ce_4532.bin");
        if (ce1888.size() < 0x34 || cg4532.size() < 0x50 || ce4532.empty()) {
            GTEST_SKIP() << "Retail CG/CE 4532 fixtures not found in " << jtag_dir;
        }

        const std::uint32_t orig_size = read_be32(cg4532.data() + 0x20);
        const std::uint32_t new_size = read_be32(cg4532.data() + 0x38);
        const std::uint32_t cg_total_size = read_be32(cg4532.data() + 0x0C);

        std::vector<std::uint8_t> raw_ce;
        for (std::size_t pos = 0x30; pos + 4 <= ce1888.size();) {
            const std::uint16_t csz = read_be16(ce1888.data() + pos);
            if (csz == 0) {
                break;
            }
            raw_ce.insert(raw_ce.end(), ce1888.data() + pos + 4, ce1888.data() + pos + 4 + csz);
            pos += 4 + csz;
        }

        std::vector<std::uint8_t> kernel(new_size, 0);
        {
            auto ce_dec = Decoder::create(DecoderConfig{.window_size = 0x20000, .frame_size = 0x8000});
            ASSERT_TRUE(ce_dec.has_value());
            ASSERT_TRUE(
                ce_dec->decode(raw_ce, std::span<std::uint8_t>(kernel.data(), orig_size)).has_value());
        }

        auto delta_dec = Decoder::create(DecoderConfig{.window_size = 0x8000, .frame_size = 0x8000});
        auto delta_enc = Encoder::create(EncoderConfig{
            .window_size = 0x8000,
            .frame_size = 0x8000,
            .preset = Preset::Default,
            .e8_file_size = 0,
        });
        ASSERT_TRUE(delta_dec.has_value());
        ASSERT_TRUE(delta_enc.has_value());

        std::size_t pos = 0x50;
        while (pos + 12 <= cg_total_size) {
            const std::uint32_t old_addr = read_be32(cg4532.data() + pos);
            const std::uint32_t new_addr = read_be32(cg4532.data() + pos + 4);
            const std::uint16_t usz = read_be16(cg4532.data() + pos + 8);
            const std::uint16_t csz = read_be16(cg4532.data() + pos + 10);
            pos += 12;

            if (old_addr == 0 && new_addr == 0 && usz == 0 && csz == 0) {
                break;
            }

            if (csz == 0) {
                std::fill_n(kernel.data() + new_addr, usz, std::uint8_t{0});
            } else if (csz == 1) {
                std::memmove(kernel.data() + new_addr, kernel.data() + old_addr, usz);
            } else {
                const std::span<const std::uint8_t> ref(kernel.data() + old_addr, usz);
                const std::span<const std::uint8_t> target(ce4532.data() + new_addr, usz);

                const auto reencoded = delta_enc->encode_frames(target, ref);
                ASSERT_TRUE(reencoded.has_value());
                ASSERT_EQ(reencoded->size(), 1u);

                const auto res = delta_dec->decode(
                    reencoded->front().data,
                    std::span<std::uint8_t>(kernel.data() + new_addr, usz), ref);
                ASSERT_TRUE(res.has_value()) << to_string(res.error());
                EXPECT_EQ(*res, usz);
                pos += csz;
            }
        }

        EXPECT_EQ(kernel, ce4532);
    }

} // namespace
