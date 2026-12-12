#include "E8Filter.hpp"
#include "LzxConstants.hpp"

#include <cstddef>
#include <cstdint>

namespace xgompress::detail {

    namespace {

        [[nodiscard]] std::int32_t read_le_i32(const std::uint8_t* p) noexcept {
            const std::uint32_t u =
                static_cast<std::uint32_t>(p[0]) | (static_cast<std::uint32_t>(p[1]) << 8) |
                (static_cast<std::uint32_t>(p[2]) << 16) | (static_cast<std::uint32_t>(p[3]) << 24);
            return static_cast<std::int32_t>(u);
        }

        void write_le_i32(std::uint8_t* p, std::int64_t val) noexcept {
            const std::uint32_t u = static_cast<std::uint32_t>(static_cast<std::int32_t>(val));
            p[0] = static_cast<std::uint8_t>(u & 0xFFu);
            p[1] = static_cast<std::uint8_t>((u >> 8) & 0xFFu);
            p[2] = static_cast<std::uint8_t>((u >> 16) & 0xFFu);
            p[3] = static_cast<std::uint8_t>((u >> 24) & 0xFFu);
        }

    } // namespace

    void e8_preprocess(std::span<std::uint8_t> frame,
                       std::uint32_t frame_offset,
                       std::uint32_t e8_file_size) noexcept {
        if (e8_file_size == 0 || frame.size() <= kE8TailSize) {
            return;
        }

        const std::size_t scan_end = frame.size() - kE8TailSize;
        const std::int64_t fs = static_cast<std::int64_t>(e8_file_size);

        std::size_t i = 0;
        while (i < scan_end) {
            if (frame[i] != 0xE8) {
                ++i;
                continue;
            }

            const std::int64_t cur_pos =
                static_cast<std::int64_t>(frame_offset) + static_cast<std::int64_t>(i);
            const std::int64_t rel = static_cast<std::int64_t>(read_le_i32(frame.data() + i + 1));
            if (rel >= -cur_pos && rel < fs) {
                const std::int64_t abs = (rel < fs - cur_pos) ? (rel + cur_pos) : (rel - fs);
                write_le_i32(frame.data() + i + 1, abs);
            }
            i += 5;
        }
    }

    void e8_postprocess(std::span<std::uint8_t> frame,
                        std::uint32_t frame_offset,
                        std::uint32_t e8_file_size) noexcept {
        if (e8_file_size == 0 || frame.size() <= kE8TailSize) {
            return;
        }

        const std::size_t scan_end = frame.size() - kE8TailSize;
        const std::int64_t fs = static_cast<std::int64_t>(e8_file_size);

        std::size_t i = 0;
        while (i < scan_end) {
            if (frame[i] != 0xE8) {
                ++i;
                continue;
            }

            const std::int64_t cur_pos =
                static_cast<std::int64_t>(frame_offset) + static_cast<std::int64_t>(i);
            const std::int64_t abs = static_cast<std::int64_t>(read_le_i32(frame.data() + i + 1));
            if (abs >= 0) {
                if (abs < fs) {
                    write_le_i32(frame.data() + i + 1, abs - cur_pos);
                }
            } else {
                if (abs >= -cur_pos) {
                    write_le_i32(frame.data() + i + 1, abs + fs);
                }
            }
            i += 5;
        }
    }

} // namespace xgompress::detail
