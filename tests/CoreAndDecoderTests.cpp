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

#include "Bitstream.hpp"
#include "E8Filter.hpp"
#include "Huffman.hpp"
#include "LzxConstants.hpp"
#include "xgompress/Xgompress.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <numeric>
#include <span>
#include <vector>

namespace {

    using namespace xgompress;
    using namespace xgompress::detail;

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

    struct BlockHeaderSpec {
        std::uint32_t e8_file_size = 0;
        bool write_stream_header = true;
        BlockType type = BlockType::Verbatim;
        std::uint32_t block_size = 0;
    };

    void write_stream_header_if_needed(BitWriter& bw, const BlockHeaderSpec& spec) {
        if (!spec.write_stream_header) {
            return;
        }
        if (spec.e8_file_size == 0) {
            bw.write_bits(0, 1);
        } else {
            bw.write_bits(1, 1);
            bw.write_bits((spec.e8_file_size >> 16) & 0xFFFFu, 16);
            bw.write_bits(spec.e8_file_size & 0xFFFFu, 16);
        }
    }

    struct LzxTrees {
        std::vector<std::uint8_t> main_lens;
        std::vector<std::uint32_t> main_codes;
        std::array<std::uint8_t, kNumLengthSymbols> len_lens{};
        std::array<std::uint32_t, kNumLengthSymbols> len_codes{};
        std::array<std::uint8_t, kNumAlignedSymbols> aligned_lens{};
        std::array<std::uint32_t, kNumAlignedSymbols> aligned_codes{};
    };

    LzxTrees build_and_write_block_header(BitWriter& bw,
                                          std::uint32_t window_bits,
                                          const BlockHeaderSpec& spec,
                                          std::span<const std::uint32_t> main_freqs,
                                          std::span<const std::uint32_t> len_freqs,
                                          std::span<const std::uint32_t> aligned_freqs,
                                          std::span<const std::uint8_t> prev_main_lens,
                                          std::span<const std::uint8_t> prev_len_lens) {
        write_stream_header_if_needed(bw, spec);
        bw.write_bits(static_cast<std::uint32_t>(spec.type), 3);
        bw.write_u24_be(spec.block_size);

        const std::size_t main_syms = main_symbols_for_window_bits(window_bits);
        LzxTrees trees;
        trees.main_lens.resize(main_syms);
        trees.main_codes.resize(main_syms);

        if (spec.type == BlockType::Aligned) {
            build_canonical_code(aligned_freqs, kMaxAlignedCodeBits, trees.aligned_lens,
                                 trees.aligned_codes);
            for (const std::uint8_t l : trees.aligned_lens) {
                bw.write_bits(l, 3);
            }
        }

        build_canonical_code(main_freqs, kMaxCodewordBits, trees.main_lens, trees.main_codes);
        build_canonical_code(len_freqs, kMaxCodewordBits, trees.len_lens, trees.len_codes);

        write_code_lengths(bw, prev_main_lens.first(kNumChars),
                           std::span<const std::uint8_t>(trees.main_lens).first(kNumChars));
        write_code_lengths(bw, prev_main_lens.subspan(kNumChars, main_syms - kNumChars),
                           std::span<const std::uint8_t>(trees.main_lens)
                               .subspan(kNumChars, main_syms - kNumChars));
        write_code_lengths(bw, prev_len_lens, trees.len_lens);

        return trees;
    }

