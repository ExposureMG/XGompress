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
