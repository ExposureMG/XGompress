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

#include "xgompress/Encoder.hpp"

#include "BlockWriter.hpp"
#include "BtMatchFinder.hpp"
#include "E8Filter.hpp"
#include "HcMatchFinder.hpp"
#include "LzxConstants.hpp"
#include "OptimalParser.hpp"

#include <algorithm>
#include <cstring>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace xgompress {

    namespace {

        struct ParsedFrame {
            std::vector<detail::Token> tokens;
            detail::BlockStats stats;
            detail::MatchCache cache;
            detail::RepeatOffsets r_start{};
            detail::RepeatOffsets r_end{};
            std::size_t buf_offset = 0;
            std::uint32_t length = 0;
        };

    } // namespace

    struct Encoder::Impl {
        ResolvedEncoderConfig config;
        std::size_t main_symbols = 0;

        std::unique_ptr<detail::HcMatchFinder> hc_mf;
        std::unique_ptr<detail::BtMatchFinder> bt_mf;
        std::unique_ptr<detail::OptimalParser> parser;
        detail::CostModel cost_model;
        detail::MatchCache stream_cache;

        detail::TreeState trees;
        detail::RepeatOffsets repeat_offsets;
        detail::FrameSink sink;

        std::vector<std::uint8_t> stream_buf;
        std::vector<std::uint8_t> work_buf;
        std::vector<detail::Token> scratch_tokens;
        std::vector<detail::Token> scratch_group_tokens;
        std::vector<detail::Token> best_tokens;

        std::size_t stream_history_len = 0;
        std::size_t stream_pending_len = 0;
        std::uint32_t stream_buf_base_mono = 1;
        std::uint32_t stream_mono_pos = 1;
        std::uint32_t min_valid_mono_pos = 1;
        std::uint32_t e8_offset = 0;
        std::uint32_t frame_index = 0;
        bool has_carried_costs = false;
        bool started = false;
        bool finished = false;

        explicit Impl(ResolvedEncoderConfig resolved_config)
            : config(resolved_config),
              main_symbols(detail::main_symbols_for_window_bits(resolved_config.window_bits)),
              cost_model(resolved_config.window_bits),
              trees(main_symbols),
              stream_buf(resolved_config.window_size + resolved_config.frame_size * 2u, 0) {
            if (resolved_config.dp_passes == 0u) {
                hc_mf = std::make_unique<detail::HcMatchFinder>(resolved_config.window_size);
            } else {
                bt_mf = std::make_unique<detail::BtMatchFinder>(resolved_config.window_size);
                parser = std::make_unique<detail::OptimalParser>(resolved_config.frame_size);
            }
        }

        void reset_state() noexcept {
            if (hc_mf) {
                hc_mf->reset();
            }
            if (bt_mf) {
                bt_mf->reset();
            }
            cost_model.set_default_costs();
            stream_cache.clear();
            trees.reset();
            repeat_offsets.reset();
            sink.reset(config.frame_size, config.e8_file_size);
            stream_history_len = 0;
            stream_pending_len = 0;
            stream_buf_base_mono = 1;
            stream_mono_pos = 1;
            min_valid_mono_pos = 1;
            e8_offset = 0;
            frame_index = 0;
            has_carried_costs = false;
            started = false;
            finished = false;
        }

        void seed_reference(std::span<std::uint8_t> buf,
                            std::size_t ref_size,
                            std::size_t hash_end) noexcept {
            const std::uint32_t max_dist = config.window_size - 3u;
            const std::uint32_t nice_len =
                std::min<std::uint32_t>(config.nice_match_length, kMaxMatchLength);
            if (hc_mf) {
                for (std::size_t pos = 0; pos + 2u <= ref_size; ++pos) {
                    hc_mf->insert_position(buf.data(), pos, hash_end,
                                           static_cast<std::uint32_t>(1u + pos));
                }
            } else if (bt_mf) {
                for (std::size_t pos = 0; pos < ref_size; ++pos) {
                    bt_mf->skip_position(buf.data(), pos, hash_end,
                                         static_cast<std::uint32_t>(1u + pos), 1u, max_dist,
                                         nice_len, config.max_search_depth);
                }
            }
        }

        void maybe_rebase_stream() noexcept {
            if (stream_mono_pos < 0xE0000000u) {
                return;
            }
            const std::uint32_t delta = stream_buf_base_mono - 1u;
            if (delta == 0u) {
                return;
            }
            if (hc_mf) {
                hc_mf->rebase(delta);
            }
            if (bt_mf) {
                bt_mf->rebase(delta);
            }
            stream_buf_base_mono -= delta;
            stream_mono_pos -= delta;
            min_valid_mono_pos = (min_valid_mono_pos <= delta) ? 1u : (min_valid_mono_pos - delta);
        }

        void flush_one_stream_frame(std::uint32_t frame_len, const FrameCallback& on_frame) {
            const std::size_t frame_start = stream_history_len;
            const std::size_t frame_end = frame_start + frame_len;
            const std::uint32_t max_dist = config.window_size - 3u;
            const std::uint32_t nice_len =
                std::min<std::uint32_t>(config.nice_match_length, kMaxMatchLength);

            if (config.e8_file_size != 0 && frame_index < detail::kE8FrameLimit) {
                detail::e8_preprocess(
                    std::span<std::uint8_t>(stream_buf.data() + frame_start, frame_len), e8_offset,
                    config.e8_file_size);
            }

            detail::RepeatOffsets r_before = repeat_offsets;

            if (hc_mf) {
                detail::parse_frame_lazy(stream_buf.data(), frame_start, frame_end, frame_end,
                                         stream_mono_pos, min_valid_mono_pos, *hc_mf, config,
                                         repeat_offsets, scratch_tokens);

                detail::BlockStats stats(main_symbols);
                detail::RepeatOffsets r_stats = r_before;
                stats.add_tokens(scratch_tokens, r_stats);
                const detail::BlockPlan plan = detail::plan_compressed_block(stats, trees);

                if (config.allow_uncompressed_blocks &&
                    plan.total_bits > detail::uncompressed_block_bits(frame_len)) {
                    sink.emit_uncompressed_block(
                        std::span<const std::uint8_t>(stream_buf.data() + frame_start, frame_len),
                        r_before, on_frame);
                    repeat_offsets = r_before;
                } else {
                    sink.emit_compressed_block(scratch_tokens, frame_len, plan, trees, r_before,
                                               on_frame);
                    repeat_offsets = r_before;
                }
            } else {
                if (!has_carried_costs) {
                    cost_model.set_default_costs();
                }

                bt_mf->collect_frame_matches(stream_buf.data(), frame_start, frame_end, frame_end,
                                             stream_mono_pos, min_valid_mono_pos, max_dist,
                                             nice_len, config.max_search_depth, stream_cache);

                detail::BlockPlan best_plan;
                detail::RepeatOffsets best_r_end{};
                best_tokens.clear();

                for (std::uint32_t pass = 0; pass < config.dp_passes; ++pass) {
                    const detail::RepeatOffsets r_end = parser->parse_frame(
                        stream_buf.data(), frame_start, frame_end, stream_mono_pos,
                        min_valid_mono_pos, max_dist, stream_cache, cost_model, r_before,
                        scratch_tokens);

                    detail::BlockStats stats(main_symbols);
                    detail::RepeatOffsets r_stats = r_before;
                    stats.add_tokens(scratch_tokens, r_stats);
                    detail::BlockPlan plan = detail::plan_compressed_block(stats, trees);

                    if (pass == 0u || plan.total_bits < best_plan.total_bits) {
                        best_plan = std::move(plan);
                        best_tokens = scratch_tokens;
                        best_r_end = r_end;
                    }
                    cost_model.set_from_plan(best_plan);
                }

                if (config.allow_uncompressed_blocks &&
                    best_plan.total_bits > detail::uncompressed_block_bits(frame_len)) {
                    sink.emit_uncompressed_block(
                        std::span<const std::uint8_t>(stream_buf.data() + frame_start, frame_len),
                        r_before, on_frame);
                    repeat_offsets = r_before;
                } else {
                    detail::RepeatOffsets emit_r = r_before;
                    sink.emit_compressed_block(best_tokens, frame_len, best_plan, trees, emit_r,
                                               on_frame);
                    repeat_offsets = best_r_end;
                    cost_model.set_from_plan(best_plan);
                    has_carried_costs = true;
                }
            }

            stream_history_len += frame_len;
            stream_pending_len -= frame_len;
            stream_mono_pos += frame_len;
            e8_offset += frame_len;
            ++frame_index;

            if (stream_history_len >= config.window_size + config.frame_size) {
                const std::size_t keep = config.window_size;
                const std::size_t drop = stream_history_len - keep;
                std::memmove(stream_buf.data(), stream_buf.data() + drop,
                             keep + stream_pending_len);
                stream_history_len = keep;
                stream_buf_base_mono += static_cast<std::uint32_t>(drop);
                min_valid_mono_pos = std::max(min_valid_mono_pos, stream_buf_base_mono);
            }
            maybe_rebase_stream();
        }

        void encode_whole_buffer(std::span<const std::uint8_t> input,
                                 std::span<const std::uint8_t> reference,
                                 const FrameCallback& on_frame) {
            reset_state();
            if (input.empty()) {
                return;
            }

            const std::size_t ref_len = reference.size();
            const std::size_t total_len = ref_len + input.size();
            work_buf.resize(total_len);
            if (ref_len > 0) {
                std::memcpy(work_buf.data(), reference.data(), ref_len);
            }
            std::memcpy(work_buf.data() + ref_len, input.data(), input.size());

            {
                std::size_t off = 0;
                std::uint32_t fidx = 0;
                while (off < input.size()) {
                    const std::uint32_t flen = static_cast<std::uint32_t>(
                        std::min<std::size_t>(config.frame_size, input.size() - off));
                    if (config.e8_file_size != 0 && fidx < detail::kE8FrameLimit) {
                        detail::e8_preprocess(
                            std::span<std::uint8_t>(work_buf.data() + ref_len + off, flen),
                            static_cast<std::uint32_t>(off), config.e8_file_size);
                    }
                    off += flen;
                    ++fidx;
                }
            }

            if (ref_len > 0) {
                seed_reference(std::span<std::uint8_t>(work_buf.data(), ref_len), ref_len,
                               total_len);
            }

            const std::uint32_t max_dist = config.window_size - 3u;
            const std::uint32_t nice_len =
                std::min<std::uint32_t>(config.nice_match_length, kMaxMatchLength);

            std::vector<ParsedFrame> frames;
            {
                const std::size_t num_frames =
                    (input.size() + config.frame_size - 1u) / config.frame_size;
                frames.reserve(num_frames);
            }

            detail::RepeatOffsets parse_r;
            if (bt_mf) {
                cost_model.set_default_costs();
            }
            std::size_t off = 0;
            while (off < input.size()) {
                const std::uint32_t flen = static_cast<std::uint32_t>(
                    std::min<std::size_t>(config.frame_size, input.size() - off));
                const std::size_t frame_start = ref_len + off;
                const std::size_t frame_end = frame_start + flen;
                const std::uint32_t base_mono = static_cast<std::uint32_t>(1u + frame_start);

                ParsedFrame pf{{}, detail::BlockStats(main_symbols), {}, parse_r, {}, frame_start,
                               flen};
                if (hc_mf) {
                    detail::parse_frame_lazy(work_buf.data(), frame_start, frame_end, total_len,
                                             base_mono, 1u, *hc_mf, config, parse_r, pf.tokens);
                    pf.r_end = parse_r;
                    detail::RepeatOffsets r_stats = pf.r_start;
                    pf.stats.add_tokens(pf.tokens, r_stats);
                } else {
                    bt_mf->collect_frame_matches(work_buf.data(), frame_start, frame_end,
                                                 total_len, base_mono, 1u, max_dist, nice_len,
                                                 config.max_search_depth, pf.cache);
                    pf.r_end = parser->parse_frame(work_buf.data(), frame_start, frame_end,
                                                   base_mono, 1u, max_dist, pf.cache, cost_model,
                                                   pf.r_start, pf.tokens);
                    detail::RepeatOffsets r_stats = pf.r_start;
                    pf.stats.add_tokens(pf.tokens, r_stats);
                    parse_r = pf.r_end;
                }

                frames.push_back(std::move(pf));
                off += flen;
            }

            detail::RepeatOffsets cur_r;
            auto emit_group = [&](std::size_t start, std::size_t end,
                                  detail::BlockPlan initial_plan, std::uint32_t group_bytes) {
                if (hc_mf) {
                    const std::uint64_t raw_bits = detail::uncompressed_block_bits(group_bytes);
                    if (config.allow_uncompressed_blocks && initial_plan.total_bits > raw_bits) {
                        const std::size_t raw_start = frames[start].buf_offset;
                        sink.emit_uncompressed_block(
                            std::span<const std::uint8_t>(work_buf.data() + raw_start,
                                                          group_bytes),
                            frames[end - 1u].r_end, on_frame);
                        return;
                    }

                    scratch_group_tokens.clear();
                    for (std::size_t idx = start; idx < end; ++idx) {
                        scratch_group_tokens.insert(scratch_group_tokens.end(),
                                                    frames[idx].tokens.begin(),
                                                    frames[idx].tokens.end());
                    }
                    detail::RepeatOffsets emit_r = frames[start].r_start;
                    sink.emit_compressed_block(scratch_group_tokens, group_bytes, initial_plan,
                                               trees, emit_r, on_frame);
                    return;
                }

                detail::BlockPlan best_plan = std::move(initial_plan);
                detail::RepeatOffsets best_r_end = frames[end - 1u].r_end;
                bool have_best = (cur_r.r == frames[start].r_start.r);

                best_tokens.clear();
                if (have_best) {
                    for (std::size_t idx = start; idx < end; ++idx) {
                        best_tokens.insert(best_tokens.end(), frames[idx].tokens.begin(),
                                           frames[idx].tokens.end());
                    }
                }

                cost_model.set_from_plan(best_plan);
                const std::uint32_t refine_passes =
                    (config.dp_passes >= 2u) ? (config.dp_passes - 1u) : 1u;

                for (std::uint32_t pass = 0; pass < refine_passes || !have_best; ++pass) {
                    scratch_group_tokens.clear();
                    detail::BlockStats cand_stats(main_symbols);
                    detail::RepeatOffsets r_iter = cur_r;

                    for (std::size_t idx = start; idx < end; ++idx) {
                        const std::size_t fstart = frames[idx].buf_offset;
                        const std::size_t fend = fstart + frames[idx].length;
                        const std::uint32_t base_mono = static_cast<std::uint32_t>(1u + fstart);

                        const detail::RepeatOffsets r_next = parser->parse_frame(
                            work_buf.data(), fstart, fend, base_mono, 1u, max_dist,
                            frames[idx].cache, cost_model, r_iter, scratch_tokens);
                        detail::RepeatOffsets r_stats = r_iter;
                        cand_stats.add_tokens(scratch_tokens, r_stats);
                        scratch_group_tokens.insert(scratch_group_tokens.end(),
                                                    scratch_tokens.begin(), scratch_tokens.end());
                        r_iter = r_next;
                    }

                    detail::BlockPlan cand_plan =
                        detail::plan_compressed_block(cand_stats, trees);
                    if (!have_best || cand_plan.total_bits < best_plan.total_bits) {
                        best_plan = std::move(cand_plan);
                        best_tokens = scratch_group_tokens;
                        best_r_end = r_iter;
                        have_best = true;
                    }
                    cost_model.set_from_plan(best_plan);
                }

                const std::uint64_t raw_bits = detail::uncompressed_block_bits(group_bytes);
                if (config.allow_uncompressed_blocks && best_plan.total_bits > raw_bits) {
                    const std::size_t raw_start = frames[start].buf_offset;
                    sink.emit_uncompressed_block(
                        std::span<const std::uint8_t>(work_buf.data() + raw_start, group_bytes),
                        best_r_end, on_frame);
                    cur_r = best_r_end;
                    return;
                }

                detail::RepeatOffsets emit_r = cur_r;
                sink.emit_compressed_block(best_tokens, group_bytes, best_plan, trees, emit_r,
                                           on_frame);
                cur_r = best_r_end;
            };

            if (!config.span_frames || frames.size() <= 1u) {
                for (std::size_t i = 0; i < frames.size(); ++i) {
                    detail::BlockPlan plan = detail::plan_compressed_block(frames[i].stats, trees);
                    emit_group(i, i + 1u, std::move(plan), frames[i].length);
                }
            } else {
                std::size_t group_start = 0;
                detail::BlockStats acc_stats = frames[0].stats;
                std::uint32_t acc_bytes = frames[0].length;
                detail::BlockPlan acc_plan = detail::plan_compressed_block(acc_stats, trees);

                detail::TreeState candidate_prev(main_symbols);
                for (std::size_t f = 1; f < frames.size(); ++f) {
                    std::copy(acc_plan.main_lens.begin(), acc_plan.main_lens.end(),
                              candidate_prev.main_lens.begin());
                    candidate_prev.len_lens = acc_plan.len_lens;
                    const detail::BlockPlan split_plan =
                        detail::plan_compressed_block(frames[f].stats, candidate_prev);

                    if (acc_bytes + frames[f].length <= config.max_block_size) {
                        detail::BlockStats merged_stats = acc_stats;
                        merged_stats.merge_from(frames[f].stats);
                        detail::BlockPlan merged_plan =
                            detail::plan_compressed_block(merged_stats, trees);
                        if (merged_plan.total_bits <=
                            acc_plan.total_bits + split_plan.total_bits) {
                            acc_stats = std::move(merged_stats);
                            acc_plan = std::move(merged_plan);
                            acc_bytes += frames[f].length;
                            continue;
                        }
                    }

                    emit_group(group_start, f, std::move(acc_plan), acc_bytes);
                    group_start = f;
                    acc_stats = frames[f].stats;
                    acc_bytes = frames[f].length;
                    acc_plan = detail::plan_compressed_block(acc_stats, trees);
                }
                emit_group(group_start, frames.size(), std::move(acc_plan), acc_bytes);
            }

            sink.flush_final(on_frame);
        }
    };

    Encoder::Encoder(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}

    Encoder::Encoder(Encoder&&) noexcept = default;

    Encoder& Encoder::operator=(Encoder&&) noexcept = default;

    Encoder::~Encoder() = default;

    Result<Encoder> Encoder::create(const EncoderConfig& config) {
        auto resolved = resolve_config(config);
        if (!resolved) {
            return std::unexpected(resolved.error());
        }
        return Encoder(std::make_unique<Impl>(*resolved));
    }

    const ResolvedEncoderConfig& Encoder::config() const noexcept {
        static const ResolvedEncoderConfig kEmptyConfig{};
        return impl_ ? impl_->config : kEmptyConfig;
    }

    Result<void> Encoder::reset() noexcept {
        if (!impl_) {
            return std::unexpected(Error::InvalidState);
        }
        impl_->reset_state();
        return {};
    }

    Result<void> Encoder::set_reference(std::span<const std::uint8_t> reference) {
        if (!impl_ || impl_->started || impl_->finished) {
            return std::unexpected(Error::InvalidState);
        }
        if (reference.size() > impl_->config.window_size) {
            return std::unexpected(Error::InvalidInput);
        }

        impl_->reset_state();
        impl_->stream_history_len = reference.size();
        impl_->stream_pending_len = 0;
        impl_->stream_buf_base_mono = 1;
        impl_->stream_mono_pos = static_cast<std::uint32_t>(1u + reference.size());
        impl_->min_valid_mono_pos = 1;

        if (!reference.empty()) {
            std::memcpy(impl_->stream_buf.data(), reference.data(), reference.size());
            impl_->seed_reference(
                std::span<std::uint8_t>(impl_->stream_buf.data(), reference.size()),
                reference.size(), reference.size());
        }
        return {};
    }

    Result<std::vector<Frame>> Encoder::encode_frames(std::span<const std::uint8_t> input,
                                                      std::span<const std::uint8_t> reference) {
        if (!impl_) {
            return std::unexpected(Error::InvalidState);
        }
        if (reference.size() > impl_->config.window_size) {
            return std::unexpected(Error::InvalidInput);
        }

        std::vector<Frame> out;
        if (!input.empty()) {
            out.reserve((input.size() + impl_->config.frame_size - 1u) / impl_->config.frame_size);
        }
        auto cb = [&out](std::span<const std::uint8_t> compressed, std::uint32_t uncompressed_sz) {
            Frame f;
            f.data.assign(compressed.begin(), compressed.end());
            f.uncompressed_size = uncompressed_sz;
            out.push_back(std::move(f));
        };
        impl_->encode_whole_buffer(input, reference, cb);
        return out;
    }

    Result<void> Encoder::encode_frames(std::span<const std::uint8_t> input,
                                        const FrameCallback& on_frame,
                                        std::span<const std::uint8_t> reference) {
        if (!impl_) {
            return std::unexpected(Error::InvalidState);
        }
        if (!on_frame || reference.size() > impl_->config.window_size) {
            return std::unexpected(Error::InvalidInput);
        }
        impl_->encode_whole_buffer(input, reference, on_frame);
        return {};
    }

    Result<void> Encoder::add_input(std::span<const std::uint8_t> input,
                                    const FrameCallback& on_frame) {
        if (!impl_ || impl_->finished) {
            return std::unexpected(Error::InvalidState);
        }
        if (!on_frame) {
            return std::unexpected(Error::InvalidInput);
        }

        impl_->started = true;
        std::size_t off = 0;
        while (off < input.size()) {
            const std::size_t used = impl_->stream_history_len + impl_->stream_pending_len;
            const std::size_t room = impl_->stream_buf.size() - used;
            const std::size_t take = std::min(room, input.size() - off);
            std::memcpy(impl_->stream_buf.data() + used, input.data() + off, take);
            impl_->stream_pending_len += take;
            off += take;

            while (impl_->stream_pending_len >= impl_->config.frame_size) {
                impl_->flush_one_stream_frame(impl_->config.frame_size, on_frame);
            }
        }
        return {};
    }

    Result<void> Encoder::finish(const FrameCallback& on_frame) {
        if (!impl_ || impl_->finished) {
            return std::unexpected(Error::InvalidState);
        }
        if (!on_frame) {
            return std::unexpected(Error::InvalidInput);
        }

        impl_->started = true;
        if (impl_->stream_pending_len > 0) {
            impl_->flush_one_stream_frame(static_cast<std::uint32_t>(impl_->stream_pending_len),
                                          on_frame);
        }
        impl_->sink.flush_final(on_frame);
        impl_->finished = true;
        return {};
    }

} // namespace xgompress