    TEST(LzxConstantsTest, PositionSlotsAndDistanceRoundTrip) {
        EXPECT_EQ(position_slots_for_window_bits(15), 30u);
        EXPECT_EQ(position_slots_for_window_bits(16), 32u);
        EXPECT_EQ(position_slots_for_window_bits(17), 34u);
        EXPECT_EQ(position_slots_for_window_bits(18), 36u);
        EXPECT_EQ(position_slots_for_window_bits(19), 38u);
        EXPECT_EQ(position_slots_for_window_bits(20), 42u);
        EXPECT_EQ(position_slots_for_window_bits(21), 50u);

        EXPECT_EQ(main_symbols_for_window_bits(15), 496u);
        EXPECT_EQ(main_symbols_for_window_bits(21), 656u);

        for (std::uint32_t d = 1; d <= 4096; ++d) {
            const std::uint32_t slot = position_slot_for_distance(d);
            ASSERT_GE(slot, 3u);
            ASSERT_LT(slot, kMaxPositionSlots);
            const std::int32_t formatted = static_cast<std::int32_t>(d);
            EXPECT_GE(formatted, kPositionBase[slot]);
            EXPECT_LT(formatted, kPositionBase[slot + 1]);
        }

        for (std::uint32_t slot = 3; slot < kMaxPositionSlots; ++slot) {
            const std::uint32_t lo = static_cast<std::uint32_t>(kPositionBase[slot]);
            const std::uint32_t hi = static_cast<std::uint32_t>(kPositionBase[slot + 1] - 1);
            EXPECT_EQ(position_slot_for_distance(lo), slot);
            EXPECT_EQ(position_slot_for_distance(hi), slot);
        }
    }

    TEST(BitstreamTest, WriteAndReadBitsAndAlignments) {
        BitWriter bw;
        bw.write_bits(0b1, 1);
        bw.write_bits(0b101, 3);
        bw.write_bits(0b1100101, 7);
        bw.write_bits(0xBEEFu, 16);
        bw.write_bits(0x123456u, 24);
        bw.align_uncompressed_header();
        bw.write_raw_u32_le(0x11223344u);
        const std::array<std::uint8_t, 3> raw_odd = {0xAA, 0xBB, 0xCC};
        bw.write_raw_bytes(raw_odd);
        bw.write_raw_bytes(std::array<std::uint8_t, 1>{0x00});
        bw.write_bits(0b10101, 5);
        bw.align_frame_word();
        bw.write_bits(0xCAFEu, 16);

        const std::vector<std::uint8_t> encoded = bw.take();
        BitReader br(encoded);

        EXPECT_EQ(br.read_bits(1).value(), 0b1u);
        EXPECT_EQ(br.read_bits(3).value(), 0b101u);
        EXPECT_EQ(br.read_bits(7).value(), 0b1100101u);
        EXPECT_EQ(br.read_bits(16).value(), 0xBEEFu);
        EXPECT_EQ(br.read_bits(24).value(), 0x123456u);

        ASSERT_TRUE(br.align_uncompressed_header().has_value());
        EXPECT_EQ(br.read_raw_u32_le().value(), 0x11223344u);
        std::array<std::uint8_t, 3> raw_out{};
        ASSERT_TRUE(br.read_raw_bytes(raw_out).has_value());
        EXPECT_EQ(raw_out, raw_odd);
        ASSERT_TRUE(br.skip_raw_byte().has_value());
        br.resume_bit_mode();

        EXPECT_EQ(br.read_bits(5).value(), 0b10101u);
        ASSERT_TRUE(br.align_frame_word().has_value());
        EXPECT_EQ(br.read_bits(16).value(), 0xCAFEu);
        EXPECT_EQ(br.read_bits(1).error(), Error::CorruptStream);
    }

    TEST(BitstreamTest, UncompressedAlignWhenAlreadyWordAlignedSkipsTwoBytes) {
        BitWriter bw;
        bw.write_bits(0xABCDu, 16);
        bw.align_uncompressed_header();
        bw.write_raw_u32_le(0xDEADBEEFu);
        const std::vector<std::uint8_t> bytes = bw.take();
        ASSERT_EQ(bytes.size(), 8u);

        BitReader br(bytes);
        EXPECT_EQ(br.read_bits(16).value(), 0xABCDu);
        ASSERT_TRUE(br.align_uncompressed_header().has_value());
        EXPECT_EQ(br.read_raw_u32_le().value(), 0xDEADBEEFu);
    }

