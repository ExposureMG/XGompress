#pragma once

#include <cstdint>
#include <span>

namespace xgompress::detail {

    void e8_preprocess(std::span<std::uint8_t> frame,
                       std::uint32_t frame_offset,
                       std::uint32_t e8_file_size) noexcept;

    void e8_postprocess(std::span<std::uint8_t> frame,
                        std::uint32_t frame_offset,
                        std::uint32_t e8_file_size) noexcept;

} // namespace xgompress::detail