    TEST(HuffmanTest, CanonicalBuildDecodeAndPretreeRoundTrip) {
        {
            HuffmanDecodeTable<4, 8, 16> tbl;
            EXPECT_EQ(tbl.build(std::array<std::uint8_t, 4>{0, 0, 0, 0}).value(), TableState::Empty);
            const std::array<std::uint8_t, 2> zero_bytes{0, 0};
            BitReader br(zero_bytes);
            EXPECT_EQ(tbl.decode(br).error(), Error::CorruptStream);

            EXPECT_EQ(tbl.build(std::array<std::uint8_t, 3>{1, 0, 0}).error(),
                      Error::CorruptStream);
            EXPECT_EQ(tbl.build(std::array<std::uint8_t, 3>{1, 1, 1}).error(),
                      Error::CorruptStream);
            EXPECT_EQ(tbl.build(std::array<std::uint8_t, 2>{17, 1}).error(), Error::CorruptStream);
        }

        {
            std::array<std::uint32_t, 16> freqs{};
            freqs[7] = 100;
            std::array<std::uint8_t, 16> lens{};
            std::array<std::uint32_t, 16> codes{};
            build_canonical_code(freqs, 16, lens, codes);

            HuffmanDecodeTable<6, 16, 16> tbl;
            EXPECT_EQ(tbl.build(lens).value(), TableState::Complete);

            BitWriter bw;
            bw.write_bits(codes[7], lens[7]);
            const auto bytes = bw.take();
            BitReader br(bytes);
            EXPECT_EQ(tbl.decode(br).value(), 7u);
        }

        {
            constexpr std::size_t kSyms = 32;
            std::array<std::uint32_t, kSyms> freqs{};
            freqs[0] = 1;
            freqs[1] = 1;
            for (std::size_t i = 2; i < kSyms; ++i) {
                freqs[i] = freqs[i - 1] + freqs[i - 2];
            }

            std::array<std::uint8_t, kSyms> lens{};
            std::array<std::uint32_t, kSyms> codes{};
            build_canonical_code(freqs, 10, lens, codes);
            for (const std::uint8_t l : lens) {
                EXPECT_GE(l, 1u);
                EXPECT_LE(l, 10u);
            }

            HuffmanDecodeTable<5, kSyms, 10> tbl;
            ASSERT_EQ(tbl.build(lens).value(), TableState::Complete);

            BitWriter bw;
            for (std::size_t s = 0; s < kSyms; ++s) {
                bw.write_bits(codes[s], lens[s]);
            }
            const auto bytes = bw.take();
            BitReader br(bytes);
            for (std::size_t s = 0; s < kSyms; ++s) {
                EXPECT_EQ(tbl.decode(br).value(), s);
            }
        }

        {
            std::array<std::uint8_t, 160> prev{};
            std::array<std::uint8_t, 160> cur{};
            for (std::size_t i = 35; i < 65; ++i) {
                prev[i] = 7;
            }
            for (std::size_t i = 45; i < 80; ++i) {
                cur[i] = 8;
            }
            std::fill_n(cur.data() + 90, 5, std::uint8_t{6});
            cur[155] = 4;

            BitWriter bw;
            write_code_lengths(bw, prev, cur);
            const auto bytes = bw.take();

            BitReader br(bytes);
            std::array<std::uint8_t, 160> decoded{};
            ASSERT_TRUE(read_code_lengths(br, prev, decoded).has_value());
            EXPECT_EQ(decoded, cur);
        }
    }

    TEST(E8FilterTest, PreprocessAndPostprocessExactInvertibility) {
        std::vector<std::uint8_t> original(128, 0x90);
        auto put_i32 = [&](std::size_t off, std::int32_t v) {
            const std::uint32_t u = static_cast<std::uint32_t>(v);
            original[off + 0] = static_cast<std::uint8_t>(u & 0xFFu);
            original[off + 1] = static_cast<std::uint8_t>((u >> 8) & 0xFFu);
            original[off + 2] = static_cast<std::uint8_t>((u >> 16) & 0xFFu);
            original[off + 3] = static_cast<std::uint8_t>((u >> 24) & 0xFFu);
        };

        original[0] = 0xE8;
        put_i32(1, 0x100);
        original[20] = 0xE8;
        put_i32(21, -1010);
        original[30] = 0xE8;
        put_i32(31, 0x70000000);
        original[120] = 0xE8;
        put_i32(121, 0x12345678);

        std::vector<std::uint8_t> work = original;
        e8_preprocess(work, 1000, 12000000);
        EXPECT_NE(work, original);
        EXPECT_EQ(std::memcmp(work.data() + 31, original.data() + 31, 4), 0);
        EXPECT_EQ(std::memcmp(work.data() + 121, original.data() + 121, 4), 0);

        e8_postprocess(work, 1000, 12000000);
        EXPECT_EQ(work, original);

        std::vector<std::uint8_t> noop = original;
        e8_preprocess(noop, 0, 0);
        EXPECT_EQ(noop, original);
    }

    TEST(DecoderSyntheticTest, UncompressedOddBlockAndSpanningFrames) {
        BitWriter bw;
        write_stream_header_if_needed(bw, BlockHeaderSpec{.e8_file_size = 0,
                                                          .write_stream_header = true});
        bw.write_bits(static_cast<std::uint32_t>(BlockType::Uncompressed), 3);
        bw.write_u24_be(5);
        bw.align_uncompressed_header();
        bw.write_raw_u32_le(3);
        bw.write_raw_u32_le(4);
        bw.write_raw_u32_le(5);
        const std::array<std::uint8_t, 5> raw_part = {'A', 'B', 'C', 'D', 'E'};
        bw.write_raw_bytes(raw_part);
        bw.write_raw_bytes(std::array<std::uint8_t, 1>{0x00});

        const std::size_t main_syms = main_symbols_for_window_bits(15);
        std::vector<std::uint32_t> main_freqs(main_syms, 0);
        std::array<std::uint32_t, kNumLengthSymbols> len_freqs{};
        const std::uint16_t rep0_len3 = static_cast<std::uint16_t>(kNumChars + 0 * 8 + (3 - 2));
        main_freqs[rep0_len3] = 1;
        main_freqs['!'] = 1;

        std::vector<std::uint8_t> zero_main(main_syms, 0);
        std::array<std::uint8_t, kNumLengthSymbols> zero_len{};
        const LzxTrees trees = build_and_write_block_header(
            bw, 15,
            BlockHeaderSpec{.write_stream_header = false,
                            .type = BlockType::Verbatim,
                            .block_size = 4},
            main_freqs, len_freqs, {}, zero_main, zero_len);

        bw.write_bits(trees.main_codes[rep0_len3], trees.main_lens[rep0_len3]);
        bw.write_bits(trees.main_codes['!'], trees.main_lens['!']);

        const std::vector<std::uint8_t> stream = bw.take();

        auto dec_res = Decoder::create(DecoderConfig{.window_size = 0x8000, .frame_size = 0x8000});
        ASSERT_TRUE(dec_res.has_value());
        Decoder dec = std::move(*dec_res);

        std::array<std::uint8_t, 9> out{};
        const auto decoded = dec.decode(stream, out);
        ASSERT_TRUE(decoded.has_value());
        EXPECT_EQ(*decoded, 9u);

        const std::array<std::uint8_t, 9> expected = {'A', 'B', 'C', 'D', 'E', 'C', 'D', 'E', '!'};
        EXPECT_EQ(out, expected);
    }

    TEST(DecoderSyntheticTest, VerbatimLongMatchRleAndDeltaTrees) {
        const std::size_t main_syms = main_symbols_for_window_bits(15);
        std::vector<std::uint32_t> main_freqs(main_syms, 0);
        std::array<std::uint32_t, kNumLengthSymbols> len_freqs{};

        const std::uint16_t slot4_len2 = static_cast<std::uint16_t>(kNumChars + 4 * 8 + (2 - 2));
        const std::uint16_t rep0_len9 = static_cast<std::uint16_t>(kNumChars + 0 * 8 + 7);
        main_freqs['X'] = 2;
        main_freqs['Y'] = 1;
        main_freqs[slot4_len2] = 1;
        main_freqs[rep0_len9] = 1;
        len_freqs[257 - 9] = 1;

        BitWriter bw;
        std::vector<std::uint8_t> prev_main(main_syms, 0);
        std::array<std::uint8_t, kNumLengthSymbols> prev_len{};

        const LzxTrees t1 = build_and_write_block_header(
            bw, 15,
            BlockHeaderSpec{.e8_file_size = 0,
                            .write_stream_header = true,
                            .type = BlockType::Verbatim,
                            .block_size = 262},
            main_freqs, len_freqs, {}, prev_main, prev_len);

        bw.write_bits(t1.main_codes['X'], t1.main_lens['X']);
        bw.write_bits(t1.main_codes['Y'], t1.main_lens['Y']);
        bw.write_bits(t1.main_codes['X'], t1.main_lens['X']);
        bw.write_bits(t1.main_codes[slot4_len2], t1.main_lens[slot4_len2]);
        bw.write_bits(0, 1);
        bw.write_bits(t1.main_codes[rep0_len9], t1.main_lens[rep0_len9]);
        bw.write_bits(t1.len_codes[257 - 9], t1.len_lens[257 - 9]);

        std::vector<std::uint32_t> main_freqs2(main_syms, 0);
        std::array<std::uint32_t, kNumLengthSymbols> len_freqs2{};
        main_freqs2['Z'] = 1;
        const LzxTrees t2 = build_and_write_block_header(
            bw, 15,
            BlockHeaderSpec{.write_stream_header = false,
                            .type = BlockType::Verbatim,
                            .block_size = 1},
            main_freqs2, len_freqs2, {}, t1.main_lens, t1.len_lens);
        bw.write_bits(t2.main_codes['Z'], t2.main_lens['Z']);

        const std::vector<std::uint8_t> stream = bw.take();

        auto dec = Decoder::create(DecoderConfig{.window_size = 0x8000, .frame_size = 0x8000});
        ASSERT_TRUE(dec.has_value());
        std::vector<std::uint8_t> out(263, 0);
        ASSERT_TRUE(dec->decode(stream, out).has_value());

        EXPECT_EQ(out[0], 'X');
        EXPECT_EQ(out[1], 'Y');
        EXPECT_EQ(out[2], 'X');
        EXPECT_EQ(out[3], 'Y');
        EXPECT_EQ(out[4], 'X');
        for (std::size_t i = 5; i < 262; ++i) {
            EXPECT_EQ(out[i], (i % 2 == 1) ? 'Y' : 'X');
        }
        EXPECT_EQ(out[262], 'Z');
    }

    TEST(DecoderSyntheticTest, AlignedOffsetBlock) {
        const std::size_t main_syms = main_symbols_for_window_bits(15);
        std::vector<std::uint32_t> main_freqs(main_syms, 0);
        std::array<std::uint32_t, kNumLengthSymbols> len_freqs{};
        std::array<std::uint32_t, kNumAlignedSymbols> aligned_freqs{};

        const std::uint32_t slot = position_slot_for_distance(19);
        ASSERT_EQ(slot, 8u);
        const std::uint16_t match_sym = static_cast<std::uint16_t>(kNumChars + slot * 8 + (4 - 2));

        for (std::uint8_t c = 0; c < 19; ++c) {
            ++main_freqs['A' + c];
        }
        main_freqs[match_sym] = 1;
        aligned_freqs[(19 - kPositionBase[slot]) & 7u] = 4;
        aligned_freqs[0] = 1;

        BitWriter bw;
        std::vector<std::uint8_t> zero_main(main_syms, 0);
        std::array<std::uint8_t, kNumLengthSymbols> zero_len{};
        const LzxTrees trees = build_and_write_block_header(
            bw, 15,
            BlockHeaderSpec{.e8_file_size = 0,
                            .write_stream_header = true,
                            .type = BlockType::Aligned,
                            .block_size = 23},
            main_freqs, len_freqs, aligned_freqs, zero_main, zero_len);

        for (std::uint8_t c = 0; c < 19; ++c) {
            bw.write_bits(trees.main_codes['A' + c], trees.main_lens['A' + c]);
        }
        bw.write_bits(trees.main_codes[match_sym], trees.main_lens[match_sym]);
        const std::uint32_t low3 = static_cast<std::uint32_t>(19 - kPositionBase[slot]) & 7u;
        bw.write_bits(trees.aligned_codes[low3], trees.aligned_lens[low3]);

        const std::vector<std::uint8_t> stream = bw.take();
        auto dec = Decoder::create(DecoderConfig{.window_size = 0x8000, .frame_size = 0x8000});
        ASSERT_TRUE(dec.has_value());

        std::array<std::uint8_t, 23> out{};
        ASSERT_TRUE(dec->decode(stream, out).has_value());
        EXPECT_EQ(std::memcmp(out.data(), "ABCDEFGHIJKLMNOPQRSABCD", 23), 0);
    }

    TEST(DecoderSyntheticTest, LzxDeltaInPlaceReferenceAndE8OnDictOnlyMatch) {
        std::vector<std::uint8_t> plain_ref(64, 0x90);
        plain_ref[0] = 0xE8;
        plain_ref[1] = 0x20;
        plain_ref[2] = 0x00;
        plain_ref[3] = 0x00;
        plain_ref[4] = 0x00;
        std::memcpy(plain_ref.data() + 10, "REFDATA_HELLO", 13);

        std::vector<std::uint8_t> encoded_ref = plain_ref;
        e8_preprocess(encoded_ref, 0, kDefaultE8FileSize);

        const std::size_t main_syms = main_symbols_for_window_bits(15);
        std::vector<std::uint32_t> main_freqs(main_syms, 0);
        std::array<std::uint32_t, kNumLengthSymbols> len_freqs{};
        std::array<std::uint32_t, kNumAlignedSymbols> aligned_freqs{};

        const std::uint32_t dist = 64u;
        const std::uint32_t slot = position_slot_for_distance(dist);
        const std::uint16_t match_sym = static_cast<std::uint16_t>(kNumChars + slot * 8 + 7);
        main_freqs[match_sym] = 1;
        main_freqs['!'] = 1;
        len_freqs[23 - 9] = 1;

        BitWriter bw;
        std::vector<std::uint8_t> zero_main(main_syms, 0);
        std::array<std::uint8_t, kNumLengthSymbols> zero_len{};
        const LzxTrees trees = build_and_write_block_header(
            bw, 15,
            BlockHeaderSpec{.e8_file_size = kDefaultE8FileSize,
                            .write_stream_header = true,
                            .type = BlockType::Verbatim,
                            .block_size = 24},
            main_freqs, len_freqs, aligned_freqs, zero_main, zero_len);

        EXPECT_EQ(trees.main_lens[0xE8], 0u);

        bw.write_bits(trees.main_codes[match_sym], trees.main_lens[match_sym]);
        bw.write_bits(trees.len_codes[23 - 9], trees.len_lens[23 - 9]);
        const std::uint32_t extra = static_cast<std::uint32_t>(dist - kPositionBase[slot]);
        bw.write_bits(extra, kExtraOffsetBits[slot]);
        bw.write_bits(trees.main_codes['!'], trees.main_lens['!']);

        const std::vector<std::uint8_t> stream = bw.take();

        auto dec = Decoder::create(DecoderConfig{.window_size = 0x8000, .frame_size = 0x8000});
        ASSERT_TRUE(dec.has_value());

        std::vector<std::uint8_t> inplace = encoded_ref;
        const auto res = dec->decode(stream, std::span<std::uint8_t>(inplace.data(), 24),
                                     std::span<const std::uint8_t>(inplace.data(), 64));
        ASSERT_TRUE(res.has_value());
        EXPECT_EQ(*res, 24u);
        EXPECT_EQ(std::memcmp(inplace.data(), plain_ref.data(), 23), 0);
        EXPECT_EQ(inplace[23], '!');
    }

    TEST(DecoderSyntheticTest, RejectsCorruptStreams) {
        auto dec = Decoder::create(DecoderConfig{.window_size = 0x8000, .frame_size = 0x8000});
        ASSERT_TRUE(dec.has_value());
        std::array<std::uint8_t, 16> out{};

        {
            BitWriter bw;
            bw.write_bits(0, 1);
            bw.write_bits(4, 3);
            bw.write_u24_be(16);
            const auto bytes = bw.take();
            EXPECT_EQ(dec->decode(bytes, out).error(), Error::CorruptStream);
        }

        {
            const std::size_t main_syms = main_symbols_for_window_bits(15);
            std::vector<std::uint32_t> main_freqs(main_syms, 0);
            std::array<std::uint32_t, kNumLengthSymbols> len_freqs{};
            const std::uint16_t long_match = static_cast<std::uint16_t>(kNumChars + 0 * 8 + 7);
            main_freqs[long_match] = 1;
            main_freqs['A'] = 1;

            BitWriter bw;
            std::vector<std::uint8_t> zero_main(main_syms, 0);
            std::array<std::uint8_t, kNumLengthSymbols> zero_len{};
            const LzxTrees t = build_and_write_block_header(
                bw, 15,
                BlockHeaderSpec{.e8_file_size = 0,
                                .write_stream_header = true,
                                .type = BlockType::Verbatim,
                                .block_size = 16},
                main_freqs, len_freqs, {}, zero_main, zero_len);
            bw.write_bits(t.main_codes[long_match], t.main_lens[long_match]);
            const auto bytes = bw.take();
            EXPECT_EQ(dec->decode(bytes, out).error(), Error::CorruptStream);
        }

        {
            const std::size_t main_syms = main_symbols_for_window_bits(15);
            std::vector<std::uint32_t> main_freqs(main_syms, 0);
            std::array<std::uint32_t, kNumLengthSymbols> len_freqs{};
            const std::uint16_t slot4_len2 = static_cast<std::uint16_t>(kNumChars + 4 * 8 + 0);
            main_freqs[slot4_len2] = 1;
            main_freqs['A'] = 1;

            BitWriter bw;
            std::vector<std::uint8_t> zero_main(main_syms, 0);
            std::array<std::uint8_t, kNumLengthSymbols> zero_len{};
            const LzxTrees t = build_and_write_block_header(
                bw, 15,
                BlockHeaderSpec{.e8_file_size = 0,
                                .write_stream_header = true,
                                .type = BlockType::Verbatim,
                                .block_size = 16},
                main_freqs, len_freqs, {}, zero_main, zero_len);
            bw.write_bits(t.main_codes[slot4_len2], t.main_lens[slot4_len2]);
            bw.write_bits(0, 1);
            const auto bytes = bw.take();
            EXPECT_EQ(dec->decode(bytes, out).error(), Error::CorruptStream);
        }
    }

    TEST(DecoderRetailTest, DecompressCe1888ContiguousAndFramed) {
        const std::filesystem::path ce_path =
            std::filesystem::path(XGOMPRESS_DEFAULT_JTAG_DIR) / "ce_1888.bin";
        const std::vector<std::uint8_t> ce = read_file_bytes(ce_path);
        if (ce.size() < 0x34) {
            GTEST_SKIP() << "Retail ce_1888.bin not found at " << ce_path;
        }

        ASSERT_EQ(read_be16(ce.data()), 0x4345u);
        const std::uint32_t uncomp_size = read_be32(ce.data() + 0x28);
        ASSERT_EQ(uncomp_size, 0x120000u);

        auto dec_framed = Decoder::create(DecoderConfig{.window_size = 0x20000, .frame_size = 0x8000});
        ASSERT_TRUE(dec_framed.has_value());

        std::vector<std::uint8_t> out_framed(uncomp_size, 0);
        std::vector<std::uint8_t> raw_stream;
        raw_stream.reserve(ce.size() - 0x30);

        std::size_t pos = 0x30;
        std::size_t out_off = 0;
        while (pos + 4 <= ce.size()) {
            const std::uint16_t csz = read_be16(ce.data() + pos);
            const std::uint16_t usz = read_be16(ce.data() + pos + 2);
            if (csz == 0) {
                break;
            }
            ASSERT_LE(pos + 4 + csz, ce.size());
            ASSERT_LE(out_off + usz, uncomp_size);

            const std::span<const std::uint8_t> cspan(ce.data() + pos + 4, csz);
            raw_stream.insert(raw_stream.end(), cspan.begin(), cspan.end());

            const auto res = dec_framed->decode_frame(
                cspan, std::span<std::uint8_t>(out_framed.data() + out_off, usz));
            ASSERT_TRUE(res.has_value()) << to_string(res.error());
            EXPECT_EQ(*res, usz);

            out_off += usz;
            pos += 4 + csz;
        }
        EXPECT_EQ(out_off, uncomp_size);
        EXPECT_EQ(fnv1a_64(out_framed), 0xb4e7a88245b2a3b6ull);

        auto dec_raw = Decoder::create(DecoderConfig{.window_size = 0x20000, .frame_size = 0x8000});
        ASSERT_TRUE(dec_raw.has_value());
        std::vector<std::uint8_t> out_raw(uncomp_size, 0);
        const auto raw_res = dec_raw->decode(raw_stream, out_raw);
        ASSERT_TRUE(raw_res.has_value()) << to_string(raw_res.error());
        EXPECT_EQ(*raw_res, uncomp_size);
        EXPECT_EQ(out_raw, out_framed);
    }

    TEST(DecoderRetailTest, ApplyCg4532DeltaPatchToCe1888MatchesCe4532) {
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
        ASSERT_EQ(orig_size, read_be32(ce1888.data() + 0x28));
        ASSERT_EQ(new_size, ce4532.size());
        ASSERT_LE(cg_total_size, cg4532.size());

        std::vector<std::uint8_t> raw_ce;
        for (std::size_t pos = 0x30; pos + 4 <= ce1888.size();) {
            const std::uint16_t csz = read_be16(ce1888.data() + pos);
            if (csz == 0) {
                break;
            }
            ASSERT_LE(pos + 4 + csz, ce1888.size());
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
        ASSERT_TRUE(delta_dec.has_value());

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
            ASSERT_LE(new_addr + usz, kernel.size());

            if (csz == 0) {
                std::fill_n(kernel.data() + new_addr, usz, std::uint8_t{0});
            } else if (csz == 1) {
                ASSERT_LE(old_addr + usz, kernel.size());
                std::memmove(kernel.data() + new_addr, kernel.data() + old_addr, usz);
            } else {
                ASSERT_LE(old_addr + usz, kernel.size());
                ASSERT_LE(pos + csz, cg_total_size);
                const auto res = delta_dec->decode(
                    std::span<const std::uint8_t>(cg4532.data() + pos, csz),
                    std::span<std::uint8_t>(kernel.data() + new_addr, usz),
                    std::span<const std::uint8_t>(kernel.data() + old_addr, usz));
                ASSERT_TRUE(res.has_value()) << "Record at offset " << pos << " failed";
                EXPECT_EQ(*res, usz);
                pos += csz;
            }
        }

        EXPECT_EQ(kernel, ce4532);
    }

} // namespace
